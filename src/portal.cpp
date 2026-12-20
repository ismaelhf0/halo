#include "portal.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusUnixFileDescriptor>
#include <QDebug>

#include <unistd.h>

namespace {

const QString kService = QStringLiteral("org.freedesktop.portal.Desktop");
const QString kPath = QStringLiteral("/org/freedesktop/portal/desktop");
const QString kScreenCast = QStringLiteral("org.freedesktop.portal.ScreenCast");
const QString kRequest = QStringLiteral("org.freedesktop.portal.Request");

// The portal's flags for SelectSources.
enum : uint { Monitor = 1, Window = 2 };
enum : uint { CursorHidden = 1, CursorEmbedded = 2 };
enum : uint { PersistUntilRevoked = 2 };

}  // namespace

ScreenPortal::ScreenPortal(QObject *parent) : QObject(parent) {}

ScreenPortal::~ScreenPortal() {
    stop();
}

void ScreenPortal::start(bool pointer, const QString &restoreToken) {
    stop();
    m_pointer = pointer;
    m_restoreToken = restoreToken;
    if (!QDBusConnection::sessionBus().isConnected()) {
        fail(QStringLiteral("no session bus, so the screen picker can't be reached"));
        return;
    }
    if (m_cursorModes == 0) {
        // Read once: which pointer modes this desktop's portal can do.
        QDBusMessage get = QDBusMessage::createMethodCall(kService, kPath, QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
        get << kScreenCast << QStringLiteral("AvailableCursorModes");
        const QDBusMessage reply = QDBusConnection::sessionBus().call(get, QDBus::Block, 2000);
        if (reply.type() != QDBusMessage::ReplyMessage) {
            fail(QStringLiteral("the desktop has no screen-sharing portal: %1").arg(reply.errorMessage()));
            return;
        }
        m_cursorModes = reply.arguments().value(0).value<QDBusVariant>().variant().toUInt();
    }
    QVariantMap options;
    options.insert(QStringLiteral("session_handle_token"), QStringLiteral("halo%1").arg(++m_tokens));
    request(Step::Create, QStringLiteral("CreateSession"), {}, options);
}

void ScreenPortal::stop() {
    unlisten();
    m_step = Step::Idle;
    if (m_session.isEmpty())
        return;
    QDBusMessage close = QDBusMessage::createMethodCall(kService, m_session, QStringLiteral("org.freedesktop.portal.Session"), QStringLiteral("Close"));
    QDBusConnection::sessionBus().call(close, QDBus::NoBlock);
    m_session.clear();
}

void ScreenPortal::request(Step step, const QString &method, const QList<QVariant> &args, QVariantMap options) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    const QString token = QStringLiteral("halo%1").arg(++m_tokens);
    options.insert(QStringLiteral("handle_token"), token);
    // The portal answers on a Request object whose path it builds from our
    // bus name and the token; listening there before calling means a quick
    // answer can't arrive before anyone hears it.
    QString sender = bus.baseService().mid(1);
    sender.replace('.', '_');
    unlisten();
    m_requestPath = QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);
    bus.connect(QString(), m_requestPath, kRequest, QStringLiteral("Response"), this, SLOT(onResponse(uint, QVariantMap)));
    m_step = step;

    QDBusMessage call = QDBusMessage::createMethodCall(kService, kPath, kScreenCast, method);
    QList<QVariant> all = args;
    all << options;
    call.setArguments(all);
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
        watcher->deleteLater();
        QDBusPendingReply<QDBusObjectPath> reply = *watcher;
        if (reply.isError()) {
            fail(QStringLiteral("the screen portal refused: %1").arg(reply.error().message()));
            return;
        }
        // Older portals may answer on another path than the one built above.
        const QString path = reply.value().path();
        if (path != m_requestPath && m_step != Step::Idle) {
            unlisten();
            m_requestPath = path;
            QDBusConnection::sessionBus().connect(QString(), path, kRequest, QStringLiteral("Response"), this, SLOT(onResponse(uint, QVariantMap)));
        }
    });
}

void ScreenPortal::unlisten() {
    if (m_requestPath.isEmpty())
        return;
    QDBusConnection::sessionBus().disconnect(QString(), m_requestPath, kRequest, QStringLiteral("Response"), this, SLOT(onResponse(uint, QVariantMap)));
    m_requestPath.clear();
}

void ScreenPortal::fail(const QString &reason, bool cancelled) {
    stop();
    emit failed(reason, cancelled);
}

void ScreenPortal::onResponse(uint response, const QVariantMap &results) {
    const Step step = m_step;
    unlisten();
    if (response == 1) {
        fail(QStringLiteral("cancelled"), true);
        return;
    }
    if (response != 0) {
        fail(QStringLiteral("the screen portal stopped the share"));
        return;
    }

    switch (step) {
    case Step::Idle:
        return;
    case Step::Create: {
        m_session = results.value(QStringLiteral("session_handle")).toString();
        if (m_session.isEmpty()) {
            fail(QStringLiteral("the screen portal gave no session"));
            return;
        }
        QVariantMap options;
        options.insert(QStringLiteral("types"), uint(Monitor | Window));
        options.insert(QStringLiteral("multiple"), false);
        const uint wanted = m_pointer ? CursorEmbedded : CursorHidden;
        if (m_cursorModes & wanted)
            options.insert(QStringLiteral("cursor_mode"), wanted);
        options.insert(QStringLiteral("persist_mode"), uint(PersistUntilRevoked));
        if (!m_restoreToken.isEmpty())
            options.insert(QStringLiteral("restore_token"), m_restoreToken);
        request(Step::Select, QStringLiteral("SelectSources"), {QVariant::fromValue(QDBusObjectPath(m_session))}, options);
        return;
    }
    case Step::Select:
        request(Step::Start, QStringLiteral("Start"), {QVariant::fromValue(QDBusObjectPath(m_session)), QString()}, {});
        return;
    case Step::Start: {
        m_step = Step::Idle;
        // streams: a(ua{sv}), one stream since `multiple` is off.
        quint32 node = 0;
        bool found = false;
        const QDBusArgument streams = results.value(QStringLiteral("streams")).value<QDBusArgument>();
        streams.beginArray();
        while (!streams.atEnd() && !found) {
            QVariantMap properties;
            streams.beginStructure();
            streams >> node >> properties;
            streams.endStructure();
            found = true;
        }
        streams.endArray();
        if (!found) {
            fail(QStringLiteral("nothing was picked to share"));
            return;
        }
        const QString token = results.value(QStringLiteral("restore_token")).toString();

        QDBusMessage open = QDBusMessage::createMethodCall(kService, kPath, kScreenCast, QStringLiteral("OpenPipeWireRemote"));
        open << QVariant::fromValue(QDBusObjectPath(m_session)) << QVariantMap();
        const QDBusMessage reply = QDBusConnection::sessionBus().call(open, QDBus::Block, 5000);
        if (reply.type() != QDBusMessage::ReplyMessage) {
            fail(QStringLiteral("the screen portal gave no stream: %1").arg(reply.errorMessage()));
            return;
        }
        const QDBusUnixFileDescriptor descriptor = reply.arguments().value(0).value<QDBusUnixFileDescriptor>();
        // The descriptor closes its own copy when it goes; this one is ours.
        const int fd = descriptor.isValid() ? ::dup(descriptor.fileDescriptor()) : -1;
        if (fd < 0) {
            fail(QStringLiteral("the screen portal gave no stream"));
            return;
        }
        emit started(fd, node, token.isEmpty() ? m_restoreToken : token);
        return;
    }
    }
}

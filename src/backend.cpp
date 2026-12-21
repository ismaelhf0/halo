#include "backend.h"

#include "backdrop.h"
#include "status.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QProcess>
#include <QTimer>
#include <QUrl>

Backend::Backend(const QString &socketPath, QObject *parent) : QObject(parent), m_client(socketPath) {
    connect(&m_client, &ControlClient::message, this, &Backend::onMessage);
    connect(&m_client, &ControlClient::connectedChanged, this, [this] {
        if (m_client.connected()) {
            m_starting = false;
            m_client.send({{"cmd", "subscribe"}});
        } else {
            m_state.clear();
        }
        updatePreview();
        emit changed();
    });
    connect(&m_feed, &FeedReader::frameReady, this, &Backend::frameReady, Qt::QueuedConnection);
    if (m_client.connected())
        m_client.send({{"cmd", "subscribe"}});
}

Backend::~Backend() {
    // m_client outlives the settings and state it would update; cut it off
    // before they go.
    disconnect(&m_client, nullptr, this, nullptr);
    disconnect(&m_feed, nullptr, this, nullptr);
}

QStringList Backend::watchers() const {
    QStringList apps = m_state.value("readers").toStringList();
    apps.removeAll(QStringLiteral("Halo"));
    return apps;
}

QVariantList Backend::presets() const {
    QVariantList list;
    for (const status::Preset &p : status::presets())
        list << QVariantMap{{"id", QString::fromLatin1(p.id)},
                            {"emoji", QString::fromUtf8(p.emoji)},
                            // English: the window translates it, so a language switch reaches it.
                            {"text", QString::fromLatin1(p.text)},
                            {"away", p.away}};
    return list;
}

void Backend::setPreviewWanted(bool wanted) {
    if (wanted == m_previewWanted)
        return;
    m_previewWanted = wanted;
    emit previewChanged();
    updatePreview();
}

void Backend::updatePreview() {
    // The PipeWire node when the engine has one, as Discord reads it; the
    // loopback device otherwise.
    const QString device = m_state.value("pipewire").toString() == QLatin1String("ok")
                               ? QStringLiteral("pipewire:halo-camera")
                               : m_state.value("outputDevice").toString();
    const bool on = m_previewWanted && m_client.connected() && m_state.value("output").toString() == QLatin1String("ok") && !device.isEmpty();
    m_feed.setSource(device, on);
    if (on != m_previewing) {
        m_previewing = on;
        emit previewChanged();
    }
}

void Backend::set(const QString &key, const QVariant &value) {
    QJsonValue v;
    if (value.typeId() == QMetaType::Bool)
        v = value.toBool();
    else if (value.typeId() == QMetaType::Int || value.typeId() == QMetaType::Double || value.typeId() == QMetaType::LongLong)
        v = value.toInt();
    else
        v = value.toString();
    m_client.send({{"cmd", "set"}, {"key", key}, {"value", v}});
}

void Backend::say(const QString &status) {
    set(QStringLiteral("status"), status);
}

void Backend::screen(const QString &action) {
    m_client.send({{"cmd", "screen"}, {"action", action}});
}

void Backend::addBackground(int slot, const QString &file) {
    m_client.send({{"cmd", "background"}, {"action", "add"}, {"slot", slot}, {"path", file}});
}

void Backend::clearBackground(int slot) {
    m_client.send({{"cmd", "background"}, {"action", "clear"}, {"slot", slot}});
}

QString Backend::thumbUrl(const QString &path) const {
    return path.isEmpty() ? QString() : QUrl::fromLocalFile(backdrop::thumbPath(path)).toString();
}

void Backend::startEngine() {
    if (m_client.connected() || m_starting)
        return;
    m_starting = true;
    emit changed();
    auto *systemctl = new QProcess(this);
    connect(systemctl, &QProcess::finished, this, [this, systemctl](int code) {
        systemctl->deleteLater();
        if (code != 0) {
            m_starting = false;
            emit problem(tr("The engine didn't start. See journalctl --user -u halo"));
            emit changed();
        }
        // On success the socket appears and the client connects by itself.
    });
    systemctl->start(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("start"), QStringLiteral("halo")});
}

void Backend::restartEngine() {
    if (m_starting)
        return;
    m_starting = true;
    emit changed();
    auto *systemctl = new QProcess(this);
    connect(systemctl, &QProcess::finished, this, [this, systemctl](int code) {
        systemctl->deleteLater();
        if (code != 0) {
            m_starting = false;
            emit problem(tr("The engine didn't restart. See journalctl --user -u halo"));
            emit changed();
        }
        // On success the client loses the old socket and connects to the
        // new one by itself, which clears `starting`.
    });
    systemctl->start(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("restart"), QStringLiteral("halo")});
}

void Backend::onMessage(const QJsonObject &message) {
    if (!message.value("ok").toBool()) {
        emit problem(message.value("error").toString());
        return;
    }
    const QVariantMap settings = message.value("settings").toObject().toVariantMap();
    const QVariantMap state = message.value("state").toObject().toVariantMap();
    const bool outputMoved = state.value("output") != m_state.value("output") || state.value("outputDevice") != m_state.value("outputDevice")
                            || state.value("pipewire") != m_state.value("pipewire");
    if (settings == m_settings && state == m_state)
        return;
    m_settings = settings;
    m_state = state;
    if (outputMoved)
        updatePreview();
    emit changed();
}

#include "control.h"

#include <QDir>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTimer>

namespace control {

QString socketPath() {
    QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty())
        runtime = QDir::tempPath();
    return runtime + QStringLiteral("/halo/control.sock");
}

}  // namespace control

namespace {

QByteArray encode(const QJsonObject &message) {
    return QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
}

}  // namespace

ControlServer::ControlServer(Handler handler, QObject *parent) : QObject(parent), m_handler(std::move(handler)) {
    connect(&m_server, &QLocalServer::newConnection, this, &ControlServer::onConnection);
}

ControlServer::~ControlServer() {
    // Clients closing as the server goes would call back into this object.
    for (QLocalSocket *socket : m_server.findChildren<QLocalSocket *>())
        disconnect(socket, nullptr, this, nullptr);
    m_subscribers.clear();
}

bool ControlServer::listen(const QString &path, QString *error) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QLocalSocket probe;
    probe.connectToServer(path);
    if (probe.waitForConnected(300)) {
        *error = QStringLiteral("another Halo engine is already running");
        return false;
    }
    // Left behind by an engine that crashed.
    QLocalServer::removeServer(path);
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server.listen(path)) {
        *error = m_server.errorString();
        return false;
    }
    return true;
}

void ControlServer::broadcast(const QJsonObject &message) {
    const QByteArray line = encode(message);
    for (QLocalSocket *socket : std::as_const(m_subscribers))
        socket->write(line);
}

void ControlServer::onConnection() {
    while (QLocalSocket *socket = m_server.nextPendingConnection()) {
        auto buffer = std::make_shared<QByteArray>();
        const quintptr id = quintptr(socket);
        connect(socket, &QLocalSocket::readyRead, this, [this, socket, buffer, id] {
            buffer->append(socket->readAll());
            // A client that sends a line longer than this is not one of ours.
            if (buffer->size() > 64 * 1024) {
                socket->abort();
                return;
            }
            qsizetype end;
            while ((end = buffer->indexOf('\n')) >= 0) {
                const QByteArray line = buffer->left(end);
                buffer->remove(0, end + 1);
                QJsonParseError parseError{};
                const QJsonDocument doc = QJsonDocument::fromJson(line, &parseError);
                QJsonObject reply;
                if (!doc.isObject()) {
                    reply = {{"ok", false}, {"error", QStringLiteral("not a JSON object")}};
                } else {
                    const QJsonObject request = doc.object();
                    if (request.value("cmd").toString() == QLatin1String("subscribe"))
                        m_subscribers.insert(socket);
                    reply = m_handler(request, id);
                }
                socket->write(encode(reply));
            }
        });
        connect(socket, &QLocalSocket::disconnected, this, [this, socket, id] {
            m_subscribers.remove(socket);
            emit clientGone(id);
            socket->deleteLater();
        });
    }
}

ControlClient::ControlClient(const QString &path, QObject *parent) : QObject(parent), m_path(path) {
    connect(&m_socket, &QLocalSocket::connected, this, [this] {
        for (const QJsonObject &request : std::as_const(m_queue))
            m_socket.write(encode(request));
        m_queue.clear();
        emit connectedChanged();
    });
    connect(&m_socket, &QLocalSocket::disconnected, this, [this] {
        m_buffer.clear();
        emit connectedChanged();
        // The engine may be restarting; the watcher sees its socket return.
        QTimer::singleShot(200, this, &ControlClient::tryConnect);
    });
    connect(&m_socket, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError) {
        if (m_socket.state() == QLocalSocket::UnconnectedState)
            emit connectedChanged();
    });
    connect(&m_socket, &QLocalSocket::readyRead, this, [this] {
        m_buffer.append(m_socket.readAll());
        qsizetype end;
        while ((end = m_buffer.indexOf('\n')) >= 0) {
            const QJsonDocument doc = QJsonDocument::fromJson(m_buffer.left(end));
            m_buffer.remove(0, end + 1);
            if (doc.isObject())
                emit message(doc.object());
        }
    });

    // The engine creates its socket's directory and then the socket; watching
    // the directory (or, before it exists, its parent) tells when to connect.
    m_watcher = new QFileSystemWatcher(this);
    const QString dir = QFileInfo(m_path).absolutePath();
    m_watcher->addPath(QFileInfo(dir).absolutePath());
    if (QFileInfo::exists(dir))
        m_watcher->addPath(dir);
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, [this, dir] {
        if (QFileInfo::exists(dir) && !m_watcher->directories().contains(dir))
            m_watcher->addPath(dir);
        tryConnect();
    });
    tryConnect();
}

ControlClient::~ControlClient() {
    // The socket disconnects as it is destroyed; that is no news to send to
    // whoever owns this client, who is being destroyed too.
    disconnect(&m_socket, nullptr, this, nullptr);
}

void ControlClient::tryConnect() {
    if (m_socket.state() != QLocalSocket::UnconnectedState || !QFileInfo::exists(m_path))
        return;
    m_socket.connectToServer(m_path);
}

void ControlClient::send(const QJsonObject &request) {
    if (connected())
        m_socket.write(encode(request));
    else
        m_queue << request;
}

QJsonObject ControlClient::request(const QJsonObject &request, int timeoutMs, const QString &path) {
    QLocalSocket socket;
    socket.connectToServer(path);
    if (!socket.waitForConnected(timeoutMs))
        return {{"ok", false}, {"error", QStringLiteral("the Halo engine isn't running")}, {"offline", true}};
    socket.write(encode(request));
    socket.flush();
    QByteArray buffer;
    while (!buffer.contains('\n')) {
        if (!socket.waitForReadyRead(timeoutMs))
            return {{"ok", false}, {"error", QStringLiteral("the Halo engine didn't answer")}};
        buffer += socket.readAll();
    }
    return QJsonDocument::fromJson(buffer.left(buffer.indexOf('\n'))).object();
}

#pragma once

#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QObject>
#include <QSet>

#include <functional>

// The engine's control socket, $XDG_RUNTIME_DIR/halo/control.sock: one JSON
// object per line each way. The window, the bar and the CLI are all clients,
// so closing or crashing any of them never touches the camera.
//
// Requests:   {"cmd":"get"}
//             {"cmd":"set","key":"effect","value":"blur"}
//             {"cmd":"subscribe"}     every change is pushed after this
//             {"cmd":"hold","on":true} keep the camera on for a preview
// Replies and pushes: {"ok":true,"settings":{...},"state":{...}}
//                     {"ok":false,"error":"..."}
namespace control {

QString socketPath();

}  // namespace control

class ControlServer : public QObject {
    Q_OBJECT

public:
    // Answers one request; `client` identifies the connection, for holds.
    using Handler = std::function<QJsonObject(const QJsonObject &request, quintptr client)>;

    ControlServer(Handler handler, QObject *parent = nullptr);
    ~ControlServer() override;

    // Fails when another engine is already answering on the socket.
    bool listen(const QString &path, QString *error);
    // Sends `message` to every subscribed client.
    void broadcast(const QJsonObject &message);

signals:
    void clientGone(quintptr client);

private:
    void onConnection();

    Handler m_handler;
    QLocalServer m_server;
    QSet<QLocalSocket *> m_subscribers;
};

// A client that stays connected: it reconnects whenever the engine comes
// back (a restart, a crash), told by the socket appearing rather than by
// polling for it, and pushes every change it is sent.
class ControlClient : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool connected READ connected NOTIFY connectedChanged)

public:
    explicit ControlClient(const QString &path = control::socketPath(), QObject *parent = nullptr);
    ~ControlClient() override;

    bool connected() const { return m_socket.state() == QLocalSocket::ConnectedState; }
    void send(const QJsonObject &request);

    // One request and its reply, blocking for at most `timeoutMs`: for the
    // CLI, which has nothing else to do meanwhile.
    static QJsonObject request(const QJsonObject &request, int timeoutMs = 2000, const QString &path = control::socketPath());

signals:
    void connectedChanged();
    void message(const QJsonObject &message);

private:
    void tryConnect();

    QString m_path;
    QLocalSocket m_socket;
    QByteArray m_buffer;
    class QFileSystemWatcher *m_watcher = nullptr;
    QList<QJsonObject> m_queue;
};

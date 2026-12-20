#pragma once

#include <QDBusObjectPath>
#include <QObject>
#include <QString>
#include <QVariantMap>

// A screen-cast session through xdg-desktop-portal: the desktop's own
// picker (Hyprland's, on Omarchy) asks which monitor or window to share,
// and the portal hands back a PipeWire connection that sees only that.
//
// The pick is remembered with the portal's restore token, so starting again
// (a restart, the pointer switched on) doesn't ask again. Only "pick another
// screen" forgets it.
class ScreenPortal : public QObject {
    Q_OBJECT

public:
    explicit ScreenPortal(QObject *parent = nullptr);
    ~ScreenPortal() override;

    // Asks for a screen. `restoreToken` skips the picker when the portal
    // still knows the pick; empty shows it. Ends in started() or failed().
    void start(bool pointer, const QString &restoreToken);
    // Ends the session, if any; the stream stops with it.
    void stop();
    bool active() const { return !m_session.isEmpty(); }
    bool busy() const { return m_step != Step::Idle; }

signals:
    // `fd` is the PipeWire remote, owned by the receiver; `node` the stream
    // to connect to. `restoreToken` remembers this pick for next time.
    void started(int fd, quint32 node, const QString &restoreToken);
    // `cancelled` when the user closed the picker: no error to show.
    void failed(const QString &reason, bool cancelled);

private slots:
    void onResponse(uint response, const QVariantMap &results);

private:
    enum class Step { Idle, Create, Select, Start };

    // Calls a ScreenCast method that answers later on a Request object,
    // listening on that object first so the answer can't be missed.
    void request(Step step, const QString &method, const QList<QVariant> &args, QVariantMap options);
    void unlisten();
    void fail(const QString &reason, bool cancelled = false);

    Step m_step = Step::Idle;
    QString m_session;
    QString m_requestPath;
    bool m_pointer = false;
    QString m_restoreToken;
    uint m_cursorModes = 0;
    int m_tokens = 0;
};

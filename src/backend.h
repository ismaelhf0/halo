#pragma once

#include "control.h"
#include "feedreader.h"

#include <QImage>
#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

// The window's view of the engine: its settings and state, kept current over
// the control socket, the changes the window asks for, and the preview.
// The window never touches the camera itself, so closing it (or it
// crashing) never drops a call.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool connected READ connected NOTIFY changed)
    Q_PROPERTY(QVariantMap settings READ settings NOTIFY changed)
    Q_PROPERTY(QVariantMap state READ state NOTIFY changed)
    // The apps watching, without Halo's own preview.
    Q_PROPERTY(QStringList watchers READ watchers NOTIFY changed)
    Q_PROPERTY(QVariantList presets READ presets CONSTANT)
    // Set by the window while it is on screen: the preview reads the
    // virtual camera only then, so a hidden window lets the camera sleep.
    Q_PROPERTY(bool previewWanted READ previewWanted WRITE setPreviewWanted NOTIFY previewChanged)
    Q_PROPERTY(bool previewing READ previewing NOTIFY previewChanged)
    Q_PROPERTY(bool starting READ starting NOTIFY changed)

public:
    explicit Backend(const QString &socketPath = control::socketPath(), QObject *parent = nullptr);
    ~Backend() override;

    bool connected() const { return m_client.connected(); }
    QVariantMap settings() const { return m_settings; }
    QVariantMap state() const { return m_state; }
    QStringList watchers() const;
    QVariantList presets() const;
    bool previewWanted() const { return m_previewWanted; }
    void setPreviewWanted(bool wanted);
    bool previewing() const { return m_previewing; }
    bool starting() const { return m_starting; }

    // Changes one setting, by the names `halo set` takes.
    Q_INVOKABLE void set(const QString &key, const QVariant &value);
    // A preset id, the user's own words, or "off".
    Q_INVOKABLE void say(const QString &status);
    // "pick" (choose a monitor or window again) or "stop" the shared screen.
    Q_INVOKABLE void screen(const QString &action);
    // Fills background slot 1..6 with a picture or video (a path or a
    // file:// URL), or empties it.
    Q_INVOKABLE void addBackground(int slot, const QString &file);
    Q_INVOKABLE void clearBackground(int slot);
    // A file:// URL for a background slot's tile picture.
    Q_INVOKABLE QString thumbUrl(const QString &path) const;
    // Starts the engine's service, when it isn't running.
    Q_INVOKABLE void startEngine();
    // Restarts the engine's service (or starts it), so the camera, the
    // model, the backgrounds and the shared screen all open afresh. Apps
    // watching lose the picture for a moment.
    Q_INVOKABLE void restartEngine();
    // For the preview; safe from the render thread.
    Q_INVOKABLE QImage takeFrame() { return m_feed.takeFrame(); }

signals:
    void changed();
    void previewChanged();
    void frameReady();
    // An answer from the engine worth telling the user: a refused setting.
    void problem(const QString &message);

private:
    void onMessage(const QJsonObject &message);
    void updatePreview();

    ControlClient m_client;
    FeedReader m_feed;
    QVariantMap m_settings;
    QVariantMap m_state;
    bool m_previewWanted = false;
    bool m_previewing = false;
    bool m_starting = false;
};

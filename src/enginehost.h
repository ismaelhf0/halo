#pragma once

#include "control.h"
#include "engine.h"
#include "music.h"
#include "portal.h"
#include "screen.h"

#include <QObject>
#include <QSet>
#include <QTimer>

#include <memory>
#include <thread>

// Runs the engine as a service: builds it on the real camera, virtual camera
// and model, keeps the settings file, answers the control socket, and marks
// the run healthy for the crash guard once it has lasted.
class EngineHost : public QObject {
    Q_OBJECT

public:
    struct Options {
        QString settingsPath;
        QString socketPath;
        QString crashFile;
        bool forceSafeMode = false;
        // Where added backgrounds are copied; empty: adding is refused and
        // no starter set is made (the tests).
        QString backgroundsDir;
        // Watches the desktop's media bus for music; off in the tests,
        // which set the players themselves.
        bool watchMusic = false;
    };

    explicit EngineHost(const Options &options, QObject *parent = nullptr);
    // For tests: an engine already built on fakes.
    EngineHost(const Options &options, std::unique_ptr<Engine> engine, QObject *parent = nullptr);
    ~EngineHost() override;

    // Starts the engine and the socket. False with `error` when the socket
    // is taken by another engine.
    bool start(QString *error);
    Engine *engine() const { return m_engine.get(); }
    MusicWatcher *music() { return &m_music; }

    QJsonObject handle(const QJsonObject &request, quintptr client);
    QJsonObject snapshot() const;

    static Options defaultOptions();

private:
    // Starts or stops the screen share to match the settings' layout.
    void syncScreen();
    void startScreen();
    void stopScreen();
    // Back to the camera alone, saved and told to every client, saying why.
    void screenOver(const QString &state, const QString &detail);
    void apply(const Settings &settings);
    QJsonObject handleBackground(const QJsonObject &request);
    // Puts the starter set into the slots still empty, once it is drawn.
    void startersMade(const QStringList &paths);
    // Shows what's playing as the status, and pauses it for calls, as the
    // settings say.
    void syncMusic();
    // When a focus countdown for a task ends, a notification asks whether
    // it's done; Done ticks it off.
    void armFocusEnd(const Settings &settings);
    void focusEnded();

private slots:
    void notificationAction(uint id, const QString &action);

private:

    Options m_options;
    std::unique_ptr<Engine> m_engine;
    ScreenFrames m_screenFrames;
    ScreenPortal m_portal;
    MusicWatcher m_music;
    QString m_pausedForCall;  // the player Halo paused, to play it again after
    std::unique_ptr<ScreenFeed> m_screenFeed;
    bool m_screenPointer = true;  // what the running share was started with
    QTimer m_screenWatch;
    std::thread m_starters;
    ControlServer m_server;
    QSet<quintptr> m_holds;
    QTimer m_healthy;
    QTimer m_broadcast;
    QTimer m_focusEnd;
    uint m_focusNote = 0;       // the notification asking, while it's up
    QString m_focusNoteTask;
};

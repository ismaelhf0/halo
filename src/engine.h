#pragma once

#include "io.h"
#include "ladder.h"
#include "music.h"
#include "settings.h"

#include <QColor>
#include <QJsonObject>
#include <QMutex>
#include <QObject>
#include <QStringList>

#include <atomic>
#include <condition_variable>
#include <chrono>
#include <memory>
#include <mutex>
#include <thread>

// What the engine is doing, for the window, the bar and `halo status`.
struct EngineState {
    // "standby" (nobody needs the camera), "starting", "live", "busy"
    // (another app has it), "missing" or "stalled" (open but silent).
    QString camera = QStringLiteral("standby");
    QString cameraDetail;
    QString cameraDevice;
    // "ok", "missing" (no v4l2loopback device), "denied" or "failed".
    QString output = QStringLiteral("missing");
    QString outputDetail;
    QString outputDevice;
    // The PipeWire camera: "ok", "waiting", or why it failed.
    QString pipewire;
    // The shared screen: "off", "picking" (the desktop's picker is up),
    // "live", "ended" (the window or monitor went away) or "failed".
    QString screen = QStringLiteral("off");
    QString screenDetail;
    // The music tag shown when no status is chosen ("🎵 Song · Artist"),
    // or empty: see setMusic.
    QString music;
    // See ladder::name, plus "standby" and "away" (the away card is up).
    QString level = QStringLiteral("card");
    QStringList readers;                     // the apps watching, "Discord"
    int fps = 0;
    int maskMs = 0;                          // the model's time per frame
    bool safeMode = false;
    QString modelError;

    bool operator==(const EngineState &) const = default;
    QJsonObject toJson() const;
    static EngineState fromJson(const QJsonObject &json);
};

// Camera -> person mask -> effect -> virtual camera, on three threads, so no
// stage can hold up another:
//
//  - capture: reads the camera, keeps only the newest frame;
//  - mask: runs the model on the newest frame whenever it is free, at most
//    `maskHz` times a second;
//  - output: a fixed clock that writes a frame every 1/fps seconds, made of
//    the newest frame and the newest mask, whatever state they are in.
//
// The output never waits on the camera or the model. What it writes is
// chosen per frame by the ladder: if the camera stalls the call sees a
// paused card within a second, and if the mask is late the frame is softened
// rather than shown raw.
struct ScreenFrames;

class Engine : public QObject {
    Q_OBJECT

public:
    struct Parts {
        std::unique_ptr<FrameSource> source;
        std::unique_ptr<FrameSink> sink;
        std::unique_ptr<Masker> masker;  // may be null: passthrough only
    };

    struct Timing {
        int maskHz = 30;              // model runs per second, at most: every frame
        int standbyMs = 1000;         // how often the idle device is refreshed
        int lingerMs = 5000;          // camera stays on after the last reader
        int cameraRetryMs = 1000;     // how often a busy camera is tried again
        int outputRetryMs = 2000;     // how often a missing device is looked for
        int stallMs = 3000;           // a silent camera is reopened after this
        int maskFailuresToGiveUp = 5; // model errors in a row before safe mode
        int awayMs = 10000;           // nobody in the picture this long: away
        int presenceHz = 5;           // model rate when it only watches for you
        int stillReuse = 3;           // frames in a row the mask is reused while nothing moves
    };

    Engine(Parts parts, const Settings &settings, bool safeMode, QObject *parent = nullptr);
    Engine(Parts parts, const Settings &settings, bool safeMode, const Timing &timing, QObject *parent = nullptr);
    ~Engine() override;

    void start();
    void stop();

    void setSettings(const Settings &settings);
    Settings settings() const;
    EngineState state() const;

    // The next frame the call is sent, as it is sent. Waits at most
    // `timeoutMs`; empty when the engine is in standby or nothing came.
    cv::Mat snapshot(int timeoutMs);

    // The theme's accent, for the status tag's band and glow.
    void setAccent(const QColor &accent);

    // Where a shared screen's frames arrive; set before start(). The
    // settings' layout says whether and how they are shown.
    void setScreen(ScreenFrames *frames) { m_screen = frames; }
    void setScreenState(const QString &state, const QString &detail);

    // What's playing: as a ready status tag (see music::line), shown only
    // while no status or focus countdown is; and as the now-playing card,
    // shown beside any status. Either may be empty.
    void setMusic(const QString &tag, const music::NowPlaying &card = {});

    // Keeps the camera on with no reader, for the window's preview.
    void setHold(bool hold) { m_hold = hold; m_wake.notify_all(); }

signals:
    // Emitted from the engine's threads; connect with a queued connection.
    void stateChanged();

private:
    using Clock = std::chrono::steady_clock;

    void captureLoop();
    void maskLoop();
    void outputLoop();
    template <typename F> void updateState(F change);

    Parts m_parts;
    ScreenFrames *m_screen = nullptr;
    const bool m_safeModeAtStart;
    const Timing m_timing;
    cv::Size m_size;
    int m_fps;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_hold{false};
    std::atomic<bool> m_cameraWanted{false};
    std::atomic<bool> m_maskWanted{false};
    std::thread m_capture, m_mask, m_output;

    // Guards the frame and the mask handed between threads, and wakes them.
    std::mutex m_lock;
    std::condition_variable m_wake;
    cv::Mat m_frame;  // the newest camera frame, already mirrored
    long m_frameSeq = 0;
    Clock::time_point m_frameAt{};
    cv::Mat m_maskProb;  // the newest smoothed person probability
    Clock::time_point m_maskAt{};
    // The frame that mask was made from: shown with it, so the edge sits on
    // you even when you move, instead of trailing a frame behind.
    cv::Mat m_maskFrame;
    long m_maskFrameSeq = -1;
    // Counts the model's runs; a mask reused for a still frame keeps it.
    long m_maskGen = 0;
    bool m_maskBroken = false;
    std::atomic<int> m_maskMs{0};
    std::atomic<int> m_maskHz{15};
    // Asked for by snapshot(); the output loop fills it on its next frame.
    bool m_snapshotWanted = false;
    cv::Mat m_snapshot;

    mutable QMutex m_settingsLock;
    Settings m_settings;
    QColor m_accent{0xFF, 0xD6, 0x0A};
    QString m_music;  // under m_settingsLock
    music::NowPlaying m_card;

    mutable QMutex m_stateLock;
    EngineState m_state;
};

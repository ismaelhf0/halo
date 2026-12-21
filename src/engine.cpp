#include "engine.h"

#include "backdrop.h"
#include "card.h"
#include "effects.h"
#include "framing.h"
#include "layout.h"
#include "overlay.h"
#include "screen.h"
#include "status.h"

#include <pthread.h>
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QJsonArray>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <cmath>

QJsonObject EngineState::toJson() const {
    return {
        {"camera", camera},
        {"cameraDetail", cameraDetail},
        {"cameraDevice", cameraDevice},
        {"output", output},
        {"outputDetail", outputDetail},
        {"outputDevice", outputDevice},
        {"pipewire", pipewire},
        {"screen", screen},
        {"screenDetail", screenDetail},
        {"music", music},
        {"level", level},
        {"readers", QJsonArray::fromStringList(readers)},
        {"fps", fps},
        {"maskMs", maskMs},
        {"safeMode", safeMode},
        {"modelError", modelError},
    };
}

EngineState EngineState::fromJson(const QJsonObject &json) {
    EngineState s;
    s.camera = json.value("camera").toString(s.camera);
    s.cameraDetail = json.value("cameraDetail").toString();
    s.cameraDevice = json.value("cameraDevice").toString();
    s.output = json.value("output").toString(s.output);
    s.outputDetail = json.value("outputDetail").toString();
    s.outputDevice = json.value("outputDevice").toString();
    s.pipewire = json.value("pipewire").toString();
    s.screen = json.value("screen").toString(s.screen);
    s.screenDetail = json.value("screenDetail").toString();
    s.music = json.value("music").toString();
    s.level = json.value("level").toString(s.level);
    for (const QJsonValue &v : json.value("readers").toArray())
        s.readers << v.toString();
    s.fps = json.value("fps").toInt();
    s.maskMs = json.value("maskMs").toInt();
    s.safeMode = json.value("safeMode").toBool();
    s.modelError = json.value("modelError").toString();
    return s;
}

Engine::Engine(Parts parts, const Settings &settings, bool safeMode, QObject *parent)
    : Engine(std::move(parts), settings, safeMode, Timing{}, parent) {}

Engine::Engine(Parts parts, const Settings &settings, bool safeMode, const Timing &timing, QObject *parent)
    : QObject(parent),
      m_parts(std::move(parts)),
      m_safeModeAtStart(safeMode),
      m_timing(timing),
      m_size(settings.width & ~1, settings.height & ~1),
      m_fps(settings.fps),
      m_settings(settings) {
    m_state.safeMode = safeMode;
    if (!safeMode && (!m_parts.masker || !m_parts.masker->loaded()))
        m_state.modelError = QStringLiteral("the person model couldn't load");
}

Engine::~Engine() {
    stop();
}

void Engine::start() {
    if (m_running.exchange(true))
        return;
    // Named, so top and /proc tell which one costs what.
    m_capture = std::thread([this] { pthread_setname_np(pthread_self(), "halo-capture"); captureLoop(); });
    m_mask = std::thread([this] { pthread_setname_np(pthread_self(), "halo-mask"); maskLoop(); });
    m_output = std::thread([this] { pthread_setname_np(pthread_self(), "halo-output"); outputLoop(); });
}

void Engine::stop() {
    if (!m_running.exchange(false))
        return;
    m_wake.notify_all();
    for (std::thread *t : {&m_output, &m_mask, &m_capture})
        if (t->joinable())
            t->join();
    m_parts.source->close();
    m_parts.sink->close();
}

void Engine::setSettings(const Settings &settings) {
    QMutexLocker lock(&m_settingsLock);
    m_settings = settings;
}

void Engine::setAccent(const QColor &accent) {
    QMutexLocker lock(&m_settingsLock);
    m_accent = accent;
}

Settings Engine::settings() const {
    QMutexLocker lock(&m_settingsLock);
    return m_settings;
}

EngineState Engine::state() const {
    QMutexLocker lock(&m_stateLock);
    return m_state;
}

template <typename F> void Engine::updateState(F change) {
    bool changed = false;
    {
        QMutexLocker lock(&m_stateLock);
        EngineState next = m_state;
        change(next);
        if (!(next == m_state)) {
            // Changes of state, not of numbers, go to the journal: they are
            // what `journalctl --user -u halo` needs to show after a bad call.
            if (next.camera != m_state.camera || next.output != m_state.output || next.level != m_state.level)
                qInfo().noquote() << "camera" << next.camera << "| output" << next.output << "| showing" << next.level
                                  << (next.readers.isEmpty() ? QString() : "| read by " + next.readers.join(", "));
            m_state = next;
            changed = true;
        }
    }
    if (changed)
        emit stateChanged();
}

void Engine::setScreenState(const QString &screen, const QString &detail) {
    updateState([&](EngineState &s) { s.screen = screen; s.screenDetail = detail; });
}

void Engine::setMusic(const QString &tag, const music::NowPlaying &card) {
    {
        QMutexLocker lock(&m_settingsLock);
        m_music = tag;
        m_card = card;
    }
    const QString shown = !tag.isEmpty() || card.title.isEmpty()
                              ? tag
                              : QStringLiteral("🎵 ") + (card.artist.isEmpty() ? card.title : card.title + QStringLiteral(" · ") + card.artist);
    updateState([&](EngineState &s) { s.music = shown; });
}

cv::Mat Engine::snapshot(int timeoutMs) {
    std::unique_lock lock(m_lock);
    m_snapshot.release();
    m_snapshotWanted = true;
    m_wake.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] { return !m_snapshot.empty() || !m_running; });
    m_snapshotWanted = false;
    cv::Mat shot = m_snapshot;
    m_snapshot.release();
    return shot;
}

// --- capture -----------------------------------------------------------

void Engine::captureLoop() {
    FrameSource &source = *m_parts.source;
    Clock::time_point lastTry{};
    Clock::time_point lastFrame{};
    cv::Mat bgr;
    // Anti-flicker: the camera runs at a rate the mains divides into (25 for
    // 50 Hz lights, 30 for 60 Hz), so lights flicker the same way in every
    // frame; what still pulses is evened out against a slow average.
    int openedFps = 0;
    float averageLuma = 0;
    // Auto light: the middle of the picture brought towards a mid level,
    // slowly, so it follows the room and not every gesture.
    float autoGain = 1.0f, centreLuma = 0;
    effects::Denoiser denoiser;
    auto cameraFps = [this](const Settings &s) {
        return s.flicker == QLatin1String("50") ? 25 : s.flicker == QLatin1String("60") ? 30 : m_fps;
    };

    auto waitFor = [&](std::chrono::milliseconds ms) {
        std::unique_lock lock(m_lock);
        m_wake.wait_for(lock, ms, [&] { return !m_running || !m_cameraWanted; });
    };

    while (m_running) {
        if (!m_cameraWanted) {
            if (source.isOpen()) {
                source.close();
                std::lock_guard lock(m_lock);
                m_frameAt = {};
            }
            lastTry = {};
            updateState([](EngineState &s) { s.camera = QStringLiteral("standby"); s.cameraDetail.clear(); });
            std::unique_lock lock(m_lock);
            m_wake.wait_for(lock, std::chrono::milliseconds(500), [&] { return !m_running || m_cameraWanted; });
            continue;
        }

        if (!source.isOpen()) {
            const auto now = Clock::now();
            const auto retry = std::chrono::milliseconds(m_timing.cameraRetryMs);
            if (lastTry != Clock::time_point{} && now - lastTry < retry) {
                waitFor(std::chrono::duration_cast<std::chrono::milliseconds>(retry - (now - lastTry)));
                continue;
            }
            lastTry = now;
            updateState([](EngineState &s) {
                if (s.camera == QLatin1String("standby"))
                    s.camera = QStringLiteral("starting");
            });
            QString error;
            openedFps = cameraFps(settings());
            averageLuma = 0;
            denoiser.reset();
            if (!source.open(m_size, openedFps, &error)) {
                updateState([&](EngineState &s) {
                    s.camera = error == QLatin1String("missing") || error == QLatin1String("busy") ? error : QStringLiteral("failed");
                    s.cameraDetail = error;
                });
                continue;
            }
            lastFrame = Clock::now();
            updateState([&](EngineState &s) { s.cameraDevice = source.device(); });
        }

        switch (source.grab(bgr, 250)) {
        case FrameSource::Grab::Frame: {
            if (bgr.size() != m_size)
                bgr = effects::coverFit(bgr, m_size);
            const Settings now = settings();
            if (now.mirror)
                cv::flip(bgr, bgr, 1);
            float gain = 1.0f;
            if (now.flicker != QLatin1String("off")) {
                const float luma = std::max(1.0f, effects::meanLuma(bgr));
                // About a third of a second: slow enough to keep real light
                // changes, fast enough to settle after one.
                averageLuma = averageLuma == 0 ? luma : averageLuma * 0.88f + luma * 0.12f;
                gain = std::clamp(averageLuma / luma, 0.92f, 1.08f);
            }
            if (now.autoLight) {
                const float luma = std::max(4.0f, effects::meanLuma(bgr, true));
                centreLuma = centreLuma == 0 ? luma : centreLuma * 0.95f + luma * 0.05f;
                const float want = std::clamp(118.0f / centreLuma, 0.7f, 1.9f);
                autoGain = autoGain * 0.9f + want * 0.1f;
                gain *= autoGain;
            } else {
                autoGain = 1.0f;
                centreLuma = 0;
            }
            // Before the tuning: sharpening grain first would only make
            // more of it to smooth away.
            denoiser.apply(bgr, now.denoise);
            effects::Tuning tuning;
            tuning.brightness = now.brightness;
            tuning.contrast = now.contrast;
            tuning.saturation = now.saturation;
            tuning.warmth = now.warmth;
            tuning.sharpness = now.sharpness;
            tuning.shadows = now.shadows;
            effects::tune(bgr, tuning, gain);
            lastFrame = Clock::now();
            {
                // The output and the mask copy the frame out under this lock,
                // so nothing else holds m_frame's memory: swapping hands it
                // over without a copy and recycles the old buffer.
                std::lock_guard lock(m_lock);
                std::swap(m_frame, bgr);
                ++m_frameSeq;
                m_frameAt = lastFrame;
            }
            m_wake.notify_all();
            updateState([](EngineState &s) { s.camera = QStringLiteral("live"); s.cameraDetail.clear(); });
            if (cameraFps(now) != openedFps) {
                // Anti-flicker changed: open again at the rate it needs.
                qInfo() << "camera rate" << openedFps << "->" << cameraFps(now);
                source.close();
                lastTry = {};
            }
            break;
        }
        case FrameSource::Grab::Timeout: {
            const auto silent = Clock::now() - lastFrame;
            if (silent > std::chrono::milliseconds(ladder::frameStaleMs))
                updateState([](EngineState &s) { s.camera = QStringLiteral("stalled"); });
            if (silent > std::chrono::milliseconds(m_timing.stallMs)) {
                // Open but silent: close it and open it again, at once.
                qInfo() << "camera silent, reopening";
                source.close();
                lastTry = {};
            }
            break;
        }
        case FrameSource::Grab::Lost:
            qInfo() << "camera lost";
            source.close();
            updateState([](EngineState &s) { s.camera = QStringLiteral("stalled"); });
            break;
        }
    }
    source.close();
}

// --- mask --------------------------------------------------------------

void Engine::maskLoop() {
    Masker *masker = m_parts.masker.get();
    long seen = -1;
    cv::Mat frame, smoothed, change, weight, gray, lastGray;
    cv::Mat stillNow, stillRef, stillDiff;
    int reused = 0;
    Clock::time_point lastRun{};
    int failures = 0;
    double averageMs = 0;

    while (m_running) {
        // Never more often than maskHz: the model is the costliest step, and
        // the smoothing hides the difference above it.
        if (lastRun != Clock::time_point{}) {
            const auto gap = std::chrono::microseconds(1'000'000 / std::max(1, m_maskHz.load()));
            std::unique_lock lock(m_lock);
            m_wake.wait_until(lock, lastRun + gap, [&] { return !m_running.load(); });
        }
        {
            std::unique_lock lock(m_lock);
            m_wake.wait_for(lock, std::chrono::milliseconds(500), [&] {
                return !m_running || (m_maskWanted && m_frameSeq != seen && !m_frame.empty());
            });
            if (!m_running)
                break;
            if (!m_maskWanted || m_frameSeq == seen || m_frame.empty()) {
                if (!m_maskWanted)
                    smoothed.release();
                continue;
            }
            m_frame.copyTo(frame);
            seen = m_frameSeq;
        }

        const auto started = Clock::now();

        // Sitting still, the last mask still fits: this frame takes it, and
        // the model rests. Compared with the frame the model last saw, so a
        // slow lean adds up and is caught; and never more than a few frames
        // in a row, so the edge keeps up with what the stillness test misses.
        {
            cv::Mat tiny;
            cv::resize(frame, tiny, cv::Size(64, 36), 0, 0, cv::INTER_AREA);
            cv::cvtColor(tiny, stillNow, cv::COLOR_BGR2GRAY);
        }
        if (!smoothed.empty() && stillRef.size() == stillNow.size() && reused < m_timing.stillReuse
            && std::chrono::duration<double>(started - lastRun).count() < 0.5) {
            cv::absdiff(stillNow, stillRef, stillDiff);
            // Grain moves a level or two; a hand, a nod or a lean moves
            // dozens of these pixels by more than 8.
            if (cv::countNonZero(stillDiff > 8) <= int(stillDiff.total() / 200)) {
                ++reused;
                lastRun = started;
                std::lock_guard lock(m_lock);
                std::swap(m_maskFrame, frame);
                m_maskFrameSeq = seen;
                m_maskAt = Clock::now();
                continue;
            }
        }
        reused = 0;
        std::swap(stillRef, stillNow);

        cv::Mat probability;
        QString error;
        try {
            probability = masker->run(frame);
            if (probability.empty())
                error = QStringLiteral("the model returned nothing");
            else {
                // The picture at the mask's size, to see where it moved.
                std::swap(lastGray, gray);
                cv::Mat small;
                cv::resize(frame, small, probability.size(), 0, 0, cv::INTER_AREA);
                cv::cvtColor(small, gray, cv::COLOR_BGR2GRAY);
            }
        } catch (const std::exception &e) {
            error = QString::fromLocal8Bit(e.what());
        } catch (...) {
            error = QStringLiteral("the model failed");
        }
        if (!error.isEmpty()) {
            lastRun = started;
            if (++failures >= m_timing.maskFailuresToGiveUp) {
                qWarning().noquote() << "model failed" << failures << "times, turning effects off:" << error;
                {
                    std::lock_guard lock(m_lock);
                    m_maskBroken = true;
                }
                updateState([&](EngineState &s) { s.safeMode = true; s.modelError = error.left(200); });
                m_maskWanted = false;
                return;
            }
            continue;
        }
        failures = 0;

        // A pause (camera off, effect off) starts the smoothing afresh, so a
        // mask from before it never ghosts into the first frames after.
        const double sinceLast = std::chrono::duration<double>(started - lastRun).count();
        if (smoothed.empty() || smoothed.size() != probability.size() || sinceLast > 1.0) {
            smoothed = probability.clone();
        } else {
            // Smoothing per pixel, by whether the picture moved there. Where
            // the camera saw no change, a change in the mask is the model
            // flickering, and is held steady; where the picture moved, it's
            // you, and the new edge goes straight through, so it never
            // trails behind. The same time constant however often it runs.
            // Kept per 1/30 s where still: 0.85 to 0.98 by steadiness. Strong,
            // since it never slows a moving edge, and the cutout's firm edge
            // would magnify any shimmer left.
            const double base = 0.85 + 0.0013 * settings().steadiness;
            const float keep = float(std::pow(base, sinceLast * 30.0));
            if (lastGray.size() == gray.size()) {
                cv::absdiff(gray, lastGray, change);
                cv::GaussianBlur(change, change, cv::Size(5, 5), 0);
                // Still below 3 levels of change (camera grain), moving
                // from 12: held by `keep` where still, not at all moving.
                change.convertTo(weight, CV_32F, -keep / 9.0, keep * 12.0f / 9.0f);
                cv::min(cv::max(weight, 0.0f), keep, weight);
            } else {
                weight = cv::Mat(probability.size(), CV_32F, cv::Scalar(keep));
            }
            smoothed = smoothed.mul(weight) + probability.mul(1.0f - weight);
        }
        lastRun = started;
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
        averageMs = averageMs == 0 ? ms : averageMs * 0.9 + ms * 0.1;
        {
            std::lock_guard lock(m_lock);
            smoothed.copyTo(m_maskProb);
            ++m_maskGen;
            m_maskAt = Clock::now();
            // `frame` is this loop's own copy; swapped in, it is never
            // touched again here (the next copy goes to the old buffer).
            std::swap(m_maskFrame, frame);
            m_maskFrameSeq = seen;
        }
        m_maskMs = int(std::lround(averageMs));
    }
}

// --- output ------------------------------------------------------------

void Engine::outputLoop() {
    FrameSink &sink = *m_parts.sink;
    const auto period = std::chrono::microseconds(1'000'000 / std::max(1, m_fps));
    const bool maskUsable = !m_safeModeAtStart && m_parts.masker && m_parts.masker->loaded();

    Clock::time_point lastOutputTry{};
    Clock::time_point lastReader{};
    Settings settings;
    bool firstSettings = true;
    // The background: a picture, or a video loop playing on its own thread.
    Backdrop backdrop(m_size);
    bool backdropTried = false;
    cv::Mat picture;
    long pictureSeq = -1, composedPictureSeq = -1;
    // The picture's light for the edge, kept while the picture stays.
    cv::Mat soft, softFor;
    long softSeq = -2;

    cv::Mat frame, probability, mask, background, out, cardFrame;
    long maskGen = -1, shapedGen = -2, framedGen = -2;
    framing::Follower framer;
    cv::Rect2f framingTarget;
    Clock::time_point framedAt = Clock::now();
    effects::StudioLight studio;
    bool shapedSolid = false;
    int shapedTightness = 0;
    // The shared screen's newest frame, and the camera composed for it.
    cv::Mat screenFrame, cameraOut;
    long screenSeq = -1, composedScreenSeq = -1;
    bool screenShown = false, composedScreenShown = false;
    long seenSeq = -1, composedSeq = -1;
    Clock::time_point frameAt{}, maskAt{}, composedMaskAt{};
    ladder::Level lastLevel = ladder::Level::Card;
    QString cardKey, composedCardKey;
    bool composedOnce = false;

    // The status tag and the away card, drawn again only when their text
    // (or look) changes.
    overlay::Layer tagLayer, awayLayer;
    // The now-playing card, and the one it's fading from.
    overlay::Layer cardLayer, cardBefore;
    // The to-do card: faded in and out, redrawn at once for a tick.
    overlay::Layer todoLayer, todoBefore;
    QString todoIdentity, todoKey;
    bool todoIdentityNull = true;
    Clock::time_point todoAt{};
    QString cardIdentity, musicCardKey;
    bool cardIdentityNull = true;
    Clock::time_point cardAt{};
    QString tagKey, awayKey, composedOverlayKey;
    Clock::time_point personSeenAt = Clock::now(), awaySince{};
    bool away = false;

    // Animations: what the picture glides between. Each runs on its own
    // clock, from wherever it was when its target changed, so a change in
    // the middle of another never jumps.
    using Ms = std::chrono::duration<float, std::milli>;
    constexpr float kMoveMs = 450, kTagMs = 300, kAwayMs = 500, kCardMs = 400;
    auto progress = [](Clock::time_point since, Clock::time_point now, float ms) {
        return since == Clock::time_point{} ? 1.0f : std::min(1.0f, Ms(now - since).count() / ms);
    };
    layout::Geometry geomFrom, geomTo;
    bool geomSet = false;
    Clock::time_point geomAt{};
    cv::Mat lastScreen;  // kept while the screen glides out
    overlay::Layer tagBefore;
    QString tagIdentity;
    Clock::time_point tagAt{};
    float awayFrom = 0, awayTo = 0;
    Clock::time_point awayAt{};
    cv::Mat awayFrame;
    bool lastAnimating = false;

    int framesThisSecond = 0;
    auto statsAt = Clock::now();
    auto next = Clock::now();

    while (m_running) {
        auto now = Clock::now();

        // The virtual camera: looked for again every few seconds while it's
        // missing, so setting it up while Halo runs just works. With several
        // outputs, the ones still missing are tried while the others write.
        if (!sink.complete() && (lastOutputTry == Clock::time_point{} || now - lastOutputTry >= std::chrono::milliseconds(m_timing.outputRetryMs))) {
            lastOutputTry = now;
            QString state, detail;
            const bool ok = sink.open(m_size, &state, &detail);
            updateState([&](EngineState &s) {
                s.output = ok ? QStringLiteral("ok") : state;
                s.outputDetail = ok ? QString() : detail;
                s.outputDevice = sink.device();
                s.pipewire = sink.pipewireState();
            });
            composedOnce = false;
        }

        const QStringList readers = sink.readers();
        if (!readers.isEmpty())
            lastReader = now;
        const bool wanted = m_hold || !readers.isEmpty()
                            || (lastReader != Clock::time_point{} && now - lastReader < std::chrono::milliseconds(m_timing.lingerMs));
        updateState([&](EngineState &s) { s.readers = readers; });

        const Settings latest = this->settings();
        const bool settingsChanged = firstSettings || !(latest == settings);
        settings = latest;
        firstSettings = false;

        // --- the shared screen: its newest frame, when the layout shows it
        // and a stream is running. Without one the camera fills the picture
        // as usual, so a dropped share never goes black.
        const layout::Kind kind = layout::fromName(settings.layout);
        bool screenLive = false;
        if (m_screen) {
            m_screen->wanted = wanted && kind != layout::Kind::Camera;
            std::lock_guard lock(m_screen->lock);
            screenLive = m_screen->live && kind != layout::Kind::Camera;
            if (!screenLive) {
                screenFrame.release();
                screenSeq = -1;
            } else if (m_screen->seq != screenSeq && !m_screen->frame.empty()) {
                m_screen->frame.copyTo(screenFrame);
                screenSeq = m_screen->seq;
            }
        }
        screenShown = screenLive && !screenFrame.empty();
        // The screen alone needs no camera: it is let go, as in standby.
        const bool cameraNeeded = wanted && !(screenLive && !layout::usesCamera(kind));
        if (cameraNeeded != m_cameraWanted) {
            m_cameraWanted = cameraNeeded;
            m_wake.notify_all();
        }
        if (settings.picture != backdrop.path() || !backdropTried) {
            backdropTried = true;
            picture.release();
            pictureSeq = -1;
            if (!backdrop.open(settings.picture))
                qWarning().noquote() << "can't read the background" << settings.picture;
        }

        bool maskBroken;
        {
            std::lock_guard lock(m_lock);
            maskBroken = m_maskBroken;
        }
        // The screen behind you needs to know where you are, effect or not.
        const bool stageOn = screenLive && kind == layout::Kind::Stage;
        // Blur and a picture hide the room; Studio Light alone keeps it,
        // lit differently, so it needs the mask but never hides anything.
        const bool hidesRoom = settings.effect != Settings::Off || stageOn;
        const bool effectOn = hidesRoom || settings.studioLight > 0;
        // With the effect off the model still runs, slowly, to notice you
        // leaving, when the away card is on.
        const bool maskOn = cameraNeeded && maskUsable && !maskBroken && (effectOn || settings.autoAway || settings.centerStage);
        m_maskHz = effectOn ? m_timing.maskHz : m_timing.presenceHz;
        // A loop plays only while it's behind you in a picture someone sees.
        const bool pictureOn = settings.effect == Settings::Picture;
        backdrop.setActive(cameraNeeded && pictureOn);
        if (!pictureOn || !backdrop.latest(picture, &pictureSeq)) {
            picture.release();
            pictureSeq = -1;
        }
        if (maskOn != m_maskWanted) {
            m_maskWanted = maskOn;
            m_wake.notify_all();
        }

        // --- standby: nobody needs the camera. The device is kept fed,
        // slowly, so apps still list it; the next app to open it wakes
        // this loop at once through inotify.
        if (!wanted) {
            if (cardKey != QLatin1String("standby")) {
                cardKey = QStringLiteral("standby");
                cardFrame = card::render(m_size, cv::Mat(), QCoreApplication::translate("Engine", "Starting camera…"));
                composedOnce = false;
            }
            if (sink.isOpen() && !(composedOnce ? sink.writeAgain() : sink.write(cardFrame))) {
                sink.close();
                updateState([](EngineState &s) { s.output = QStringLiteral("failed"); s.outputDetail = QStringLiteral("write failed"); });
            }
            composedOnce = sink.isOpen();
            composedSeq = -1;
            lastLevel = ladder::Level::Card;
            composedCardKey = cardKey;
            updateState([](EngineState &s) { s.level = QStringLiteral("standby"); s.fps = 0; });
            // In short waits, so stop() never waits a whole one out.
            for (auto until = Clock::now() + std::chrono::milliseconds(m_timing.standbyMs); m_running && Clock::now() < until;)
                sink.waitForReaders(100);
            next = Clock::now();
            continue;
        }

        // --- the newest frame and mask, copied out so the other threads
        // never wait on this one.
        QString cameraState;
        {
            std::lock_guard lock(m_lock);
            // With an effect on, show the frame the newest mask was made
            // from, while it is the newest frame or one behind: the edge
            // then sits exactly on you, for at most a frame of delay,
            // instead of trailing your movement. Never a step back in time.
            const bool paired = effectOn && m_maskWanted && m_maskFrameSeq >= 0 && !m_maskFrame.empty()
                                && m_maskFrameSeq >= m_frameSeq - 1 && m_maskFrameSeq >= seenSeq;
            if (paired) {
                if (m_maskFrameSeq != seenSeq) {
                    m_maskFrame.copyTo(frame);
                    seenSeq = m_maskFrameSeq;
                }
            } else if (m_frameSeq != seenSeq && !m_frame.empty() && m_frameAt != Clock::time_point{}) {
                m_frame.copyTo(frame);
                seenSeq = m_frameSeq;
            }
            frameAt = m_frameAt;
            if (m_maskAt != maskAt && !m_maskProb.empty()) {
                if (m_maskGen != maskGen)
                    m_maskProb.copyTo(probability);
                maskGen = m_maskGen;
                maskAt = m_maskAt;
                // Somebody is in the picture when a few percent of it is
                // confidently a person.
                if (size_t(cv::countNonZero(probability > 0.5f)) > probability.total() * 3 / 100)
                    personSeenAt = m_maskAt;
            }
        }
        cameraState = state().camera;
        now = Clock::now();
        const qint64 wallNow = QDateTime::currentMSecsSinceEpoch();

        ladder::Input in;
        in.haveFrame = frameAt != Clock::time_point{} && !frame.empty();
        in.frameAgeMs = in.haveFrame ? std::chrono::duration_cast<std::chrono::milliseconds>(now - frameAt).count() : 0;
        in.effectOn = effectOn;
        in.hidesRoom = hidesRoom;
        in.maskAvailable = maskUsable && !maskBroken;
        in.maskAgeMs = maskAt == Clock::time_point{} ? -1 : std::chrono::duration_cast<std::chrono::milliseconds>(now - maskAt).count();
        const ladder::Level level = ladder::decide(in);

        // --- away: chosen ("Be right back"), or nobody seen for a while.
        // Without a fresh mask Halo can't tell, so it assumes you're there.
        const bool maskFresh = maskOn && in.maskAgeMs >= 0 && in.maskAgeMs <= ladder::maskStaleMs;
        if (!maskFresh)
            personSeenAt = now;
        // While a screen is shown, only a chosen "Be right back" covers it:
        // stepping out of the bubble mid-demo isn't leaving.
        const bool nowAway = (level != ladder::Level::Card || screenShown)
                             && (status::isAway(settings)
                                 || (!screenShown && settings.autoAway && now - personSeenAt > std::chrono::milliseconds(m_timing.awayMs)));
        if (nowAway && !away)
            awaySince = status::isAway(settings) ? now : personSeenAt;
        away = nowAway;

        QColor accent;
        QString music;
        music::NowPlaying nowPlaying;
        {
            QMutexLocker lock(&m_settingsLock);
            accent = m_accent;
            music = m_music;
            nowPlaying = m_card;
        }
        // The tag: the chosen status, or what's playing when there's none.
        const QString statusText = [&] {
            const QString chosen = status::line(settings, wallNow);
            return chosen.isEmpty() ? music : chosen;
        }();
        // The away card fades in and out.
        auto awayNow = [&] { return awayFrom + (awayTo - awayFrom) * layout::ease(progress(awayAt, now, kAwayMs)); };
        if ((away ? 1.0f : 0.0f) != awayTo) {
            awayFrom = awayNow();
            awayTo = away ? 1.0f : 0.0f;
            awayAt = now;
        }
        const float awayMix = awayNow();
        const bool awayMoving = progress(awayAt, now, kAwayMs) < 1.0f;

        QString overlayKey;
        if (away) {
            const QString title = status::awayTitle(settings);
            const QString detail = status::awayDetail(std::chrono::duration_cast<std::chrono::milliseconds>(now - awaySince).count());
            const QString key = title + '|' + detail + '|' + (settings.flipText ? "f" : "") + QString::number(settings.statusSize);
            if (key != awayKey) {
                awayKey = key;
                awayLayer = overlay::away(title, detail, m_size, settings.flipText, settings.statusSize / 100.0);
            }
            overlayKey = QStringLiteral("away|") + awayKey;
        }
        {
            const QString &text = statusText;
            const QString key = text + '|' + settings.statusStyle + '|' + settings.statusCorner + '|' + (settings.flipText ? "f" : "") + accent.name() + QString::number(settings.statusSize);
            // A new status, look or place fades the tag across; the
            // countdown's digits just change.
            const QString identity = settings.status + '|' + settings.statusText + '|' + settings.statusStyle + '|' + settings.statusCorner + '|'
                                     + (settings.flipText ? "f" : "") + QString::number(settings.statusSize)
                                     + (settings.focusEndsAt > wallNow ? "|focus" : "") + (text.isEmpty() ? "|none" : "")
                                     // A new song fades across too.
                                     + (status::line(settings, wallNow).isEmpty() ? QStringLiteral("|music|") + text : QString());
            if (identity != tagIdentity) {
                if (!tagIdentity.isNull()) {
                    tagBefore = tagLayer;
                    tagAt = now;
                }
                tagIdentity = identity;
            }
            if (key != tagKey) {
                tagKey = key;
                tagLayer = overlay::tag(text, overlay::styleFromName(settings.statusStyle), overlay::cornerFromName(settings.statusCorner),
                                        m_size, accent, settings.flipText, settings.statusSize / 100.0);
            }
            if (!away)
                overlayKey = tagKey;
        }
        const bool tagMoving = progress(tagAt, now, kTagMs) < 1.0f;
        if (!tagMoving)
            tagBefore = {};

        // The now-playing card, in its corner; below (or above) the status
        // when they share one.
        overlay::Corner cardCorner = overlay::cornerFromName(settings.musicCorner);
        {
            const bool show = settings.music == QLatin1String("card") && !nowPlaying.title.isEmpty() && !away;
            qint64 positionMs = -1;
            double played = -1;
            if (show && nowPlaying.lengthMs > 0 && nowPlaying.positionMs >= 0) {
                const qint64 steadyMs = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
                positionMs = std::min(nowPlaying.lengthMs, nowPlaying.positionMs + std::max<qint64>(0, steadyMs - nowPlaying.readAtMs));
                played = double(positionMs) / double(nowPlaying.lengthMs);
            }
            const int push = cardCorner == overlay::cornerFromName(settings.statusCorner) && !tagLayer.empty()
                                 ? tagLayer.bgra.rows + std::max(6, m_size.height / 90)
                                 : 0;
            const bool column = settings.musicCard == QLatin1String("column");
            const QString identity = show ? nowPlaying.title + '|' + nowPlaying.artist + '|' + settings.musicCorner + '|' + QString::number(push)
                                                + (column ? "|column" : "") + '|' + QString::number(settings.musicSize)
                                          : QString();
            if (identity != cardIdentity) {
                if (!cardIdentityNull) {
                    cardBefore = cardLayer;
                    cardAt = now;
                }
                cardIdentityNull = false;
                cardIdentity = identity;
            }
            // Drawn again each second, for the bar.
            const QString key = show ? identity + '|' + QString::number(nowPlaying.art.cacheKey()) + (nowPlaying.spotify ? "|s" : "") + '|'
                                           + QString::number(positionMs / 1000) + (settings.flipText ? "|f" : "")
                                     : QString();
            if (key != musicCardKey) {
                musicCardKey = key;
                cardLayer = show ? overlay::nowPlaying(nowPlaying.title, nowPlaying.artist, nowPlaying.art, nowPlaying.spotify, played, cardCorner,
                                                       m_size, settings.flipText, settings.musicSize / 100.0, push, column)
                                 : overlay::Layer{};
            }
            if (!away)
                overlayKey += QStringLiteral("|card|") + musicCardKey;
        }
        const bool cardMoving = progress(cardAt, now, kCardMs) < 1.0f;
        if (!cardMoving)
            cardBefore = {};

        // The to-do list, in its corner, under the status and the music card
        // when they share it.
        const overlay::Corner todoCorner = overlay::cornerFromName(settings.todoCorner);
        {
            const bool show = settings.todoShow && !settings.todos.isEmpty() && !away;
            const int spacing = std::max(6, m_size.height / 90);
            int push = 0;
            if (todoCorner == overlay::cornerFromName(settings.statusCorner) && !tagLayer.empty())
                push += tagLayer.bgra.rows + spacing;
            if (todoCorner == cardCorner && !cardLayer.empty())
                push += cardLayer.bgra.rows + spacing;
            const QString identity = show ? settings.todoCorner + '|' + QString::number(push) : QString();
            if (identity != todoIdentity) {
                if (!todoIdentityNull) {
                    todoBefore = todoLayer;
                    todoAt = now;
                }
                todoIdentityNull = false;
                todoIdentity = identity;
            }
            QList<overlay::TodoRow> rows;
            QString key;
            if (show) {
                const int current = settings.currentTodo(wallNow);
                for (int i = 0; i < settings.todos.size(); ++i) {
                    rows.append({settings.todos[i].text, settings.todos[i].done, i == current});
                    key += settings.todos[i].text + (settings.todos[i].done ? "|x|" : i == current ? "|>|" : "|o|");
                }
                key += identity + accent.name() + (settings.flipText ? "|f" : "") + QString::number(settings.statusSize)
                       + QCoreApplication::translate("Engine", "To do");
            }
            if (key != todoKey) {
                todoKey = key;
                todoLayer = show ? overlay::todoList(QCoreApplication::translate("Engine", "To do"), rows, todoCorner, m_size, accent,
                                                     settings.flipText, settings.statusSize / 100.0, push)
                                 : overlay::Layer{};
            }
            if (!away)
                overlayKey += QStringLiteral("|todo|") + todoKey;
        }
        const bool todoMoving = progress(todoAt, now, kCardMs) < 1.0f;
        if (!todoMoving)
            todoBefore = {};

        if (level == ladder::Level::Card) {
            QString title, detail;
            cv::Mat behind;
            if (cameraState == QLatin1String("busy")) {
                title = QCoreApplication::translate("Engine", "Camera in use");
                detail = QCoreApplication::translate("Engine", "Another app has the camera. Halo takes it back when it's free.");
            } else if (cameraState == QLatin1String("missing") || cameraState == QLatin1String("failed")) {
                title = QCoreApplication::translate("Engine", "No camera");
                detail = QCoreApplication::translate("Engine", "Looking for it…");
            } else if (in.haveFrame) {
                title = QCoreApplication::translate("Engine", "Camera paused");
                detail = QCoreApplication::translate("Engine", "Reconnecting…");
                behind = frame;
            } else {
                title = QCoreApplication::translate("Engine", "Starting camera…");
            }
            const QString key = cameraState + '|' + title + '|' + (behind.empty() ? "" : "frame");
            if (key != cardKey) {
                cardKey = key;
                cardFrame = card::render(m_size, behind, title, detail);
            }
        }

        // --- the layout: which one shows, and where it is on its way there.
        // With no camera picture yet the screen takes its space; with no
        // screen, the camera fills the frame.
        const layout::Kind shownKind = !screenShown ? layout::Kind::Camera
                                       : kind == layout::Kind::Screen || level == ladder::Level::Card ? layout::Kind::Screen
                                                                                                       : kind;
        // The bubble never sits under the status: in the same corner, it
        // moves to the other side.
        overlay::Corner corner = overlay::cornerFromName(settings.bubbleCorner);
        if (corner == overlay::cornerFromName(settings.statusCorner) && !statusText.isEmpty())
            corner = corner == overlay::Corner::TopLeft      ? overlay::Corner::TopRight
                     : corner == overlay::Corner::TopRight   ? overlay::Corner::TopLeft
                     : corner == overlay::Corner::BottomLeft ? overlay::Corner::BottomRight
                                                             : overlay::Corner::BottomLeft;
        // The stage's panel keeps the side chosen for it.
        if (shownKind == layout::Kind::Stage)
            corner = settings.stageSide == QLatin1String("left") ? overlay::Corner::TopLeft : overlay::Corner::TopRight;
        const layout::Geometry target = layout::geometry(shownKind, corner, settings.bubbleSize, m_size);
        auto geomNow = [&] { return layout::mix(geomFrom, geomTo, layout::ease(progress(geomAt, now, kMoveMs))); };
        if (!geomSet) {
            geomFrom = geomTo = target;
            geomSet = true;
        } else if (!(target == geomTo)) {
            geomFrom = geomNow();
            geomTo = target;
            geomAt = now;
        }
        const layout::Geometry geom = geomNow();
        const bool moving = progress(geomAt, now, kMoveMs) < 1.0f;
        if (screenShown)
            lastScreen = screenFrame;
        else if (!moving)
            lastScreen.release();
        // Stage composes the screen into the background, then you over it:
        // no layout pass after. The switch is made halfway through a glide.
        const bool stagePath = geom.behind >= 0.5f;
        const cv::Mat &stageScreen = screenShown ? screenFrame : lastScreen;
        const bool useLayout = (moving || shownKind != layout::Kind::Camera) && !stagePath;
        // Center Stage: the crop follows you. Worked out again only for a
        // new mask; it eases back out to the whole picture when turned
        // off, and stays off in stage, where the screen's panel is part of
        // the picture.
        const bool framingOn = settings.centerStage && !stagePath && level != ladder::Level::Card;
        if (framingOn && maskGen != framedGen) {
            framingTarget = framing::target(probability, m_size);
            framedGen = maskGen;
        }
        const cv::Rect2f crop = framer.step(framingOn ? framingTarget : cv::Rect2f(0, 0, float(m_size.width), float(m_size.height)),
                                            m_size, std::chrono::duration<double>(now - framedAt).count());
        framedAt = now;
        const bool cropped = crop.width < m_size.width - 0.5f;
        const bool animating = moving || tagMoving || awayMoving || cardMoving || todoMoving || framer.moving();

        // Compose only when something changed; otherwise the last frame goes
        // out again without being converted. A camera slower than the clock
        // costs nothing extra.
        const bool changed = out.empty() || settingsChanged || level != lastLevel || overlayKey != composedOverlayKey
                             || animating || lastAnimating
                             || screenShown != composedScreenShown || (screenShown && screenSeq != composedScreenSeq)
                             || (level == ladder::Level::Card ? cardKey != composedCardKey
                                                              : seenSeq != composedSeq
                                                                    || (level == ladder::Level::Effects && (maskAt != composedMaskAt || pictureSeq != composedPictureSeq)));
        // Composed even with no virtual camera to write to, so the preview
        // and snapshots work while it's being set up.
        if (changed) {
            // With a layout, the camera is composed on its own first, then
            // placed with the screen.
            cv::Mat &cam = useLayout ? cameraOut : out;
            const bool cameraShown = !useLayout || geom.cameraAlpha > 0.004f;
            const bool fullyAway = awayMix >= 1.0f && level != ladder::Level::Card;
            if (cameraShown) {
                // While away the effect is never seen; skip composing it.
                if (fullyAway) {
                    frame.copyTo(cam);
                } else switch (level) {
                case ladder::Level::Effects: {
                    const bool usePicture = settings.effect == Settings::Picture && !picture.empty();
                    const bool stageHere = stagePath && !stageScreen.empty();
                    const bool studioOnly = settings.effect == Settings::Off && !stageHere;
                    // The edge is fitted to the picture again only for a new
                    // mask: a reused one is for a frame where nothing moved.
                    const bool solid = usePicture || stageHere;
                    if (maskGen != shapedGen || solid != shapedSolid || settings.edgeTightness != shapedTightness || mask.size() != m_size) {
                        mask = effects::shapeMask(probability, m_size, solid, 0.5f, frame, settings.edgeTightness / 100.0f);
                        shapedGen = maskGen;
                        shapedSolid = solid;
                        shapedTightness = settings.edgeTightness;
                    }
                    // Last frame's `background` may be `picture` or `frame`
                    // itself: let go of it, so nothing below draws into them.
                    if (background.data == picture.data || background.data == frame.data)
                        background.release();
                    if (usePicture && stageHere)
                        // A little softer than you and the screen: it reads as further away.
                        effects::blurBackground(picture, 10, background);
                    else if (usePicture)
                        background = picture;
                    else if (settings.effect == Settings::Blur)
                        effects::blurBackground(frame, settings.blur, background);
                    else if (studioOnly)
                        // Studio Light alone: the room as it is, only dimmed.
                        background = frame;
                    else
                        // Stage with no effect: the room, softened a little.
                        effects::blurBackground(frame, 10, background);
                    // Studio Light dims the room as much as 0.6 of its own
                    // strength, or more when Dim behind asks for more.
                    const int dim = std::max(settings.dimBackground, settings.studioLight * 6 / 10);
                    if (dim > 0) {
                        // A copy for a picture: `picture` is reused every
                        // frame, and `frame` is drawn over it.
                        cv::Mat dimmed;
                        background.convertTo(dimmed, -1, 1.0 - dim * 0.0065, 0);
                        background = dimmed;
                    }
                    if (stageHere) {
                        // Never draw on `picture`: it's reused every frame.
                        if (background.data == picture.data)
                            background = picture.clone();
                        layout::drawPanel(background, stageScreen, geom.screen, geom.screenAlpha, screenShown ? screenSeq : -1);
                    }
                    effects::composite(frame, background, mask, cam);
                    // The room's light over your edge, so the cutout sits in
                    // the scene. Not for Studio Light alone: the room is
                    // already the one around you.
                    if (!studioOnly) {
                        // A picture's light is the same every frame: worked
                        // out once, not 30 times a second. `softFor` holds
                        // on to the picture it was made from, so a new
                        // picture can't come at the same address.
                        const bool still = background.data == picture.data;
                        if (!still || softFor.data != picture.data || softSeq != pictureSeq || soft.size() != background.size()) {
                            soft = effects::softLight(background);
                            softFor = still ? picture : cv::Mat();
                            softSeq = pictureSeq;
                        }
                        effects::lightWrapSoft(cam, soft, mask, usePicture ? 0.3f : 0.2f);
                    }
                    if (settings.studioLight > 0)
                        studio.apply(cam, mask, settings.studioLight);
                    break;
                }
                case ladder::Level::Softened:
                    effects::blurBackground(frame, std::max(settings.blur, 40), cam);
                    break;
                case ladder::Level::Passthrough:
                    // A copy: the status is drawn into `out`, and `frame` may
                    // be composed again.
                    frame.copyTo(cam);
                    break;
                case ladder::Level::Card:
                    cardFrame.copyTo(cam);
                    break;
                }
            }
            if (cameraShown && cropped)
                framing::apply(cam, crop, cam);
            if (useLayout)
                layout::draw(geom, screenShown ? screenFrame : lastScreen, cameraShown ? cameraOut : cv::Mat(), m_size, out);
            else if (stagePath && level != ladder::Level::Effects && !fullyAway)
                // No mask to put you in front: the panel goes over you.
                layout::drawPanel(out, stageScreen, geom.screen, geom.screenAlpha, screenShown ? screenSeq : -1);

            if (level != ladder::Level::Card || screenShown || moving) {
                // The room and you both blurred and dimmed, the card's words
                // over them: clearly "not here", still alive.
                if (awayMix > 0.004f) {
                    effects::blurBackground(out, 60, awayFrame);
                    awayFrame.convertTo(awayFrame, -1, 0.5, 0);
                    overlay::blend(awayFrame, awayLayer);
                }
                if (awayMix < 0.996f) {
                    // The tag fades across, sliding in from its edge when it
                    // appears and out to it when it goes.
                    const float t = layout::ease(progress(tagAt, now, kTagMs));
                    const bool bottom = settings.statusCorner.startsWith(QLatin1String("bottom"));
                    const int slide = (bottom ? 1 : -1) * std::max(6, m_size.height / 24);
                    const bool appearing = tagBefore.empty(), going = tagLayer.empty();
                    overlay::blend(out, tagBefore, 1.0f - t, {0, going ? int(std::lround(t * slide)) : 0});
                    overlay::blend(out, tagLayer, t, {0, appearing ? int(std::lround((1.0f - t) * slide)) : 0});
                    // The card slides in from its side, and out to it.
                    const float c = layout::ease(progress(cardAt, now, kCardMs));
                    const bool fromLeft = cardCorner == overlay::Corner::TopLeft || cardCorner == overlay::Corner::BottomLeft;
                    const int across = (fromLeft ? -1 : 1) * std::max(8, m_size.width / 40);
                    const bool cardIn = cardBefore.empty(), cardOut = cardLayer.empty();
                    overlay::blend(out, cardBefore, 1.0f - c, {cardOut ? int(std::lround(c * across)) : 0, 0});
                    overlay::blend(out, cardLayer, c, {cardIn ? int(std::lround((1.0f - c) * across)) : 0, 0});
                    // The to-do card, the same way from its own side.
                    const float d = layout::ease(progress(todoAt, now, kCardMs));
                    const bool todoFromLeft = todoCorner == overlay::Corner::TopLeft || todoCorner == overlay::Corner::BottomLeft;
                    const int todoAcross = (todoFromLeft ? -1 : 1) * std::max(8, m_size.width / 40);
                    const bool todoIn = todoBefore.empty(), todoOut = todoLayer.empty();
                    overlay::blend(out, todoBefore, 1.0f - d, {todoOut ? int(std::lround(d * todoAcross)) : 0, 0});
                    overlay::blend(out, todoLayer, d, {todoIn ? int(std::lround((1.0f - d) * todoAcross)) : 0, 0});
                }
                if (awayMix >= 0.996f)
                    std::swap(out, awayFrame);
                else if (awayMix > 0.004f)
                    cv::addWeighted(awayFrame, awayMix, out, 1.0 - awayMix, 0, out);
            }
            {
                std::lock_guard lock(m_lock);
                if (m_snapshotWanted && m_snapshot.empty()) {
                    m_snapshot = out.clone();
                    m_wake.notify_all();
                }
            }
            composedSeq = seenSeq;
            composedMaskAt = maskAt;
            composedPictureSeq = pictureSeq;
            composedCardKey = cardKey;
            composedOverlayKey = overlayKey;
            composedScreenSeq = screenSeq;
            composedScreenShown = screenShown;
            lastAnimating = animating;
            lastLevel = level;
            if (level != ladder::Level::Card || screenShown)
                ++framesThisSecond;
        }
        if (sink.isOpen()) {
            // A device opened since the last frame has nothing to repeat yet.
            const bool ok = changed || !composedOnce ? sink.write(out) : sink.writeAgain();
            composedOnce = ok;
            if (!ok) {
                sink.close();
                updateState([](EngineState &s) { s.output = QStringLiteral("failed"); s.outputDetail = QStringLiteral("write failed"); });
            }
        }

        if (now - statsAt >= std::chrono::seconds(1)) {
            const int fps = int(std::lround(framesThisSecond / std::chrono::duration<double>(now - statsAt).count()));
            framesThisSecond = 0;
            statsAt = now;
            const int maskMs = m_maskWanted ? m_maskMs.load() : 0;
            updateState([&](EngineState &s) { s.fps = fps; s.maskMs = maskMs; });
        }
        updateState([&](EngineState &s) {
            s.level = away ? QStringLiteral("away")
                      : screenShown && level == ladder::Level::Card ? QStringLiteral("screen")
                                                                     : ladder::name(level);
        });

        // A fixed clock. After a hiccup it starts again from now rather than
        // writing a burst of frames to catch up.
        next += period;
        if (next < Clock::now())
            next = Clock::now() + period;
        std::this_thread::sleep_until(next);
    }
}

#include "engine.h"

#include "card.h"
#include "effects.h"
#include "overlay.h"
#include "status.h"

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
    m_capture = std::thread([this] { captureLoop(); });
    m_mask = std::thread([this] { maskLoop(); });
    m_output = std::thread([this] { outputLoop(); });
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
            if (!source.open(m_size, m_fps, &error)) {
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
            if (settings().mirror)
                cv::flip(bgr, bgr, 1);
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
    cv::Mat frame, smoothed;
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
        cv::Mat probability;
        QString error;
        try {
            probability = masker->run(frame);
            if (probability.empty())
                error = QStringLiteral("the model returned nothing");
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
            // The smoothing has the same time constant however often the
            // model runs: 0.6 kept per 1/15 s.
            const double keep = std::pow(0.6, sinceLast * 15.0);
            cv::addWeighted(smoothed, keep, probability, 1.0 - keep, 0, smoothed);
        }
        lastRun = started;
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
        averageMs = averageMs == 0 ? ms : averageMs * 0.9 + ms * 0.1;
        {
            std::lock_guard lock(m_lock);
            smoothed.copyTo(m_maskProb);
            m_maskAt = Clock::now();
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
    QString pictureLoaded;
    cv::Mat picture;

    cv::Mat frame, probability, mask, background, out, cardFrame;
    long seenSeq = -1, composedSeq = -1;
    Clock::time_point frameAt{}, maskAt{}, composedMaskAt{};
    ladder::Level lastLevel = ladder::Level::Card;
    QString cardKey, composedCardKey;
    bool composedOnce = false;

    // The status tag and the away card, drawn again only when their text
    // (or look) changes.
    overlay::Layer tagLayer, awayLayer;
    QString tagKey, awayKey, composedOverlayKey;
    Clock::time_point personSeenAt = Clock::now(), awaySince{};
    bool away = false;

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
        if (wanted != m_cameraWanted) {
            m_cameraWanted = wanted;
            m_wake.notify_all();
        }
        updateState([&](EngineState &s) { s.readers = readers; });

        const Settings latest = this->settings();
        const bool settingsChanged = firstSettings || !(latest == settings);
        settings = latest;
        firstSettings = false;
        if (settings.picture != pictureLoaded) {
            pictureLoaded = settings.picture;
            picture.release();
            if (!pictureLoaded.isEmpty()) {
                const cv::Mat image = cv::imread(pictureLoaded.toStdString(), cv::IMREAD_COLOR);
                if (!image.empty())
                    picture = effects::coverFit(image, m_size);
                else
                    qWarning().noquote() << "can't read the picture" << pictureLoaded;
            }
        }

        bool maskBroken;
        {
            std::lock_guard lock(m_lock);
            maskBroken = m_maskBroken;
        }
        const bool effectOn = settings.effect != Settings::Off;
        // With the effect off the model still runs, slowly, to notice you
        // leaving, when the away card is on.
        const bool maskOn = wanted && maskUsable && !maskBroken && (effectOn || settings.autoAway);
        m_maskHz = effectOn ? m_timing.maskHz : m_timing.presenceHz;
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
            sink.waitForReaders(m_timing.standbyMs);
            next = Clock::now();
            continue;
        }

        // --- the newest frame and mask, copied out so the other threads
        // never wait on this one.
        QString cameraState;
        {
            std::lock_guard lock(m_lock);
            if (m_frameSeq != seenSeq && !m_frame.empty() && m_frameAt != Clock::time_point{}) {
                m_frame.copyTo(frame);
                seenSeq = m_frameSeq;
            }
            frameAt = m_frameAt;
            if (m_maskAt != maskAt && !m_maskProb.empty()) {
                m_maskProb.copyTo(probability);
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
        in.maskAvailable = maskUsable && !maskBroken;
        in.maskAgeMs = maskAt == Clock::time_point{} ? -1 : std::chrono::duration_cast<std::chrono::milliseconds>(now - maskAt).count();
        const ladder::Level level = ladder::decide(in);

        // --- away: chosen ("Be right back"), or nobody seen for a while.
        // Without a fresh mask Halo can't tell, so it assumes you're there.
        const bool maskFresh = maskOn && in.maskAgeMs >= 0 && in.maskAgeMs <= ladder::maskStaleMs;
        if (!maskFresh)
            personSeenAt = now;
        const bool nowAway = level != ladder::Level::Card
                             && (status::isAway(settings)
                                 || (settings.autoAway && now - personSeenAt > std::chrono::milliseconds(m_timing.awayMs)));
        if (nowAway && !away)
            awaySince = status::isAway(settings) ? now : personSeenAt;
        away = nowAway;

        QColor accent;
        {
            QMutexLocker lock(&m_settingsLock);
            accent = m_accent;
        }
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
        } else {
            const QString text = status::line(settings, wallNow);
            const QString key = text + '|' + settings.statusStyle + '|' + settings.statusCorner + '|' + (settings.flipText ? "f" : "") + accent.name() + QString::number(settings.statusSize);
            if (key != tagKey) {
                tagKey = key;
                tagLayer = overlay::tag(text, overlay::styleFromName(settings.statusStyle), overlay::cornerFromName(settings.statusCorner),
                                        m_size, accent, settings.flipText, settings.statusSize / 100.0);
            }
            overlayKey = tagKey;
        }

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

        // Compose only when something changed; otherwise the last frame goes
        // out again without being converted. A camera slower than the clock
        // costs nothing extra.
        const bool changed = out.empty() || settingsChanged || level != lastLevel || overlayKey != composedOverlayKey
                             || (level == ladder::Level::Card ? cardKey != composedCardKey
                                                              : seenSeq != composedSeq || (level == ladder::Level::Effects && maskAt != composedMaskAt));
        // Composed even with no virtual camera to write to, so the preview
        // and snapshots work while it's being set up.
        if (changed) {
            // While away the effect is never seen; skip composing it.
            if (!away || level == ladder::Level::Card) switch (level) {
            case ladder::Level::Effects: {
                const bool usePicture = settings.effect == Settings::Picture && !picture.empty();
                mask = effects::shapeMask(probability, m_size, usePicture);
                if (usePicture)
                    background = picture;
                else
                    effects::blurBackground(frame, settings.blur, background);
                effects::composite(frame, background, mask, out);
                break;
            }
            case ladder::Level::Softened:
                effects::blurBackground(frame, std::max(settings.blur, 40), out);
                break;
            case ladder::Level::Passthrough:
                // A copy: the status is drawn into `out`, and `frame` may be
                // composed again.
                frame.copyTo(out);
                break;
            case ladder::Level::Card:
                cardFrame.copyTo(out);
                break;
            }
            if (level != ladder::Level::Card) {
                if (away) {
                    // The room and you both blurred and dimmed, the card's
                    // words over them: clearly "not here", still alive.
                    effects::blurBackground(frame, 60, out);
                    out.convertTo(out, -1, 0.5, 0);
                    overlay::blend(out, awayLayer);
                } else {
                    overlay::blend(out, tagLayer);
                }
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
            composedCardKey = cardKey;
            composedOverlayKey = overlayKey;
            lastLevel = level;
            if (level != ladder::Level::Card)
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
        updateState([&](EngineState &s) { s.level = away ? QStringLiteral("away") : ladder::name(level); });

        // A fixed clock. After a hiccup it starts again from now rather than
        // writing a burst of frames to catch up.
        next += period;
        if (next < Clock::now())
            next = Clock::now() + period;
        std::this_thread::sleep_until(next);
    }
}

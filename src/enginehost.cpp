#include "enginehost.h"

#include <QElapsedTimer>

#include "backdrop.h"
#include "pwcamera.h"
#include "tee.h"

#include "camera.h"
#include "crashguard.h"
#include "loopback.h"
#include "segmenter.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QUrl>

#include <limits>

#include <opencv2/imgcodecs.hpp>

#include <opencv2/core/utils/logger.hpp>

namespace {

std::unique_ptr<Engine> buildEngine(const EngineHost::Options &options, QObject *parent) {
    cv::utils::logging::setLogLevel(cv::utils::logging::LOG_LEVEL_ERROR);
    // One thread: at this model size more threads mostly wait on each other,
    // and cost about twice the CPU for the same frame rate.
    cv::setNumThreads(1);

    const Settings settings = Settings::load(options.settingsPath);
    const bool safeMode = options.forceSafeMode || CrashGuard(options.crashFile).recordStart(QDateTime::currentMSecsSinceEpoch());
    if (safeMode)
        qWarning() << "starting in safe mode: the camera passes through with no model";

    Engine::Parts parts;
    parts.source = std::make_unique<V4l2Camera>(settings.camera);
    // One extra camera, "Halo", as a PipeWire node: what Discord and browsers
    // list, beside the real camera and without touching it. The /dev/video
    // device is written only when one is named in the settings, for apps
    // that open devices themselves: an unnamed one would be found by its
    // label and could add a second entry to call apps' lists.
    std::vector<std::unique_ptr<FrameSink>> outputs;
    outputs.push_back(std::make_unique<PipeWireCamera>(settings.label, settings.fps));
    if (!settings.output.isEmpty())
        outputs.push_back(std::make_unique<Loopback>(settings.label, settings.output));
    parts.sink = std::make_unique<TeeSink>(std::move(outputs));
    if (!safeMode) {
        QFile model(QStringLiteral(":/model/selfie.tflite"));
        auto segmenter = std::make_unique<Segmenter>();
        std::string error;
        if (model.open(QIODevice::ReadOnly)) {
            const QByteArray bytes = model.readAll();
            if (!segmenter->load(std::vector<uchar>(bytes.begin(), bytes.end()), &error))
                qWarning() << "the person model couldn't load:" << error.c_str();
        }
        parts.masker = std::move(segmenter);
    }
    return std::make_unique<Engine>(std::move(parts), settings, safeMode, parent);
}

}  // namespace

EngineHost::Options EngineHost::defaultOptions() {
    Options o;
    o.settingsPath = Settings::defaultPath();
    o.socketPath = control::socketPath();
    o.crashFile = QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation) + QStringLiteral("/halo/starts");
    o.backgroundsDir = backdrop::folder();
    o.watchMusic = true;
    return o;
}

EngineHost::EngineHost(const Options &options, QObject *parent)
    : EngineHost(options, buildEngine(options, nullptr), parent) {}

EngineHost::EngineHost(const Options &options, std::unique_ptr<Engine> engine, QObject *parent)
    : QObject(parent),
      m_options(options),
      m_engine(std::move(engine)),
      m_server([this](const QJsonObject &request, quintptr client) { return handle(request, client); }) {
    connect(&m_server, &ControlServer::clientGone, this, [this](quintptr client) {
        // A window that closes or crashes lets go of the camera.
        if (m_holds.remove(client))
            m_engine->setHold(!m_holds.isEmpty());
    });

    // State changes come from three threads, sometimes several at once;
    // they are sent to clients together, at most every 100 ms.
    m_broadcast.setSingleShot(true);
    m_broadcast.setInterval(100);
    connect(&m_broadcast, &QTimer::timeout, this, [this] { m_server.broadcast(snapshot()); });
    connect(m_engine.get(), &Engine::stateChanged, this, [this] {
        if (!m_broadcast.isActive())
            m_broadcast.start();
        syncMusic();  // a call starting or ending
    }, Qt::QueuedConnection);
    connect(&m_music, &MusicWatcher::changed, this, &EngineHost::syncMusic);

    // A shared screen is never brought back by itself: after a restart
    // the call sees the camera until the screen is asked for again.
    m_engine->setScreen(&m_screenFrames);
    if (m_engine->settings().layout != QLatin1String("camera")) {
        Settings settings = m_engine->settings();
        settings.layout = QStringLiteral("camera");
        m_engine->setSettings(settings);
    }
    connect(&m_portal, &ScreenPortal::started, this, [this](int fd, quint32 node, const QString &token) {
        const Settings settings = m_engine->settings();
        m_screenFeed = std::make_unique<ScreenFeed>(&m_screenFrames, cv::Size(settings.width & ~1, settings.height & ~1), settings.fps);
        QString error;
        if (!m_screenFeed->open(fd, node, &error)) {
            m_screenFeed.reset();
            m_portal.stop();
            screenOver(QStringLiteral("failed"), error);
            return;
        }
        qInfo() << "sharing a screen";
        m_engine->setScreenState(QStringLiteral("live"), QString());
        m_screenWatch.start();
        if (token != settings.screenToken) {
            Settings next = m_engine->settings();
            next.screenToken = token;
            apply(next);
        }
        // Changed while the picker was up.
        syncScreen();
    });
    connect(&m_portal, &ScreenPortal::failed, this, [this](const QString &reason, bool cancelled) {
        if (!cancelled)
            qWarning().noquote() << "screen share failed:" << reason;
        screenOver(cancelled ? QStringLiteral("off") : QStringLiteral("failed"), cancelled ? QString() : reason);
    });
    // The stream ends from PipeWire's thread; checked here, twice a second.
    m_screenWatch.setInterval(500);
    connect(&m_screenWatch, &QTimer::timeout, this, [this] {
        if (m_screenFeed && m_screenFeed->ended()) {
            qInfo() << "the shared screen ended";
            stopScreen();
            screenOver(QStringLiteral("ended"), QStringLiteral("the shared window or monitor went away"));
        }
    });

    // The first run draws the starter backgrounds, off the event loop: the
    // loop takes a few seconds to render.
    if (m_engine->settings().backgrounds.isEmpty() && !m_options.backgroundsDir.isEmpty()) {
        const Settings settings = m_engine->settings();
        const QString dir = m_options.backgroundsDir;
        const cv::Size size(settings.width & ~1, settings.height & ~1);
        m_starters = std::thread([this, dir, size] {
            const QStringList paths = backdrop::makeStarters(dir, size);
            QMetaObject::invokeMethod(this, [this, paths] { startersMade(paths); }, Qt::QueuedConnection);
        });
    }

    m_focusEnd.setSingleShot(true);
    connect(&m_focusEnd, &QTimer::timeout, this, &EngineHost::focusEnded);
    armFocusEnd(m_engine->settings());

    m_healthy.setSingleShot(true);
    m_healthy.setInterval(int(CrashGuard::healthyAfterMs));
    connect(&m_healthy, &QTimer::timeout, this, [this] { CrashGuard(m_options.crashFile).markHealthy(); });
}

EngineHost::~EngineHost() {
    // The server closes its clients as it is destroyed, after m_holds is
    // gone; a "client gone" then must not reach this half-destroyed object.
    disconnect(&m_server, nullptr, this, nullptr);
    disconnect(&m_portal, nullptr, this, nullptr);
    // Each step timed: systemd allows the engine little time to stop, and
    // the journal then says which part was slow.
    QElapsedTimer clock;
    clock.start();
    QStringList took;
    auto step = [&](const char *name, auto &&run) {
        const qint64 at = clock.elapsed();
        run();
        took << QStringLiteral("%1 %2 ms").arg(QLatin1String(name)).arg(clock.elapsed() - at);
    };
    step("starters", [&] {
        if (m_starters.joinable())
            m_starters.join();
    });
    step("screen", [&] { m_screenFeed.reset(); });
    step("portal", [&] { m_portal.stop(); });
    step("engine", [&] { m_engine->stop(); });
    qInfo().noquote() << "stopped in" << clock.elapsed() << "ms:" << took.join(QStringLiteral(", "));
}

void EngineHost::apply(const Settings &settings) {
    m_engine->setSettings(settings);
    syncMusic();
    armFocusEnd(settings);
    if (!settings.save(m_options.settingsPath))
        qWarning() << "couldn't save the settings to" << m_options.settingsPath;
    m_server.broadcast(snapshot());
}

void EngineHost::armFocusEnd(const Settings &settings) {
    const qint64 left = settings.focusEndsAt - QDateTime::currentMSecsSinceEpoch();
    if (left > 0 && !settings.focusTask.isEmpty())
        m_focusEnd.start(int(std::min<qint64>(left + 200, std::numeric_limits<int>::max())));
    else
        m_focusEnd.stop();
}

void EngineHost::focusEnded() {
    const Settings settings = m_engine->settings();
    bool open = false;
    for (const Todo &t : settings.todos)
        open = open || (!t.done && t.text == settings.focusTask);
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!open)
        return;
    if (!bus.isConnected()) {
        qWarning().noquote() << "focus over, but there is no session bus to ask on";
        return;
    }
    static bool listening = false;
    if (!listening)
        listening = bus.connect(QStringLiteral("org.freedesktop.Notifications"), QStringLiteral("/org/freedesktop/Notifications"),
                                QStringLiteral("org.freedesktop.Notifications"), QStringLiteral("ActionInvoked"), this,
                                SLOT(notificationAction(uint, QString)));
    QDBusMessage notify = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.Notifications"),
                                                         QStringLiteral("/org/freedesktop/Notifications"),
                                                         QStringLiteral("org.freedesktop.Notifications"), QStringLiteral("Notify"));
    notify << QStringLiteral("Halo") << m_focusNote << QStringLiteral("halo")
           << QCoreApplication::translate("Engine", "Focus time is up")
           << QCoreApplication::translate("Engine", "Did you finish “%1”?").arg(settings.focusTask)
           << QStringList{QStringLiteral("done"), QCoreApplication::translate("Engine", "Done"),
                          QStringLiteral("later"), QCoreApplication::translate("Engine", "Not yet")}
           << QVariantMap{{QStringLiteral("urgency"), QVariant::fromValue(uchar(1))}} << int(0);
    const QDBusReply<uint> reply = bus.call(notify, QDBus::Block, 2000);
    if (reply.isValid()) {
        m_focusNote = reply.value();
        m_focusNoteTask = settings.focusTask;
        qInfo().noquote() << "focus over: asked whether the task is done";
    } else {
        qWarning().noquote() << "focus over, but the notification failed:" << reply.error().message();
    }
}

void EngineHost::notificationAction(uint id, const QString &action) {
    if (id == 0 || id != m_focusNote)
        return;
    m_focusNote = 0;
    if (action != QLatin1String("done"))
        return;
    Settings settings = m_engine->settings();
    if (settings.finishTodo(m_focusNoteTask))
        apply(settings);
}

void EngineHost::startersMade(const QStringList &paths) {
    Settings settings = m_engine->settings();
    while (settings.backgrounds.size() < backdrop::kSlots)
        settings.backgrounds << QString();
    for (int i = 0; i < backdrop::kSlots && i < paths.size(); ++i)
        if (settings.backgrounds[i].isEmpty())
            settings.backgrounds[i] = paths[i];
    qInfo() << "starter backgrounds ready";
    apply(settings);
}

QJsonObject EngineHost::handleBackground(const QJsonObject &request) {
    const QString action = request.value("action").toString();
    const int slot = request.value("slot").toInt() - 1;  // 1..6 as people count
    if (slot < 0 || slot >= backdrop::kSlots)
        return {{"ok", false}, {"error", QStringLiteral("background slots go from 1 to 6")}};
    Settings settings = m_engine->settings();
    while (settings.backgrounds.size() < backdrop::kSlots)
        settings.backgrounds << QString();
    const QString dir = m_options.backgroundsDir;
    // Only files Halo copied are ever deleted.
    auto forget = [&](const QString &path) {
        if (!path.isEmpty() && !dir.isEmpty() && QFileInfo(path).absolutePath() == QDir(dir).absolutePath()) {
            QFile::remove(path);
            QFile::remove(backdrop::thumbPath(path));
        }
    };

    if (action == QLatin1String("clear")) {
        const QString old = settings.backgrounds[slot];
        settings.backgrounds[slot].clear();
        if (settings.background == slot || settings.picture == old) {
            settings.background = -1;
            settings.picture.clear();
            if (settings.effect == Settings::Picture)
                settings.effect = Settings::Blur;
            if (settings.lastEffect == Settings::Picture)
                settings.lastEffect = Settings::Blur;
        }
        apply(settings);
        forget(old);
        return snapshot();
    }
    if (action != QLatin1String("add"))
        return {{"ok", false}, {"error", QStringLiteral("background takes add or clear")}};
    if (dir.isEmpty())
        return {{"ok", false}, {"error", QStringLiteral("no folder for backgrounds")}};

    QString path = request.value("path").toString();
    if (path.startsWith(QLatin1String("file://")))
        path = QUrl(path).toLocalFile();
    const QFileInfo file(path);
    if (!file.isFile())
        return {{"ok", false}, {"error", QStringLiteral("no file at %1").arg(path)}};
    if (file.size() > 1024LL * 1024 * 1024)
        return {{"ok", false}, {"error", QStringLiteral("%1 is over 1 GB; trim the loop first").arg(file.fileName())}};
    const cv::Mat first = backdrop::firstFrame(file.absoluteFilePath());
    if (first.empty())
        return {{"ok", false}, {"error", QStringLiteral("can't read %1 as a picture or a video").arg(file.fileName())}};

    QDir().mkpath(dir);
    const QString suffix = file.suffix().isEmpty() ? QStringLiteral("jpg") : file.suffix().toLower();
    const QString copy = QStringLiteral("%1/slot%2-%3.%4").arg(dir).arg(slot + 1).arg(QDateTime::currentMSecsSinceEpoch()).arg(suffix);
    if (!QFile::copy(file.absoluteFilePath(), copy))
        return {{"ok", false}, {"error", QStringLiteral("couldn't copy %1 into %2").arg(file.fileName(), dir)}};
    backdrop::writeThumb(first, backdrop::thumbPath(copy));

    const QString old = settings.backgrounds[slot];
    settings.backgrounds[slot] = copy;
    settings.set(QStringLiteral("background"), QString::number(slot + 1));
    apply(settings);
    if (old != copy)
        forget(old);
    return snapshot();
}

void EngineHost::syncScreen() {
    const Settings settings = m_engine->settings();
    const bool want = settings.layout != QLatin1String("camera");
    if (!want) {
        if (m_screenFeed || m_portal.active() || m_portal.busy()) {
            stopScreen();
            m_engine->setScreenState(QStringLiteral("off"), QString());
        }
        return;
    }
    if (m_portal.busy())
        return;  // the picker is up; started() syncs again
    // The pointer is chosen when the share starts: switching it starts
    // again, with the remembered pick, so no picker shows.
    if (m_screenFeed && settings.pointer != m_screenPointer)
        stopScreen();
    if (!m_screenFeed)
        startScreen();
}

void EngineHost::startScreen() {
    const Settings settings = m_engine->settings();
    m_screenPointer = settings.pointer;
    m_engine->setScreenState(QStringLiteral("picking"), QString());
    m_portal.start(settings.pointer, settings.screenToken);
}

void EngineHost::stopScreen() {
    m_screenWatch.stop();
    m_screenFeed.reset();
    m_portal.stop();
}

void EngineHost::screenOver(const QString &state, const QString &detail) {
    stopScreen();
    m_engine->setScreenState(state, detail);
    Settings settings = m_engine->settings();
    if (settings.layout != QLatin1String("camera")) {
        settings.layout = QStringLiteral("camera");
        apply(settings);
    }
}

bool EngineHost::start(QString *error) {
    if (!m_server.listen(m_options.socketPath, error))
        return false;
    m_engine->start();
    m_healthy.start();
    if (m_options.watchMusic)
        m_music.start();
    return true;
}

void EngineHost::syncMusic() {
    const Settings settings = m_engine->settings();
    const QList<music::Player> players = m_music.players();
    const music::Player *playing = music::pick(players);
    music::NowPlaying card;
    if (playing && settings.music == QLatin1String("card")) {
        card.title = playing->title;
        card.artist = playing->artists.join(QStringLiteral(", "));
        card.art = m_music.art(playing->artUrl);
        card.spotify = music::isSpotify(*playing);
        card.lengthMs = playing->lengthMs;
        card.positionMs = playing->positionMs;
        card.readAtMs = m_music.readAtMs();
    }
    m_engine->setMusic(settings.music == QLatin1String("card") ? QString() : music::line(playing, settings.music), card);

    // A call is an app watching other than Halo's own window.
    QStringList watching = m_engine->state().readers;
    watching.removeAll(QStringLiteral("Halo"));
    const bool inCall = !watching.isEmpty();
    if (settings.musicPause && inCall && playing && m_pausedForCall.isEmpty()) {
        m_pausedForCall = playing->service;
        m_music.pause(m_pausedForCall);
    } else if (!m_pausedForCall.isEmpty() && (!inCall || !settings.musicPause)) {
        // Played again only if it's still paused: music started or stopped
        // by hand during the call is left as it is.
        for (const music::Player &p : players)
            if (p.service == m_pausedForCall && p.status == QLatin1String("Paused"))
                m_music.play(p.service);
        m_pausedForCall.clear();
    }
}

QJsonObject EngineHost::snapshot() const {
    return {{"ok", true}, {"settings", m_engine->settings().toJson()}, {"state", m_engine->state().toJson()}};
}

QJsonObject EngineHost::handle(const QJsonObject &request, quintptr client) {
    const QString cmd = request.value("cmd").toString();
    if (cmd == QLatin1String("get") || cmd == QLatin1String("subscribe"))
        return snapshot();
    if (cmd == QLatin1String("hold")) {
        if (request.value("on").toBool())
            m_holds.insert(client);
        else
            m_holds.remove(client);
        m_engine->setHold(!m_holds.isEmpty());
        return snapshot();
    }
    if (cmd == QLatin1String("snapshot")) {
        // Blocks the socket for at most a second; only the CLI asks.
        const QString path = request.value("path").toString();
        if (path.isEmpty())
            return {{"ok", false}, {"error", QStringLiteral("snapshot needs a path")}};
        const cv::Mat shot = m_engine->snapshot(1000);
        if (shot.empty())
            return {{"ok", false}, {"error", QStringLiteral("no frame: the camera is in standby; hold it first")}};
        if (!cv::imwrite(path.toStdString(), shot))
            return {{"ok", false}, {"error", QStringLiteral("couldn't write %1").arg(path)}};
        QJsonObject reply = snapshot();
        reply.insert("path", path);
        return reply;
    }
    if (cmd == QLatin1String("set")) {
        Settings settings = m_engine->settings();
        const QJsonValue value = request.value("value");
        const QString text = value.isBool() ? (value.toBool() ? QStringLiteral("on") : QStringLiteral("off"))
                             : value.isDouble() ? QString::number(value.toInt())
                                                : value.toString();
        const QString key = request.value("key").toString();
        if (key == QLatin1String("screenToken"))
            return {{"ok", false}, {"error", QStringLiteral("unknown setting screenToken")}};
        const QString error = settings.set(key, text);
        if (!error.isEmpty())
            return {{"ok", false}, {"error", error}};
        apply(settings);
        syncScreen();
        return snapshot();
    }
    if (cmd == QLatin1String("background"))
        return handleBackground(request);
    if (cmd == QLatin1String("screen")) {
        // "pick": forget the last pick and show the desktop's picker, keeping
        // the layout (or you in a bubble, from the camera alone). "stop":
        // back to the camera.
        const QString action = request.value("action").toString();
        Settings settings = m_engine->settings();
        if (action == QLatin1String("stop")) {
            settings.layout = QStringLiteral("camera");
        } else if (action == QLatin1String("pick")) {
            settings.screenToken.clear();
            if (settings.layout == QLatin1String("camera"))
                settings.layout = QStringLiteral("bubble");
            stopScreen();
        } else {
            return {{"ok", false}, {"error", QStringLiteral("screen takes pick or stop")}};
        }
        apply(settings);
        syncScreen();
        return snapshot();
    }
    return {{"ok", false}, {"error", QStringLiteral("unknown command %1").arg(cmd)}};
}

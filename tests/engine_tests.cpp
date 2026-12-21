// The engine on fakes: a camera that can stall or be busy, a virtual camera
// that counts what it is sent, and a model that can be slow or throw. These
// are the promises Halo makes during a call, tested without any hardware.

#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include "backdrop.h"
#include "cli.h"
#include "control.h"
#include "crashguard.h"
#include "devices.h"
#include "effects.h"
#include "framing.h"
#include "engine.h"
#include "enginehost.h"
#include "ladder.h"
#include "layout.h"
#include "music.h"
#include "screen.h"
#include "segmenter.h"
#include "overlay.h"
#include "status.h"
#include "settings.h"
#include "fakes.h"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <atomic>
#include <mutex>
#include <thread>

using namespace std::chrono_literals;

using namespace fakes;

namespace {

// Writes the sink got over `ms`, new and repeated.
long writesOver(FakeSink *sink, int ms) {
    const long before = sink->total();
    QTest::qWait(ms);
    return sink->total() - before;
}

}  // namespace

// A player as the media bus describes one.
music::Player makePlayer(const QString &service, const QString &status, const QString &title, const QStringList &artists) {
    music::Player p;
    p.service = service;
    p.status = status;
    p.title = title;
    p.artists = artists;
    return p;
}

class EngineTests : public QObject {
    Q_OBJECT

private slots:
    // --- the ladder ---------------------------------------------------

    void ladderNeverShowsTheRoomWhenTheMaskIsMissing() {
        ladder::Input in;
        in.haveFrame = true;
        in.frameAgeMs = 10;
        in.effectOn = true;
        in.maskAvailable = true;
        in.maskAgeMs = 20;
        QCOMPARE(ladder::decide(in), ladder::Level::Effects);
        in.maskAgeMs = -1;
        QCOMPARE(ladder::decide(in), ladder::Level::Softened);
        in.maskAgeMs = ladder::maskStaleMs + 1;
        QCOMPARE(ladder::decide(in), ladder::Level::Softened);
        in.maskAgeMs = 20;
        in.maskAvailable = false;
        QCOMPARE(ladder::decide(in), ladder::Level::Softened);
        in.effectOn = false;
        QCOMPARE(ladder::decide(in), ladder::Level::Passthrough);
    }

    void ladderShowsACardWhenTheCameraStalls() {
        ladder::Input in;
        QCOMPARE(ladder::decide(in), ladder::Level::Card);
        in.haveFrame = true;
        in.frameAgeMs = ladder::frameStaleMs + 1;
        QCOMPARE(ladder::decide(in), ladder::Level::Card);
    }

    // --- the crash guard ----------------------------------------------

    void crashGuardTurnsOnSafeModeAfterThreeQuickStarts() {
        QTemporaryDir dir;
        CrashGuard guard(dir.filePath("starts"));
        QVERIFY(!guard.recordStart(1000));
        QVERIFY(!guard.recordStart(2000));
        QVERIFY(guard.recordStart(3000));
    }

    void crashGuardForgetsOldStartsAndHealthyRuns() {
        QTemporaryDir dir;
        CrashGuard guard(dir.filePath("starts"));
        QVERIFY(!guard.recordStart(0));
        QVERIFY(!guard.recordStart(1000));
        QVERIFY(!guard.recordStart(1000 + CrashGuard::windowMs + 1));  // the first two expired
        guard.markHealthy();
        QVERIFY(!guard.recordStart(1000 + CrashGuard::windowMs + 2));
        QVERIFY(!guard.recordStart(1000 + CrashGuard::windowMs + 3));
    }

    // --- settings -----------------------------------------------------

    void settingsSurviveAGarbledFile() {
        const Settings s = Settings::fromJson(QJsonDocument::fromJson(
            "{\"effect\":\"sparkles\",\"blur\":9000,\"width\":13,\"fps\":-4,\"mirror\":\"yes\",\"label\":\"\"}").object());
        QCOMPARE(s.effect, int(Settings::Blur));
        QCOMPARE(s.blur, 100);
        QCOMPARE(s.width, 320);
        QCOMPARE(s.fps, 5);
        QCOMPARE(s.label, QStringLiteral("Halo"));
        // The first builds' label is the real camera's name: never kept.
        QCOMPARE(Settings::fromJson({{"label", "FaceTime HD Camera"}}).label, QStringLiteral("Halo"));
        QCOMPARE(Settings::fromJson({{"label", "Halo Camera"}}).label, QStringLiteral("Halo"));
    }

    void settingsToggleBringsBackTheLastEffect() {
        Settings s;
        QVERIFY(s.set("effect", "picture").isEmpty());
        QVERIFY(s.set("effect", "toggle").isEmpty());
        QCOMPARE(s.effect, int(Settings::Off));
        QVERIFY(s.set("effect", "toggle").isEmpty());
        QCOMPARE(s.effect, int(Settings::Picture));
        QVERIFY(!s.set("blur", "0").isEmpty());
        QVERIFY(!s.set("mirror", "sideways").isEmpty());
        QVERIFY(!s.set("nonsense", "1").isEmpty());
        QVERIFY(s.set("mirror", "toggle").isEmpty());
        QVERIFY(s.mirror);
    }

    void settingsSaveAndLoad() {
        QTemporaryDir dir;
        Settings s;
        s.blur = 42;
        s.mirror = true;
        const QString path = dir.filePath("nested/settings.json");
        QVERIFY(s.save(path));
        QCOMPARE(Settings::load(path), s);
        QCOMPARE(Settings::load(dir.filePath("missing.json")), Settings());
    }

    // --- devices ------------------------------------------------------

    void devicesPickTheMacCameraAndOnlyOurLoopback() {
        QList<devices::Node> nodes{
            {"/dev/video0", "apple-isp", "apple-isp", true, false},
            {"/dev/video10", "apple-prores", "apple-prores", true, true},
            {"/dev/video42", "FaceTime HD Camera (Effects)", "v4l2 loopback", true, false},
        };
        QCOMPARE(devices::pickCamera(nodes), QStringLiteral("/dev/video0"));
        // Another app's loopback is never taken.
        QCOMPARE(devices::pickOutput(nodes, "Halo Camera"), QString());
        // The real camera can carry the same card name as ours; only a
        // loopback is ever written.
        nodes[0].card = "Halo Camera";
        QCOMPARE(devices::pickOutput(nodes, "Halo Camera"), QString());
        nodes << devices::Node{"/dev/video43", "Halo Camera", "v4l2 loopback", true, false};
        QCOMPARE(devices::pickOutput(nodes, "Halo Camera"), QStringLiteral("/dev/video43"));
        QCOMPARE(devices::pickCamera(nodes, "/dev/video99"), QStringLiteral("/dev/video0"));
    }

    // --- quality ------------------------------------------------------

    void studioLightAloneNeverHidesTheRoom() {
        ladder::Input in;
        in.haveFrame = true;
        in.effectOn = true;
        in.maskAvailable = true;
        in.maskAgeMs = -1;
        // Blur with no mask yet: the room is softened, never shown raw.
        QCOMPARE(ladder::decide(in), ladder::Level::Softened);
        // Studio Light alone with no mask: the camera as it is.
        in.hidesRoom = false;
        QCOMPARE(ladder::decide(in), ladder::Level::Passthrough);
        in.maskAgeMs = 10;
        QCOMPARE(ladder::decide(in), ladder::Level::Effects);
    }

    void centerStageFramesTheHeadAndShoulders() {
        const cv::Size frame(1280, 720);
        // Nobody: the whole picture.
        cv::Mat prob(144, 256, CV_32F, cv::Scalar(0));
        QCOMPARE(framing::target(prob, frame), cv::Rect2f(0, 0, 1280, 720));
        // Someone on the right: shoulders 40 wide from row 40 down.
        cv::rectangle(prob, cv::Rect(170, 40, 40, 104), cv::Scalar(1), cv::FILLED);
        const cv::Rect2f t = framing::target(prob, frame);
        QVERIFY(t.width < 1280 && t.width >= 640);            // zoomed in, at most 2x
        QVERIFY(std::abs(t.width / t.height - 16.0f / 9.0f) < 0.01f);
        QVERIFY(t.x + t.width / 2 > 900);                        // centred on them
        QVERIFY(t.y < 40 * 5 && t.y + t.height > 40 * 5);        // the head inside, with room above
        QVERIFY(t.x >= 0 && t.y >= 0 && t.x + t.width <= 1280.5f && t.y + t.height <= 720.5f);
    }

    void centerStageMovesOnlyForARealMove() {
        const cv::Size frame(1280, 720);
        framing::Follower f;
        const cv::Rect2f a(200, 50, 800, 450);
        QCOMPARE(f.step(a, frame, 0.033), a);  // the first target is taken at once
        // A nod: well inside the dead zone, so the picture stays.
        QCOMPARE(f.step(cv::Rect2f(230, 60, 800, 450), frame, 0.033), a);
        QVERIFY(!f.moving());
        // Leaning over: it glides there, not jumps, and arrives.
        const cv::Rect2f b(450, 50, 800, 450);
        const cv::Rect2f first = f.step(b, frame, 0.033);
        QVERIFY(first.x > a.x && first.x < b.x);
        QVERIFY(f.moving());
        cv::Rect2f now;
        for (int i = 0; i < 60; ++i)
            now = f.step(b, frame, 0.033);
        QCOMPARE(now, b);
        QVERIFY(!f.moving());
    }

    void studioLightLiftsOnlyThePerson() {
        cv::Mat bgr(20, 40, CV_8UC3, cv::Scalar(60, 60, 60));
        cv::Mat mask(20, 40, CV_32F, cv::Scalar(0));
        mask.colRange(20, 40).setTo(1.0f);
        effects::StudioLight light;
        light.apply(bgr, mask, 80);
        QCOMPARE(int(bgr.at<cv::Vec3b>(10, 5)[1]), 60);
        QVERIFY(bgr.at<cv::Vec3b>(10, 30)[1] > 75);
        Settings s;
        QVERIFY(s.set("studioLight", "70").isEmpty());
        QCOMPARE(s.studioLight, 70);
        QVERIFY(!s.set("studioLight", "170").isEmpty());
        QVERIFY(s.set("centerStage", "on").isEmpty());
        QVERIFY(s.centerStage);
        QCOMPARE(Settings::fromJson(s.toJson()), s);
    }

    // --- to-do list ----------------------------------------------------

    void todoListKeepsItsOrderAndLimits() {
        Settings s;
        QVERIFY(s.set("todoAdd", "  write   the report ").isEmpty());
        QVERIFY(s.set("todoAdd", "reply to Ana").isEmpty());
        QVERIFY(s.set("todoAdd", "book the room").isEmpty());
        QCOMPARE(s.todos.size(), 3);
        QCOMPARE(s.todos[0].text, QStringLiteral("write the report"));  // spaces tidied
        QVERIFY(!s.set("todoAdd", "   ").isEmpty());
        QVERIFY(s.set("todoDone", "1").isEmpty());
        QVERIFY(s.todos[0].done);
        QVERIFY(!s.set("todoDone", "4").isEmpty());
        QVERIFY(!s.set("todoDone", "0").isEmpty());
        QVERIFY(s.set("todoTop", "3").isEmpty());
        QCOMPARE(s.todos[0].text, QStringLiteral("book the room"));
        QVERIFY(s.set("todoToggle", "2").isEmpty());
        QVERIFY(!s.todos[1].done);
        QVERIFY(s.set("todoRemove", "1").isEmpty());
        QCOMPARE(s.todos.size(), 2);
        QCOMPARE(Settings::fromJson(s.toJson()), s);
        for (int i = s.todos.size(); i < Settings::kMaxTodos; ++i)
            QVERIFY(s.set("todoAdd", QString::number(i)).isEmpty());
        QVERIFY(!s.set("todoAdd", "one too many").isEmpty());
        s.set("todoDone", "2");
        QVERIFY(s.set("todoClear", "done").isEmpty());
        QVERIFY(std::none_of(s.todos.begin(), s.todos.end(), [](const Todo &t) { return t.done; }));
        QVERIFY(s.set("todoClear", "all").isEmpty());
        QVERIFY(s.todos.isEmpty());
    }

    void focusIsForTheFirstOpenTask() {
        Settings s;
        s.set("todoAdd", "done already");
        s.set("todoAdd", "write the report");
        s.set("todoAdd", "reply to Ana");
        s.set("todoDone", "1");
        const qint64 now = 1'000'000;
        QVERIFY(s.set("focus", "25", now).isEmpty());
        QCOMPARE(s.focusTask, QStringLiteral("write the report"));
        QCOMPARE(s.currentTodo(now), 1);
        // Moving tasks around keeps the session on the same one.
        s.set("todoTop", "3");
        QCOMPARE(s.currentTodo(now), 2);
        // Once the countdown is over, nothing is being worked on.
        QCOMPARE(s.currentTodo(now + 26 * 60'000), -1);
        QVERIFY(s.finishTodo("write the report"));
        QVERIFY(!s.finishTodo("write the report"));
        QCOMPARE(s.currentTodo(now), -1);
        // The bar is told, with the task being worked on.
        s.set("focus", "10", now);
        const QJsonObject bar = cli::barSummary({{"ok", true}, {"settings", s.toJson()}, {"state", QJsonObject{}}}, now);
        QCOMPARE(bar.value("todos").toArray().size(), 3);
        QCOMPARE(bar.value("currentTodo").toInt(), 0);  // "reply to Ana", now on top
    }

    void todoCardFitsTheFrame() {
        const cv::Size frame(1280, 720);
        QVERIFY(overlay::todoList("To do", {}, overlay::Corner::TopLeft, frame, Qt::red, false).empty());
        QList<overlay::TodoRow> rows;
        for (int i = 0; i < Settings::kMaxTodos; ++i)
            rows.append({QString(80, 'w'), i % 3 == 0, i == 1});
        for (const overlay::Corner corner : {overlay::Corner::TopLeft, overlay::Corner::BottomRight}) {
            const overlay::Layer card = overlay::todoList("To do", rows, corner, frame, Qt::red, false, 3.0, 100);
            QVERIFY(!card.empty());
            QVERIFY(card.at.x >= 0 && card.at.y >= 0);
            QVERIFY(card.at.x + card.bgra.cols <= frame.width && card.at.y + card.bgra.rows <= frame.height);
        }
    }

    // --- watch --------------------------------------------------------

    void barSummaryForTheBar() {
        QCOMPARE(cli::barSummary({}, 0), (QJsonObject{{"running", false}}));
        const qint64 now = 1'000'000;
        QJsonObject settings{{"effect", "blur"}, {"status", "deepwork"}, {"focusEndsAt", double(now + 60'000)},
                             {"layout", "bubble"}};
        QJsonObject state{{"level", "effect"}, {"camera", "ok"}, {"readers", QJsonArray{"Discord"}}, {"screen", "ok"}};
        QJsonObject bar = cli::barSummary({{"ok", true}, {"settings", settings}, {"state", state}}, now);
        QCOMPARE(bar.value("running").toBool(), true);
        QCOMPARE(bar.value("live").toBool(), true);
        QCOMPARE(bar.value("effect").toString(), QStringLiteral("blur"));
        QCOMPARE(bar.value("screen").toString(), QStringLiteral("bubble"));
        QCOMPARE(qint64(bar.value("focusEndsAt").toDouble()), now + 60'000);
        // The bar counts down by itself: no clock in the title, so it
        // doesn't change every second.
        QVERIFY(bar.value("statusTitle").toString().contains("Deep work"));
        QVERIFY(!bar.value("statusTitle").toString().contains(":"));
        // A finished countdown and a stopped screen are left out.
        settings["focusEndsAt"] = double(now - 1);
        state["screen"] = "off";
        state["readers"] = QJsonArray{};
        bar = cli::barSummary({{"ok", true}, {"settings", settings}, {"state", state}}, now);
        QCOMPARE(bar.value("focusEndsAt").toDouble(), 0.0);
        QCOMPARE(bar.value("screen").toString(), QString());
        QCOMPARE(bar.value("live").toBool(), false);
        // An away status, shown as the card, still names itself.
        settings["status"] = "brb";
        bar = cli::barSummary({{"ok", true}, {"settings", settings}, {"state", state}}, now);
        QVERIFY(!bar.value("statusTitle").toString().isEmpty());
    }

    // --- setup --------------------------------------------------------

    void setupWritesOneDriverConfig() {
        const QString conf = cli::modprobeConf("Halo \"x\"");
        QCOMPARE(conf.count("options v4l2loopback"), 1);
        QVERIFY(conf.contains("video_nr=40"));
        QVERIFY(conf.contains("card_label=\"Halo x\""));  // no quote can end the label early
        QVERIFY(conf.contains("exclusive_caps=1"));
        Settings s;
        QVERIFY(s.set("output", "/dev/video40").isEmpty());
        QCOMPARE(s.output, QStringLiteral("/dev/video40"));
        QVERIFY(!s.set("output", "/etc/passwd").isEmpty());
        QVERIFY(!s.set("output", "/dev/video40; rm").isEmpty());
        QCOMPARE(s.output, QStringLiteral("/dev/video40"));
        QVERIFY(s.set("output", "off").isEmpty());
        QVERIFY(s.output.isEmpty());
    }

    // --- doctor -------------------------------------------------------

    void doctorFlagsTwoModuleConfigs() {
        cli::DoctorInput in;
        in.moduleLoaded = true;
        in.label = "Halo Camera";
        in.loopbackCards = {"Halo Camera"};
        in.camera = "/dev/video0";
        in.modprobeFiles = {"/etc/modprobe.d/a.conf", "/etc/modprobe.d/b.conf"};
        bool sawConflict = false, sawEngine = false;
        for (const cli::Check &c : cli::doctor(in)) {
            if (c.name == "driver settings") { sawConflict = true; QVERIFY(c.warning); }
            if (c.name == "engine") { sawEngine = true; QVERIFY(!c.ok); QVERIFY(c.fix.contains("systemctl")); }
        }
        QVERIFY(sawConflict);
        QVERIFY(sawEngine);
    }

    void doctorNeedsNoDeviceWithPipeWire() {
        cli::DoctorInput in;
        in.label = "Halo Camera";
        in.camera = "/dev/video0";
        in.serviceEnabled = "enabled";
        in.engine = QJsonObject{{"ok", true}, {"state", QJsonObject{{"output", "ok"}, {"pipewire", "ok"}}}};
        // No v4l2loopback at all: a warning, and everything still works.
        bool allWork = true, sawPipeWire = false;
        for (const cli::Check &c : cli::doctor(in)) {
            allWork = allWork && (c.ok || c.warning);
            if (c.name == "PipeWire camera") { sawPipeWire = true; QVERIFY(c.ok); }
        }
        QVERIFY(allWork);
        QVERIFY(sawPipeWire);
        // The first builds' device, named after the real camera, is flagged
        // with the command that removes it.
        in.moduleLoaded = true;
        in.loopbackCards = {"FaceTime HD Camera"};
        in.loopbackDevices = {"/dev/video1"};
        bool sawOld = false;
        for (const cli::Check &c : cli::doctor(in))
            if (c.name == "old camera") { sawOld = true; QVERIFY(c.warning); QCOMPARE(c.fix, QStringLiteral("sudo v4l2loopback-ctl delete /dev/video1")); }
        QVERIFY(sawOld);
    }

    // --- the engine ---------------------------------------------------

    void standsByWithNobodyWatching() {
        Rig rig = makeRig();
        rig.engine->start();
        QTest::qWait(400);
        QCOMPARE(rig.camera->opens.load(), 0);  // the camera light stays off
        QVERIFY(rig.sink->total() > 0);         // but apps can still list the device
        QCOMPARE(rig.engine->state().level, QStringLiteral("standby"));
        QCOMPARE(rig.engine->state().output, QStringLiteral("ok"));
    }

    void wakesForAReaderAndSleepsAfter() {
        Settings s;
        s.effect = Settings::Off;
        Rig rig = makeRig(s);
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("passthrough"), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(rig.engine->state().fps >= 20, 3000);
        QCOMPARE(rig.engine->state().readers, QStringList{"Discord"});
        rig.sink->setReaders({});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().camera, QStringLiteral("standby"), 2000);
        QVERIFY(!rig.camera->isOpen());
    }

    void holdKeepsTheCameraOnForAPreview() {
        Rig rig = makeRig();
        rig.engine->start();
        rig.engine->setHold(true);
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().camera, QStringLiteral("live"), 2000);
        rig.engine->setHold(false);
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().camera, QStringLiteral("standby"), 2000);
    }

    void blursWithAWorkingModel() {
        Rig rig = makeRig();
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("effects"), 2000);
        // The striped background is smoothed away at the edge of the frame.
        const cv::Mat out = rig.sink->lastFrame();
        const cv::Mat stripe = out(cv::Rect(0, 0, 40, 16));
        double lo, hi;
        cv::minMaxLoc(stripe.reshape(1), &lo, &hi);
        QVERIFY2(lo > 20, "the background is still sharp");
    }

    void keepsWritingWhenTheCameraStalls() {
        Rig rig = makeRig();
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().camera, QStringLiteral("live"), 2000);
        rig.camera->mode = FakeCamera::Stall;
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("card"), 2500);
        // Apps freeze or drop a camera that stops sending: the clock goes on.
        QVERIFY(writesOver(rig.sink, 1000) >= 25);
        // The silent camera is reopened, and the picture comes back alone.
        QTRY_VERIFY_WITH_TIMEOUT(rig.camera->opens >= 2, 3000);
        rig.camera->mode = FakeCamera::Deliver;
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("effects"), 3000);
    }

    void saysWhenAnotherAppHasTheCamera() {
        Rig rig = makeRig();
        rig.camera->mode = FakeCamera::Busy;
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().camera, QStringLiteral("busy"), 2000);
        QCOMPARE(rig.engine->state().level, QStringLiteral("card"));
        QVERIFY(writesOver(rig.sink, 500) >= 10);
        rig.camera->mode = FakeCamera::Deliver;  // the other app let go
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().camera, QStringLiteral("live"), 2000);
    }

    void aSlowModelNeverSlowsTheCall() {
        Settings s;
        Rig rig = makeRig(s);
        rig.masker->delayMs = 250;
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().camera, QStringLiteral("live"), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(rig.engine->state().fps >= 20, 3000);
    }

    void aBrokenModelSoftensInsteadOfShowingTheRoom() {
        Rig rig = makeRig();
        rig.masker->throws = true;
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_VERIFY_WITH_TIMEOUT(rig.engine->state().safeMode, 3000);
        QCOMPARE(rig.engine->state().level, QStringLiteral("softened"));
        QVERIFY(rig.engine->state().modelError.contains("fake model failure"));
        // Softened, not raw: the stripes are gone everywhere.
        double lo, hi;
        cv::minMaxLoc(rig.sink->lastFrame().reshape(1), &lo, &hi);
        QVERIFY(lo > 20);
        // Turning effects off is the user's choice, and shows the camera.
        Settings s = rig.engine->settings();
        s.effect = Settings::Off;
        rig.engine->setSettings(s);
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("passthrough"), 1000);
    }

    void safeModeRunsWithNoModel() {
        Rig rig = makeRig({}, true);
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("softened"), 2000);
        QCOMPARE(rig.masker->runs.load(), 0);
        QVERIFY(rig.engine->state().safeMode);
    }

    void findsTheVirtualCameraOnceItIsSetUp() {
        Rig rig = makeRig();
        rig.sink->available = false;
        rig.engine->start();
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().output, QStringLiteral("missing"), 1000);
        rig.sink->available = true;
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().output, QStringLiteral("ok"), 2000);
    }

    void repeatsInsteadOfReconvertingWhenNothingChanged() {
        Settings s;
        s.fps = 60;  // a clock faster than the 30 fps camera
        Rig rig = makeRig(s);
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().camera, QStringLiteral("live"), 2000);
        QTest::qWait(1000);
        QVERIFY(rig.sink->repeats > 10);
    }

    // --- status ---------------------------------------------------------

    void statusLineJoinsTheStatusAndTheCountdown() {
        const qint64 now = 1'000'000;
        Settings s;
        QCOMPARE(status::line(s, now), QString());
        QVERIFY(s.set("status", "deepwork").isEmpty());
        QCOMPARE(status::line(s, now), QStringLiteral("🎧 Deep work"));
        QVERIFY(s.set("focus", "25", now).isEmpty());
        QCOMPARE(status::line(s, now), QStringLiteral("🎧 Deep work · 25:00"));
        QCOMPARE(status::line(s, now + 25 * 60'000), QStringLiteral("🎧 Deep work"));  // it ended
        QVERIFY(s.set("status", "Shipping Halo").isEmpty());
        QCOMPARE(s.status, QStringLiteral("custom"));
        QCOMPARE(status::line(s, now), QStringLiteral("Shipping Halo · 25:00"));
        QVERIFY(s.set("status", "off").isEmpty());
        QCOMPARE(status::line(s, now), QStringLiteral("⏳ Focus · 25:00"));
        QVERIFY(s.set("status", "brb").isEmpty());
        QVERIFY(status::isAway(s));
        QVERIFY(!s.set("focus", "soon").isEmpty());
        QVERIFY(!s.set("statusStyle", "comic-sans").isEmpty());
        QVERIFY(s.set("statusCorner", "top_right").isEmpty());
        QCOMPARE(s.statusCorner, QStringLiteral("top-right"));
    }

    void statusSizeStepsAndStaysInRange() {
        Settings s;
        QVERIFY(s.set("statusSize", "bigger").isEmpty());
        QCOMPARE(s.statusSize, 125);
        QVERIFY(s.set("statusSize", "300").isEmpty());
        QVERIFY(s.set("statusSize", "bigger").isEmpty());
        QCOMPARE(s.statusSize, 300);
        QVERIFY(s.set("statusSize", "reset").isEmpty());
        QCOMPARE(s.statusSize, 100);
        QVERIFY(!s.set("statusSize", "9000").isEmpty());
        QVERIFY(!s.set("statusSize", "huge").isEmpty());
        const auto normal = overlay::tag("Deep work", overlay::Style::Pill, overlay::Corner::BottomLeft, cv::Size(640, 360), Qt::yellow, false);
        const auto big = overlay::tag("Deep work", overlay::Style::Pill, overlay::Corner::BottomLeft, cv::Size(640, 360), Qt::yellow, false, 2.0);
        QVERIFY(big.bgra.rows > normal.bgra.rows * 3 / 2);
    }

    void countdownReadsLikeAClock() {
        QCOMPARE(status::countdown(59'001), QStringLiteral("1:00"));
        QCOMPARE(status::countdown(61'000), QStringLiteral("1:01"));
        QCOMPARE(status::countdown(3'725'000), QStringLiteral("1:02:05"));
        QCOMPARE(status::countdown(-5), QStringLiteral("0:00"));
    }

    void flippedTextIsTheMirrorImage() {
        const auto plain = overlay::tag("Deep work", overlay::Style::Pill, overlay::Corner::BottomLeft, cv::Size(640, 360), Qt::yellow, false);
        const auto flipped = overlay::tag("Deep work", overlay::Style::Pill, overlay::Corner::BottomLeft, cv::Size(640, 360), Qt::yellow, true);
        QVERIFY(!plain.empty());
        QCOMPARE(plain.at, flipped.at);  // same place, only the letters turn
        cv::Mat mirrored;
        cv::flip(plain.bgra, mirrored, 1);
        QCOMPARE(cv::norm(mirrored, flipped.bgra, cv::NORM_INF), 0.0);
        QVERIFY(cv::norm(plain.bgra, flipped.bgra, cv::NORM_INF) > 0);
    }

    void tagsStayInsideTheFrame() {
        const cv::Size frame(320, 180);
        for (auto style : {overlay::Style::Pill, overlay::Style::Band, overlay::Style::Neon})
            for (auto corner : {overlay::Corner::TopLeft, overlay::Corner::TopRight, overlay::Corner::BottomLeft, overlay::Corner::BottomRight}) {
                const auto layer = overlay::tag(QString(200, 'W'), style, corner, frame, Qt::yellow, false);
                QVERIFY(cv::Rect(0, 0, frame.width, frame.height).contains(layer.at));
                QVERIFY(layer.at.x + layer.bgra.cols <= frame.width);
                QVERIFY(layer.at.y + layer.bgra.rows <= frame.height);
            }
    }

    void blendDrawsOnlyWhereTheLayerIs() {
        cv::Mat frame(100, 100, CV_8UC3, cv::Scalar(0, 0, 0));
        overlay::Layer layer{cv::Mat(10, 10, CV_8UC4, cv::Scalar(255, 255, 255, 255)), cv::Point(95, 95)};
        overlay::blend(frame, layer);  // hangs off the corner: clipped
        QCOMPARE(frame.at<cv::Vec3b>(99, 99), cv::Vec3b(255, 255, 255));
        QCOMPARE(frame.at<cv::Vec3b>(94, 94), cv::Vec3b(0, 0, 0));
    }

    void showsTheStatusOnTheFeed() {
        Settings s;
        s.effect = Settings::Off;
        s.autoAway = false;
        Rig rig = makeRig(s);
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("passthrough"), 2000);
        const cv::Rect corner(0, kSize.height - 40, 120, 40);
        const cv::Mat before = rig.sink->lastFrame()(corner).clone();
        s.set("status", "shipping");
        rig.engine->setSettings(s);
        QTRY_VERIFY_WITH_TIMEOUT(cv::norm(rig.sink->lastFrame()(corner), before, cv::NORM_INF) > 50, 2000);
    }

    void showsTheAwayCardWhenYouLeaveAndComeBack() {
        Rig rig = makeRig();
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("effects"), 2000);
        rig.masker->nobody = true;
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("away"), 3000);
        QVERIFY(writesOver(rig.sink, 500) >= 10);  // still a live picture
        rig.masker->nobody = false;
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("effects"), 2000);
    }

    void watchesForYouEvenWithTheEffectOff() {
        Settings s;
        s.effect = Settings::Off;
        Rig rig = makeRig(s);
        rig.masker->nobody = true;
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("away"), 3000);
        s.autoAway = false;
        rig.engine->setSettings(s);
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("passthrough"), 2000);
    }

    void beRightBackShowsAtOnce() {
        Settings s;
        s.set("status", "brb");
        Rig rig = makeRig(s);
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("away"), 2000);
    }

    // --- a shared screen -------------------------------------------------

    void layoutsPutTheScreenAndYouWhereTheySay() {
        const cv::Size size(320, 180);
        const cv::Mat screen(180, 320, CV_8UC3, cv::Scalar(255, 0, 0));  // blue
        const cv::Mat camera(180, 320, CV_8UC3, cv::Scalar(0, 0, 255));  // red
        cv::Mat out;

        layout::compose(layout::Kind::Camera, screen, camera, overlay::Corner::BottomRight, 30, size, out);
        QCOMPARE(out.at<cv::Vec3b>(90, 160), cv::Vec3b(0, 0, 255));

        layout::compose(layout::Kind::Screen, screen, camera, overlay::Corner::BottomRight, 30, size, out);
        QCOMPARE(out.at<cv::Vec3b>(90, 160), cv::Vec3b(255, 0, 0));
        QCOMPARE(out.at<cv::Vec3b>(170, 310), cv::Vec3b(255, 0, 0));

        // The bubble: 54 px across, 8 px from the bottom-right corner.
        layout::compose(layout::Kind::Bubble, screen, camera, overlay::Corner::BottomRight, 30, size, out);
        QCOMPARE(out.at<cv::Vec3b>(90, 160), cv::Vec3b(255, 0, 0));
        QCOMPARE(out.at<cv::Vec3b>(180 - 8 - 27, 320 - 8 - 27), cv::Vec3b(0, 0, 255));
        QCOMPARE(out.at<cv::Vec3b>(10, 10), cv::Vec3b(255, 0, 0));  // round: the box's corner is screen
        layout::compose(layout::Kind::Bubble, screen, camera, overlay::Corner::TopLeft, 40, size, out);
        QCOMPARE(out.at<cv::Vec3b>(8 + 36, 8 + 36), cv::Vec3b(0, 0, 255));

        // Side by side: you on the right, the screen letterboxed on the left.
        layout::compose(layout::Kind::Side, screen, camera, overlay::Corner::BottomRight, 30, size, out);
        QCOMPARE(out.at<cv::Vec3b>(90, 300), cv::Vec3b(0, 0, 255));
        QCOMPARE(out.at<cv::Vec3b>(90, 100), cv::Vec3b(255, 0, 0));

        // No camera frame yet: the screen takes its space. No screen: the camera.
        layout::compose(layout::Kind::Side, screen, cv::Mat(), overlay::Corner::BottomRight, 30, size, out);
        QCOMPARE(out.at<cv::Vec3b>(90, 300), cv::Vec3b(255, 0, 0));
        layout::compose(layout::Kind::Bubble, cv::Mat(), camera, overlay::Corner::BottomRight, 30, size, out);
        QCOMPARE(out.at<cv::Vec3b>(90, 160), cv::Vec3b(0, 0, 255));
    }

    void layoutsGlideBetweenEachOther() {
        QCOMPARE(layout::ease(0), 0.0f);
        QCOMPARE(layout::ease(1), 1.0f);
        QCOMPARE(layout::ease(0.5f), 0.5f);
        QVERIFY(layout::ease(0.1f) < 0.1f);  // slow to start
        const cv::Size size(320, 180);
        const layout::Geometry a = layout::geometry(layout::Kind::Camera, overlay::Corner::BottomRight, 30, size);
        const layout::Geometry b = layout::geometry(layout::Kind::Bubble, overlay::Corner::BottomRight, 30, size);
        QCOMPARE(layout::mix(a, b, 0), a);
        QCOMPARE(layout::mix(a, b, 1), b);
        const layout::Geometry half = layout::mix(a, b, 0.5f);
        QVERIFY(half.camera.width < a.camera.width && half.camera.width > b.camera.width);
        QCOMPARE(half.round, 0.5f);

        // Half way, the camera is a rounded box over a half-faded screen.
        const cv::Mat screen(180, 320, CV_8UC3, cv::Scalar(255, 0, 0));
        const cv::Mat camera(180, 320, CV_8UC3, cv::Scalar(0, 0, 255));
        cv::Mat out;
        layout::draw(half, screen, camera, size, out);
        const cv::Point inside(int(half.camera.x + half.camera.width / 2), int(half.camera.y + half.camera.height / 2));
        QCOMPARE(out.at<cv::Vec3b>(inside), cv::Vec3b(0, 0, 255));
        const cv::Vec3b behind = out.at<cv::Vec3b>(5, 5);
        QVERIFY(behind[0] > 100 && behind[0] < 200);
    }

    void screenSettingsAreCheckedOnTheWayIn() {
        Settings s;
        QCOMPARE(s.layout, QStringLiteral("camera"));
        QVERIFY(s.set("layout", "side-by-side").isEmpty());
        QCOMPARE(s.layout, QStringLiteral("side"));
        QVERIFY(!s.set("layout", "fullscreen").isEmpty());
        QVERIFY(s.set("bubbleSize", "large").isEmpty());
        QCOMPARE(s.bubbleSize, 40);
        QVERIFY(!s.set("bubbleSize", "99").isEmpty());
        QVERIFY(s.set("bubbleCorner", "top-left").isEmpty());
        QVERIFY(s.set("pointer", "off").isEmpty());
        QVERIFY(!s.pointer);
        s.screenToken = "abc";
        QCOMPARE(Settings::fromJson(s.toJson()), s);

        QJsonObject bad = s.toJson();
        bad["layout"] = "everything";
        bad["bubbleSize"] = 500;
        bad["bubbleCorner"] = "middle";
        const Settings loaded = Settings::fromJson(bad);
        QCOMPARE(loaded.layout, QStringLiteral("camera"));
        QCOMPARE(loaded.bubbleSize, 40);
        QCOMPARE(loaded.bubbleCorner, QStringLiteral("bottom-right"));  // the default
    }

    void showsTheSharedScreenWithYouInABubble() {
        Settings s;
        s.effect = Settings::Off;
        s.autoAway = false;
        s.layout = "bubble";
        Rig rig = makeRig(s);
        ScreenFrames screen;
        rig.engine->setScreen(&screen);
        screen.setLive(true);
        screen.put(cv::Mat(240, 320, CV_8UC3, cv::Scalar(255, 0, 0)));
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("passthrough"), 2000);
        QVERIFY(screen.wanted);
        // The screen in the middle, the grey camera in the bubble.
        QTRY_COMPARE_WITH_TIMEOUT(rig.sink->lastFrame().at<cv::Vec3b>(120, 160), cv::Vec3b(255, 0, 0), 2000);
        // The camera glides down into its bubble, then stays there.
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            const cv::Vec3b you = rig.sink->lastFrame().at<cv::Vec3b>(240 - 8 - 36, 320 - 8 - 36);
            return std::abs(int(you[0]) - int(you[2])) < 30;
        }(), 2000);

        // A status in the bubble's corner pushes the bubble to the other side.
        s.statusCorner = "bottom-right";
        s.set("status", "shipping");
        rig.engine->setSettings(s);
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            const cv::Vec3b left = rig.sink->lastFrame().at<cv::Vec3b>(240 - 8 - 36, 8 + 36);
            return std::abs(int(left[0]) - int(left[2])) < 30;
        }(), 2000);

        // The share drops: the camera fills the picture again, never black.
        screen.setLive(false);
        QTRY_VERIFY_WITH_TIMEOUT(rig.sink->lastFrame().at<cv::Vec3b>(121, 160)[2] > 150, 2000);
    }

    void stagePutsTheScreenBetweenYouAndTheBackground() {
        // No effect chosen: the room stays, softened, behind the panel.
        Settings s;
        s.effect = Settings::Off;
        s.autoAway = false;
        s.layout = "stage";
        Rig rig = makeRig(s);
        ScreenFrames screen;
        rig.engine->setScreen(&screen);
        screen.setLive(true);
        screen.put(cv::Mat(240, 320, CV_8UC3, cv::Scalar(255, 0, 0)));
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        // The model runs for it, effect or not.
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("effects"), 2000);
        auto blue = [](const cv::Vec3b &c) { return c[0] > 200 && c[1] < 60 && c[2] < 60; };
        // The panel, high on the right: blue beside you, you in front of
        // it where you stand (the fake model's person is x 105..215).
        QTRY_VERIFY_WITH_TIMEOUT(blue(rig.sink->lastFrame().at<cv::Vec3b>(60, 250)), 2000);
        QTest::qWait(600);  // settled
        const cv::Mat f = rig.sink->lastFrame();
        QVERIFY2(!blue(f.at<cv::Vec3b>(60, 160)), "the screen is drawn over you");
        QVERIFY(!blue(f.at<cv::Vec3b>(200, 40)));  // the background, outside the panel
        QVERIFY(!blue(f.at<cv::Vec3b>(60, 40)));

        // Left, by choice: the panel moves across, and a status in its
        // corner doesn't move it back.
        s.stageSide = "left";
        s.statusCorner = "top-left";
        s.set("status", "shipping");
        rig.engine->setSettings(s);
        QTRY_VERIFY_WITH_TIMEOUT(blue(rig.sink->lastFrame().at<cv::Vec3b>(60, 70)), 2000);
        QTest::qWait(600);
        QVERIFY(!blue(rig.sink->lastFrame().at<cv::Vec3b>(60, 250)));
        QVERIFY(s.set("stageSide", "toggle").isEmpty());
        QCOMPARE(s.stageSide, QStringLiteral("right"));
        QVERIFY(!s.set("stageSide", "up").isEmpty());

        QVERIFY(layout::fromName("behind") == layout::Kind::Stage);
        QCOMPARE(layout::name(layout::Kind::Stage), QStringLiteral("stage"));
    }

    void switchingLayoutsGlidesInsteadOfJumping() {
        Settings s;
        s.effect = Settings::Off;
        s.autoAway = false;
        Rig rig = makeRig(s);
        ScreenFrames screen;
        rig.engine->setScreen(&screen);
        screen.setLive(true);
        screen.put(cv::Mat(240, 320, CV_8UC3, cv::Scalar(255, 0, 0)));
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("passthrough"), 2000);
        QTest::qWait(200);
        auto blueShare = [&] {
            const cv::Mat f = rig.sink->lastFrame();
            // Bluish: the screen, faded in part way or all the way.
            std::vector<cv::Mat> c;
            cv::split(f, c);
            const cv::Mat blue = c[0] > c[2] + 40;
            return double(cv::countNonZero(blue)) / double(f.total());
        };
        QVERIFY(blueShare() < 0.01);  // the camera alone
        s.layout = "bubble";
        rig.engine->setSettings(s);
        // On its way, the picture is part screen, part camera, for a while.
        int between = 0;
        for (int i = 0; i < 40; ++i) {
            const double share = blueShare();
            if (share > 0.05 && share < 0.7)
                ++between;
            QTest::qWait(20);
        }
        QVERIFY2(between >= 3, qPrintable(QStringLiteral("only %1 frames on the way").arg(between)));
        QTRY_VERIFY_WITH_TIMEOUT(blueShare() > 0.8, 2000);
    }

    void theScreenAloneLetsTheCameraGo() {
        Settings s;
        s.effect = Settings::Off;
        s.layout = "screen";
        Rig rig = makeRig(s);
        ScreenFrames screen;
        rig.engine->setScreen(&screen);
        screen.setLive(true);
        screen.put(cv::Mat(240, 320, CV_8UC3, cv::Scalar(255, 0, 0)));
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("screen"), 2000);
        QTRY_COMPARE_WITH_TIMEOUT(rig.sink->lastFrame().at<cv::Vec3b>(120, 160), cv::Vec3b(255, 0, 0), 2000);
        QVERIFY(writesOver(rig.sink, 500) >= 10);
        QCOMPARE(rig.camera->opens.load(), 0);  // the camera light stays off

        // When the screen goes, the camera comes back on.
        screen.setLive(false);
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("passthrough"), 2000);
        QVERIFY(rig.camera->isOpen());
    }

    void beRightBackCoversASharedScreen() {
        Settings s;
        s.layout = "bubble";
        Rig rig = makeRig(s);
        ScreenFrames screen;
        rig.engine->setScreen(&screen);
        screen.setLive(true);
        screen.put(cv::Mat(240, 320, CV_8UC3, cv::Scalar(255, 0, 0)));
        rig.masker->nobody = true;  // out of the bubble: not away while sharing
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("effects"), 2000);
        QTest::qWait(800);
        QCOMPARE(rig.engine->state().level, QStringLiteral("effects"));
        s.set("status", "brb");
        rig.engine->setSettings(s);
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("away"), 2000);
    }

    void hostStartsOnTheCameraAndKeepsThePickToItself() {
        QTemporaryDir dir;
        EngineHost::Options options;
        options.settingsPath = dir.filePath("settings.json");
        options.socketPath = dir.filePath("control.sock");
        options.crashFile = dir.filePath("starts");
        Settings saved;
        saved.layout = "side";
        Rig rig = makeRig(saved);
        Engine *engine = rig.engine.get();
        EngineHost host(options, std::move(rig.engine));
        QCOMPARE(engine->settings().layout, QStringLiteral("camera"));
        QString error;
        QVERIFY(host.start(&error));
        QVERIFY(!host.handle({{"cmd", "set"}, {"key", "screenToken"}, {"value", "x"}}, 0).value("ok").toBool());
        QVERIFY(!host.handle({{"cmd", "screen"}, {"action", "dance"}}, 0).value("ok").toBool());
        QCOMPARE(host.handle({{"cmd", "screen"}, {"action", "stop"}}, 0).value("state").toObject().value("screen").toString(),
                 QStringLiteral("off"));
    }

    // --- music --------------------------------------------------------------

    void musicShowsAPlayingMusicAppSpotifyFirst() {
        using music::Player;
        const Player browser = makePlayer("org.mpris.MediaPlayer2.firefox.instance_1_42", "Playing", "A video", {"Someone"});
        const Player mpv = makePlayer("org.mpris.MediaPlayer2.mpv", "Playing", "Local song", {});
        const Player spotify = makePlayer("org.mpris.MediaPlayer2.spotify", "Playing", "Teardrop", {"Massive Attack"});
        const Player paused = makePlayer("org.mpris.MediaPlayer2.spotify", "Paused", "Teardrop", {"Massive Attack"});
        QVERIFY(!music::isMusicApp(browser.service));
        QVERIFY(!music::isMusicApp("org.mpris.MediaPlayer2.vesktop"));
        QVERIFY(music::isMusicApp(spotify.service));
        QCOMPARE(music::pick({browser}), nullptr);
        QCOMPARE(music::pick({paused}), nullptr);
        QCOMPARE(music::pick({browser, mpv, spotify})->service, spotify.service);
        QCOMPARE(music::pick({mpv, paused})->service, mpv.service);

        // The Spotify web app plays in a browser: shown, and first.
        QVERIFY(music::isSpotifyWindow("chrome-open.spotify.com__-Default", "AFRIKA • Shaw", "AFRIKA"));
        QVERIFY(!music::isSpotifyWindow("chrome-open.spotify.com__-Default", "Spotify – Web Player", "AFRIKA"));
        QVERIFY(!music::isSpotifyWindow("chromium", "AFRIKA • Shaw", "AFRIKA"));
        Player web = browser;
        web.spotifyWeb = true;
        QCOMPARE(music::pick({mpv, web})->service, web.service);

        QCOMPARE(music::line(&spotify, "track"), QStringLiteral("🎵 Teardrop · Massive Attack"));
        QCOMPARE(music::line(&mpv, "track"), QStringLiteral("🎵 Local song"));
        QCOMPARE(music::line(&spotify, "generic"), QStringLiteral("🎵 Listening to music"));
        QCOMPARE(music::line(&spotify, "off"), QString());
        QCOMPARE(music::line(nullptr, "track"), QString());
        const Player longOne = makePlayer("org.mpris.MediaPlayer2.spotify", "Playing", QString(80, 'x'), {"Band"});
        QCOMPARE(music::track(longOne).size(), 48);

        Settings settings;
        QCOMPARE(settings.music, QStringLiteral("off"));
        QVERIFY(settings.set("music", "on").isEmpty());
        QCOMPARE(settings.music, QStringLiteral("card"));
        QCOMPARE(settings.musicCorner, QStringLiteral("top-left"));
        QVERIFY(settings.set("musicCorner", "bottom_right").isEmpty());
        QVERIFY(!settings.set("musicCorner", "middle").isEmpty());
        QVERIFY(settings.set("music", "generic").isEmpty());
        QVERIFY(!settings.set("music", "loud").isEmpty());
        QVERIFY(settings.set("musicPause", "on").isEmpty());
        const Settings back = Settings::fromJson(settings.toJson());
        QCOMPARE(back.music, QStringLiteral("generic"));
        QCOMPARE(back.musicCorner, QStringLiteral("bottom-right"));
        QCOMPARE(back.musicCard, QStringLiteral("row"));
        QVERIFY(settings.set("musicCard", "column").isEmpty());
        QVERIFY(!settings.set("musicCard", "grid").isEmpty());
        QVERIFY(settings.set("musicSize", "large").isEmpty());
        QCOMPARE(settings.musicSize, 130);
        QVERIFY(!settings.set("musicSize", "300").isEmpty());
        const Settings again = Settings::fromJson(settings.toJson());
        QCOMPARE(again.musicCard, QStringLiteral("column"));
        QCOMPARE(again.musicSize, 130);
        // Both layouts fit any frame, even at the largest size.
        for (bool column : {false, true}) {
            const overlay::Layer card = overlay::nowPlaying("Teardrop", "Massive Attack", QImage(), true, 0.5, overlay::Corner::TopLeft,
                                                            cv::Size(640, 360), false, 2.0, 0, column);
            QVERIFY(!card.empty());
            QVERIFY(card.at.y + card.bgra.rows <= 360 && card.at.x + card.bgra.cols <= 640);
            QVERIFY(column ? card.bgra.rows > card.bgra.cols : card.bgra.cols > card.bgra.rows);
        }
        QVERIFY(back.musicPause);
    }

    void theSongIsDrawnOnlyWithoutAStatus() {
        Settings s;
        s.effect = Settings::Off;
        s.autoAway = false;
        Rig rig = makeRig(s);
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().camera, QStringLiteral("live"), 2000);
        QTest::qWait(300);
        auto corner = [&] {
            const cv::Mat f = rig.sink->lastFrame();
            return cv::Mat(f(cv::Rect(0, f.rows * 3 / 4, f.cols / 2, f.rows / 4))).clone();
        };
        const cv::Mat bare = corner();
        rig.engine->setMusic(QStringLiteral("🎵 Teardrop · Massive Attack"));
        QTest::qWait(600);  // the tag's fade
        const cv::Mat withSong = corner();
        QVERIFY(cv::norm(bare, withSong, cv::NORM_L1) / bare.total() > 2);
        // A chosen status takes the place: a different tag.
        Settings next = rig.engine->settings();
        next.status = "deepwork";
        rig.engine->setSettings(next);
        QTest::qWait(600);
        QVERIFY(cv::norm(withSong, corner(), cv::NORM_L1) / bare.total() > 1);
    }

    void theCardShowsBesideTheStatus() {
        Settings s;
        s.effect = Settings::Off;
        s.autoAway = false;
        s.music = "card";
        s.statusCorner = "top-left";
        Rig rig = makeRig(s);
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().camera, QStringLiteral("live"), 2000);
        QTest::qWait(300);
        // The top-left quarter, cut in an upper and a lower half.
        auto region = [&](bool lower) {
            const cv::Mat f = rig.sink->lastFrame();
            return cv::Mat(f(cv::Rect(0, lower ? f.rows / 8 : 0, f.cols / 3, f.rows / 8))).clone();
        };
        auto differs = [](const cv::Mat &a, const cv::Mat &b) { return cv::norm(a, b, cv::NORM_L1) / a.total() > 2; };
        const cv::Mat upper = region(false), lower = region(true);

        music::NowPlaying card;
        card.title = "Teardrop";
        card.artist = "Massive Attack";
        card.spotify = true;
        card.lengthMs = 300000;
        card.positionMs = 60000;
        card.readAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        rig.engine->setMusic({}, card);
        QCOMPARE(rig.engine->state().music, QStringLiteral("🎵 Teardrop · Massive Attack"));
        QTest::qWait(700);  // slid in
        QVERIFY(differs(upper, region(false)));

        // A status in the same corner: the card moves down under it, and
        // stays on.
        Settings next = rig.engine->settings();
        next.status = "deepwork";
        rig.engine->setSettings(next);
        QTest::qWait(800);
        QVERIFY(differs(lower, region(true)));

        // The music stops: the card goes.
        rig.engine->setMusic({}, {});
        QTest::qWait(700);
        QVERIFY(!differs(lower, region(true)));
    }

    void aCoverNotWrittenYetIsReadOnTheNextLook() {
        QTemporaryDir dir;
        const QString file = dir.filePath("cover");
        const QString url = QUrl::fromLocalFile(file).toString();
        MusicWatcher watcher;
        music::Player p = makePlayer("org.mpris.MediaPlayer2.spotify", "Playing", "Teardrop", {"Massive Attack"});
        p.artUrl = url;
        // Announced before the browser wrote it.
        QVERIFY(QFile(file).open(QIODevice::WriteOnly));
        watcher.loadCover(p);
        QVERIFY(watcher.art(url).isNull());
        QVERIFY(cv::imwrite((file + ".png").toStdString(), cv::Mat(20, 20, CV_8UC3, cv::Scalar(0, 200, 0))));
        QVERIFY(QFile::remove(file) && QFile::rename(file + ".png", file));
        watcher.loadCover(p);
        QCOMPARE(watcher.art(url).size(), QSize(20, 20));
    }

    void hostShowsTheSongAndPausesItForACall() {
        QTemporaryDir dir;
        EngineHost::Options options;
        options.settingsPath = dir.filePath("settings.json");
        options.socketPath = dir.filePath("control.sock");
        options.crashFile = dir.filePath("starts");
        Settings settings;
        settings.autoAway = false;
        Rig rig = makeRig(settings);
        Engine *engine = rig.engine.get();
        FakeSink *sink = rig.sink;
        EngineHost host(options, std::move(rig.engine));
        QString error;
        QVERIFY2(host.start(&error), qPrintable(error));
        QList<QPair<QString, QString>> sent;
        connect(host.music(), &MusicWatcher::commanded, this, [&](const QString &a, const QString &s) { sent << qMakePair(a, s); });

        const music::Player playing = makePlayer("org.mpris.MediaPlayer2.spotify", "Playing", "Teardrop", {"Massive Attack"});
        music::Player paused = playing;
        paused.status = "Paused";
        host.music()->setPlayers({playing});
        // Off by default: nothing shown, nothing paused.
        QCOMPARE(engine->state().music, QString());
        QVERIFY(host.handle({{"cmd", "set"}, {"key", "music"}, {"value", "track"}}, 0).value("ok").toBool());
        QCOMPARE(engine->state().music, QStringLiteral("🎵 Teardrop · Massive Attack"));

        // Halo's own window watching is no call.
        QVERIFY(host.handle({{"cmd", "set"}, {"key", "musicPause"}, {"value", "on"}}, 0).value("ok").toBool());
        sink->setReaders({"Halo"});
        QTest::qWait(400);
        QVERIFY(sent.isEmpty());

        // A call: paused, and the tag goes with the music.
        sink->setReaders({"Halo", "Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(sent.size(), 1, 3000);
        QCOMPARE(sent.last(), qMakePair(QStringLiteral("pause"), playing.service));
        host.music()->setPlayers({paused});
        QCOMPARE(engine->state().music, QString());

        // The call ends: played again.
        sink->setReaders({});
        QTRY_COMPARE_WITH_TIMEOUT(sent.size(), 2, 8000);
        QCOMPARE(sent.last(), qMakePair(QStringLiteral("play"), playing.service));

        // Paused by hand, not by Halo: a call leaves it alone.
        host.music()->setPlayers({paused});
        sink->setReaders({"Discord"});
        QTest::qWait(400);
        sink->setReaders({});
        QTest::qWait(400);
        QCOMPARE(sent.size(), 2);
    }

    // --- backgrounds ------------------------------------------------------

    void startersAreDrawnAndTheLoopRunsRound() {
        const cv::Size size(160, 90);
        QVector<cv::Mat> stills;
        for (int i = 0; i < 5; ++i) {
            stills << backdrop::starter(i, size);
            QCOMPARE(stills.last().size(), size);
            QCOMPARE(stills.last().type(), CV_8UC3);
            for (int j = 0; j < i; ++j)
                QVERIFY2(cv::norm(stills[i], stills[j], cv::NORM_L1) / stills[i].total() > 10, "two starters look the same");
        }
        // The loop's last frame runs into its first; mid-loop it has moved.
        const int count = 48;
        const cv::Mat first = backdrop::drift(0, count, size), again = backdrop::drift(count, count, size);
        QVERIFY(cv::norm(first, again, cv::NORM_L1) / first.total() < 2);
        QVERIFY(cv::norm(first, backdrop::drift(count / 2, count, size), cv::NORM_L1) / first.total() > 5);
        QVERIFY(backdrop::isVideo("/a/b.MP4") && backdrop::isVideo("x.gif") && !backdrop::isVideo("x.png"));
    }

    void aVideoLoopPlaysOnlyWhileShown() {
        QTemporaryDir dir;
        const QStringList made = backdrop::makeStarters(dir.path(), {160, 90});
        QCOMPARE(made.size(), 6);
        for (const QString &path : made) {
            QVERIFY2(QFileInfo::exists(path), qPrintable(path));
            QVERIFY(QFileInfo::exists(backdrop::thumbPath(path)));
        }
        Backdrop loop({320, 240});
        QVERIFY(loop.open(made.last()));
        QVERIFY(loop.isVideo());
        cv::Mat frame;
        long seq = -1;
        QVERIFY(loop.latest(frame, &seq));  // the first frame, at once
        QCOMPARE(frame.size(), cv::Size(320, 240));
        const long paused = seq;
        QTest::qWait(300);
        loop.latest(frame, &seq);
        QCOMPARE(seq, paused);  // not shown: not decoding
        loop.setActive(true);
        // 8 s at 24 fps: more than a loop's worth, so it has come round.
        QTRY_VERIFY_WITH_TIMEOUT((loop.latest(frame, &seq), seq > paused + 10), 3000);
        Backdrop broken({320, 240});
        QVERIFY(!broken.open(dir.filePath("nothing.mp4")));
    }

    void backgroundSlotsStepAndRefuseEmptyOnes() {
        Settings s;
        QVERIFY(!s.set("background", "next").isEmpty());  // none yet
        s.backgrounds = {"/a.jpg", "", "/c.mp4", "", "", ""};
        QVERIFY(!s.set("background", "2").isEmpty());
        QVERIFY(!s.set("background", "7").isEmpty());
        QVERIFY(s.set("background", "3").isEmpty());
        QCOMPARE(s.picture, QStringLiteral("/c.mp4"));
        QCOMPARE(s.effect, int(Settings::Picture));
        QVERIFY(s.set("background", "next").isEmpty());
        QCOMPARE(s.background, 0);
        QVERIFY(s.set("background", "previous").isEmpty());
        QCOMPARE(s.background, 2);
        QCOMPARE(Settings::fromJson(s.toJson()), s);
    }

    void hostCopiesAddedBackgroundsAndRemovesOnlyItsOwn() {
        QTemporaryDir dir;
        EngineHost::Options options;
        options.settingsPath = dir.filePath("settings.json");
        options.socketPath = dir.filePath("control.sock");
        options.crashFile = dir.filePath("starts");
        options.backgroundsDir = dir.filePath("backgrounds");
        Settings first;
        first.backgrounds = {"", "", "", "", "", ""};  // no starter set
        Rig rig = makeRig(first);
        Engine *engine = rig.engine.get();
        EngineHost host(options, std::move(rig.engine));
        const QString original = dir.filePath("mine.png");
        QVERIFY(cv::imwrite(original.toStdString(), backdrop::starter(2, {160, 90})));

        QJsonObject reply = host.handle({{"cmd", "background"}, {"action", "add"}, {"slot", 2}, {"path", original}}, 0);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(reply.value("error").toString()));
        const QString copy = engine->settings().backgrounds[1];
        QVERIFY(copy.startsWith(options.backgroundsDir));
        QVERIFY(QFileInfo::exists(copy) && QFileInfo::exists(backdrop::thumbPath(copy)));
        QCOMPARE(engine->settings().picture, copy);
        QCOMPARE(engine->settings().background, 1);

        host.handle({{"cmd", "background"}, {"action", "clear"}, {"slot", 2}}, 0);
        QVERIFY(!QFileInfo::exists(copy));
        QVERIFY(QFileInfo::exists(original));  // never the user's own file
        QVERIFY(engine->settings().picture.isEmpty());
        QCOMPARE(engine->settings().effect, int(Settings::Blur));

        const QString text = dir.filePath("notes.txt");
        QFile f(text);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("not a picture");
        f.close();
        QVERIFY(!host.handle({{"cmd", "background"}, {"action", "add"}, {"slot", 1}, {"path", text}}, 0).value("ok").toBool());
        QVERIFY(!host.handle({{"cmd", "background"}, {"action", "add"}, {"slot", 9}, {"path", original}}, 0).value("ok").toBool());
    }

    // --- the cutout and the picture ---------------------------------------

    void theCutoutSnapsToTheFramesOwnEdge() {
        // The frame: dark on the left, bright from x = 170. The model's guess
        // is blocky and 10 px off, at x = 160.
        const cv::Size size(320, 240);
        cv::Mat frame(size, CV_8UC3, cv::Scalar(30, 30, 30));
        frame(cv::Rect(170, 0, 150, 240)).setTo(cv::Scalar(220, 220, 220));
        cv::Mat probability(24, 32, CV_32F, cv::Scalar(0.0f));
        probability(cv::Rect(16, 0, 16, 24)).setTo(1.0f);
        const cv::Mat plain = effects::shapeMask(probability, size, false);
        const cv::Mat snapped = effects::shapeMask(probability, size, false, 0.5f, frame);
        // Half way between the guess and the edge: the plain mask is already
        // over half there, the snapped one holds back to the real edge.
        QVERIFY(plain.at<float>(120, 165) > 0.4f);
        QVERIFY2(snapped.at<float>(120, 165) < plain.at<float>(120, 165) - 0.1f, "the edge didn't move towards the frame's");
        QVERIFY(snapped.at<float>(120, 200) > 0.95f);
        QVERIFY(snapped.at<float>(120, 100) < 0.05f);
    }

    void theRealModelFindsAPerson() {
        QFile file(QFINDTESTDATA("../models/selfie_segmentation_landscape.tflite"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        Segmenter segmenter;
        std::string error;
        QVERIFY2(segmenter.load(std::vector<uchar>(bytes.begin(), bytes.end()), &error), error.c_str());
        // Not a photo, so only the shape of the answer is checked.
        cv::Mat frame(720, 1280, CV_8UC3, cv::Scalar(200, 190, 180));
        const cv::Mat p = segmenter.run(frame);
        QCOMPARE(p.size(), cv::Size(256, 144));
        QCOMPARE(p.type(), CV_32F);
        double lo, hi;
        cv::minMaxLoc(p, &lo, &hi);
        QVERIFY(lo >= 0 && hi <= 1);
    }

    void theEdgeIsDrawnOnTheFrameItWasFoundIn() {
        // Bright frames are you, dark ones are the room. Shown on a grey
        // picture: a bright frame shows itself (220), a dark one the
        // picture (128). A dark frame with a bright frame's mask (40)
        // would be the edge trailing a frame behind.
        QTemporaryDir dir;
        const QString grey = dir.filePath("grey.png");
        QVERIFY(cv::imwrite(grey.toStdString(), cv::Mat(240, 320, CV_8UC3, cv::Scalar::all(128))));
        Settings s;
        s.effect = Settings::Picture;
        s.picture = grey;
        s.autoAway = false;
        Rig rig = makeRig(s);
        rig.camera->mode = FakeCamera::Blink;
        rig.masker->brightIsPerson = true;
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("effects"), 2000);
        int trailing = 0, shown = 0;
        for (int i = 0; i < 60; ++i) {
            const int v = rig.sink->lastFrame().at<cv::Vec3b>(120, 160)[0];
            ++shown;
            if (v < 80)
                ++trailing;
            QTest::qWait(15);
        }
        QVERIFY2(trailing == 0, qPrintable(QStringLiteral("%1 of %2 frames had the edge a frame behind").arg(trailing).arg(shown)));
    }

    void aFlickeringModelGivesASteadyEdge() {
        // The camera sees nothing move, but the model's edge jumps 3 of its
        // columns (15 px here) every frame. You (60) against a picture
        // (128): unsteadied, a pixel in that band swings by about 68.
        QTemporaryDir dir;
        const QString grey = dir.filePath("grey.png");
        QVERIFY(cv::imwrite(grey.toStdString(), cv::Mat(240, 320, CV_8UC3, cv::Scalar::all(128))));
        Settings s;
        s.effect = Settings::Picture;
        s.picture = grey;
        s.autoAway = false;
        Rig rig = makeRig(s);
        rig.camera->mode = FakeCamera::Flat;
        rig.masker->jitter = true;
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("effects"), 2000);
        QTest::qWait(2000);  // settled: the steadying takes about a second
        int lo = 255, hi = 0;
        for (int i = 0; i < 30; ++i) {
            const int v = rig.sink->lastFrame().at<cv::Vec3b>(120, 97)[0];
            lo = std::min(lo, v);
            hi = std::max(hi, v);
            QTest::qWait(20);
        }
        QVERIFY2(hi - lo < 25, qPrintable(QStringLiteral("the edge swings %1..%2").arg(lo).arg(hi)));
    }

    void tuningDoesWhatItSays() {
        const cv::Mat grey(60, 80, CV_8UC3, cv::Scalar(100, 100, 100));
        cv::Mat a = grey.clone();
        effects::tune(a, {});
        QCOMPARE(cv::norm(a, grey, cv::NORM_INF), 0.0);  // neutral: untouched
        effects::Tuning t;
        t.brightness = 50;
        a = grey.clone();
        effects::tune(a, t);
        QVERIFY(cv::mean(a)[0] > 120);
        t = {};
        t.warmth = 80;
        a = grey.clone();
        effects::tune(a, t);
        QVERIFY(a.at<cv::Vec3b>(0, 0)[2] > a.at<cv::Vec3b>(0, 0)[0] + 15);  // redder than blue
        t = {};
        t.shadows = 100;
        a = cv::Mat(60, 80, CV_8UC3, cv::Scalar(30, 30, 30));
        effects::tune(a, t);
        QVERIFY(a.at<cv::Vec3b>(0, 0)[1] > 45);
        t = {};
        t.saturation = -100;
        a = cv::Mat(60, 80, CV_8UC3, cv::Scalar(200, 50, 50));
        effects::tune(a, t);
        const cv::Vec3b px = a.at<cv::Vec3b>(0, 0);
        QVERIFY(std::abs(px[0] - px[2]) <= 2);  // grey
        // The anti-flicker's gain alone.
        a = grey.clone();
        effects::tune(a, {}, 1.05f);
        QCOMPARE(int(a.at<cv::Vec3b>(0, 0)[0]), 105);
    }

    void tuningSettingsAreChecked() {
        Settings s;
        QVERIFY(s.set("brightness", "40").isEmpty());
        QVERIFY(!s.set("sharpness", "-5").isEmpty());
        QVERIFY(!s.set("warmth", "101").isEmpty());
        QVERIFY(s.set("flicker", "50Hz").isEmpty());
        QCOMPARE(s.flicker, QStringLiteral("50"));
        QVERIFY(!s.set("flicker", "55").isEmpty());
        QCOMPARE(Settings::fromJson(s.toJson()), s);
        QVERIFY(s.set("tuning", "reset").isEmpty());
        QCOMPARE(s.brightness, 0);
        QJsonObject bad = s.toJson();
        bad["contrast"] = 900;
        bad["flicker"] = "always";
        QCOMPARE(Settings::fromJson(bad).contrast, 100);
        QCOMPARE(Settings::fromJson(bad).flicker, QStringLiteral("off"));
    }

    void presetsSetTheLookAndAreRecognised() {
        Settings s;
        QCOMPARE(s.preset(), QStringLiteral("natural"));
        QVERIFY(s.set("preset", "lowlight").isEmpty());
        QCOMPARE(s.preset(), QStringLiteral("lowlight"));
        QVERIFY(s.autoLight && s.denoise > 0 && s.shadows > 0);
        QCOMPARE(s.toJson().value("preset").toString(), QStringLiteral("lowlight"));
        QVERIFY(s.set("warmth", "3").isEmpty());
        QVERIFY(s.preset().isEmpty());  // a custom mix now
        QVERIFY(!s.set("preset", "sepia").isEmpty());
        QVERIFY(s.set("tuning", "reset").isEmpty());
        QCOMPARE(s.preset(), QStringLiteral("natural"));
        QVERIFY(s.set("steadiness", "reset").isEmpty());
        QCOMPARE(s.steadiness, 50);
        QVERIFY(!s.set("edgeTightness", "80").isEmpty());
        QCOMPARE(Settings::fromJson(s.toJson()), s);
    }

    void noiseReductionCalmsStillAreasAndKeepsMotion() {
        const cv::Mat clean(120, 160, CV_8UC3, cv::Scalar(100, 100, 100));
        effects::Denoiser denoiser;
        cv::Mat out;
        double rawNoise = 0, smoothed = 0;
        for (int i = 0; i < 20; ++i) {
            cv::Mat noise(clean.size(), CV_16SC3), noisy;
            cv::randn(noise, cv::Scalar::all(0), cv::Scalar::all(6));
            clean.convertTo(noisy, CV_16SC3);
            noisy += noise;
            noisy.convertTo(noisy, CV_8UC3);
            rawNoise = cv::norm(noisy, clean, cv::NORM_L2) / std::sqrt(double(clean.total()));
            out = noisy.clone();
            denoiser.apply(out, 80);
            smoothed = cv::norm(out, clean, cv::NORM_L2) / std::sqrt(double(clean.total()));
        }
        QVERIFY2(smoothed < rawNoise * 0.7, qPrintable(QStringLiteral("%1 vs %2").arg(smoothed).arg(rawNoise)));
        // Something moves in: it shows at once, with no ghost of before.
        cv::Mat moved = clean.clone();
        moved(cv::Rect(40, 30, 60, 60)).setTo(cv::Scalar(250, 250, 250));
        cv::Mat shown = moved.clone();
        denoiser.apply(shown, 80);
        QVERIFY(shown.at<cv::Vec3b>(60, 70)[0] > 240);
    }

    void tighterEdgesAndADimmerBackground() {
        cv::Mat probability(24, 32, CV_32F, cv::Scalar(0.0f));
        cv::circle(probability, {16, 12}, 8, cv::Scalar(1.0f), cv::FILLED);
        cv::GaussianBlur(probability, probability, {0, 0}, 2);
        const cv::Size size(320, 240);
        const cv::Mat guide(size, CV_8UC3, cv::Scalar(120, 120, 120));
        const double loose = cv::sum(effects::shapeMask(probability, size, false, 0.5f, guide, -0.4f))[0];
        const double normal = cv::sum(effects::shapeMask(probability, size, false, 0.5f, guide, 0))[0];
        const double tight = cv::sum(effects::shapeMask(probability, size, false, 0.5f, guide, 0.4f))[0];
        QVERIFY(loose > normal * 1.05 && tight < normal * 0.95);

        Settings s;
        s.dimBackground = 80;
        Rig rig = makeRig(s);
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().level, QStringLiteral("effects"), 2000);
        // The fake room is light grey (200); dimmed, its edge is far darker.
        QTRY_VERIFY_WITH_TIMEOUT(rig.sink->lastFrame().at<cv::Vec3b>(120, 10)[0] < 120, 2000);
    }

    void antiFlickerOpensTheCameraAtAMainsFriendlyRate() {
        Settings s;
        s.effect = Settings::Off;
        Rig rig = makeRig(s);
        rig.engine->start();
        rig.sink->setReaders({"Discord"});
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().camera, QStringLiteral("live"), 2000);
        QCOMPARE(rig.camera->fps.load(), 30);
        s.flicker = "50";
        rig.engine->setSettings(s);
        QTRY_COMPARE_WITH_TIMEOUT(rig.camera->fps.load(), 25, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(rig.engine->state().camera, QStringLiteral("live"), 2000);
        s.flicker = "60";
        rig.engine->setSettings(s);
        QTRY_COMPARE_WITH_TIMEOUT(rig.camera->fps.load(), 30, 2000);
    }

    // --- the host and its socket ----------------------------------------

    void hostSavesSettingsAndReleasesAHoldWhenTheWindowGoes() {
        QTemporaryDir dir;
        EngineHost::Options options;
        options.settingsPath = dir.filePath("settings.json");
        options.socketPath = dir.filePath("run/control.sock");
        options.crashFile = dir.filePath("starts");
        Rig rig = makeRig();
        Engine *engine = rig.engine.get();
        EngineHost host(options, std::move(rig.engine));
        QString error;
        QVERIFY2(host.start(&error), qPrintable(error));

        // A second engine refuses to start on the same socket.
        EngineHost second(options, makeRig().engine);
        QVERIFY(!second.start(&error));

        ControlClient client(options.socketPath);
        QTRY_VERIFY_WITH_TIMEOUT(client.connected(), 2000);
        QList<QJsonObject> replies;
        connect(&client, &ControlClient::message, this, [&](const QJsonObject &m) { replies << m; });
        client.send({{"cmd", "set"}, {"key", "blur"}, {"value", 70}});
        QTRY_VERIFY_WITH_TIMEOUT(!replies.isEmpty(), 2000);
        QCOMPARE(replies.last().value("settings").toObject().value("blur").toInt(), 70);
        QCOMPARE(Settings::load(options.settingsPath).blur, 70);

        client.send({{"cmd", "set"}, {"key", "blur"}, {"value", "lots"}});
        QTRY_VERIFY_WITH_TIMEOUT(replies.size() >= 2 && !replies.last().value("ok").toBool(), 2000);

        client.send({{"cmd", "hold"}, {"on", true}});
        QTRY_COMPARE_WITH_TIMEOUT(engine->state().camera, QStringLiteral("live"), 2000);
    }

    void hostReleasesTheHoldWhenItsClientDisconnects() {
        QTemporaryDir dir;
        EngineHost::Options options;
        options.settingsPath = dir.filePath("settings.json");
        options.socketPath = dir.filePath("control.sock");
        options.crashFile = dir.filePath("starts");
        Rig rig = makeRig();
        Engine *engine = rig.engine.get();
        EngineHost host(options, std::move(rig.engine));
        QString error;
        QVERIFY(host.start(&error));
        {
            ControlClient client(options.socketPath);
            QTRY_VERIFY_WITH_TIMEOUT(client.connected(), 2000);
            client.send({{"cmd", "hold"}, {"on", true}});
            QTRY_COMPARE_WITH_TIMEOUT(engine->state().camera, QStringLiteral("live"), 2000);
        }  // the window closes, or crashes
        QTRY_COMPARE_WITH_TIMEOUT(engine->state().camera, QStringLiteral("standby"), 3000);
    }
};

QTEST_MAIN(EngineTests)
#include "engine_tests.moc"

// The engine on fakes: a camera that can stall or be busy, a virtual camera
// that counts what it is sent, and a model that can be slow or throw. These
// are the promises Halo makes during a call, tested without any hardware.

#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include "cli.h"
#include "control.h"
#include "crashguard.h"
#include "devices.h"
#include "engine.h"
#include "enginehost.h"
#include "ladder.h"
#include "overlay.h"
#include "status.h"
#include "settings.h"
#include "fakes.h"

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

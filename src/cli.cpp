#include "cli.h"

#include "control.h"
#include "devices.h"
#include "enginehost.h"
#include "settings.h"
#include "theme.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QRegularExpression>
#include <QSocketNotifier>
#include <QThread>

#include <csignal>
#include <chrono>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <sys/socket.h>
#include <unistd.h>

namespace cli {

namespace {

const char *usage =
    "Halo: effects, status and screen for your camera, in any app.\n"
    "\n"
    "Usage: halo [command]\n"
    "\n"
    "  open                 open the window (the default)\n"
    "  status [--json]      what the camera is doing\n"
    "  set KEY VALUE        change a setting:\n"
    "                         effect off|blur|picture|toggle\n"
    "                         blur 1-100\n"
    "                         picture PATH\n"
    "                         background 1-6|next|previous\n"
    "                         mirror on|off|toggle\n"
    "                         status PRESET|TEXT|off\n"
    "                         statusStyle pill|band|neon\n"
    "                         statusCorner top-left|top-right|bottom-left|bottom-right\n"
    "                         flipText on|off|toggle\n"
    "                         statusSize 50-300|bigger|smaller|reset\n"
    "                         autoAway on|off\n"
    "                         music off|card|track|generic\n"
    "                         musicCorner top-left|top-right|bottom-left|bottom-right\n"
    "                         musicCard row|column\n"
    "                         musicSize small|medium|large|50-200\n"
    "                         musicPause on|off\n"
    "                         layout camera|screen|bubble|side|stage\n"
    "                         bubbleSize small|medium|large|22-40\n"
    "                         bubbleCorner top-left|top-right|bottom-left|bottom-right\n"
    "                         pointer on|off\n"
    "                         stageSide left|right|toggle\n"
    "                         preset natural|warm|cool|studio|lowlight|vivid\n"
    "                         brightness|contrast|saturation|warmth -100-100\n"
    "                         sharpness|shadows|denoise 0-100\n"
    "                         flicker off|50|60\n"
    "                         autoLight on|off\n"
    "                         edgeTightness -50-50\n"
    "                         steadiness|dimBackground 0-100\n"
    "                         tuning reset\n"
    "  toggle               turn the effect off or back on\n"
    "  say PRESET|TEXT|off  put a status on the camera: brb, working, deepwork,\n"
    "                       creative, debugging, shipping, thinking, meeting,\n"
    "                       eating, listening, dnd, lunch, or your own words\n"
    "  focus MINUTES|stop   show a focus countdown on the camera\n"
    "  flip                 mirror the status text, for an app that mirrors you\n"
    "  size bigger|smaller|reset|PERCENT\n"
    "                       the status text's size (50 to 300%)\n"
    "  background [SLOT|next|add SLOT FILE|clear SLOT]\n"
    "                       six backgrounds, pictures or video loops (mp4,\n"
    "                       webm, mov, mkv, gif): use one, or fill a slot.\n"
    "                       With no argument, lists them\n"
    "  screen [LAYOUT|pick|off]\n"
    "                       share your screen in the camera: bubble (you in a\n"
    "                       corner, the default), side, stage (the screen\n"
    "                       behind you, in front of the background), or\n"
    "                       screen (no camera);\n"
    "                       pick asks which monitor or window again\n"
    "  snapshot FILE        save what the call sees now, as an image\n"
    "  doctor [--json]      check everything Halo needs, and say how to fix it\n"
    "  engine [--safe]      run the engine (what halo.service runs)\n"
    "  --help, --version\n";

void out(const QString &text) {
    std::fputs(qPrintable(text + '\n'), stdout);
}

void err(const QString &text) {
    std::fputs(qPrintable("halo: " + text + '\n'), stderr);
}

// systemd stops the engine with SIGTERM: quit the event loop so the camera
// and the virtual camera are closed properly, not left mid-frame.
int signalPipe[2] = {-1, -1};
void onSignal(int) {
    const char c = 1;
    (void)!::write(signalPipe[1], &c, 1);
}

int runEngine(const QStringList &args) {
    EngineHost::Options options = EngineHost::defaultOptions();
    options.forceSafeMode = args.contains(QStringLiteral("--safe"));
    EngineHost host(options);
    // The status tag's band and glow take the theme's accent, live.
    Theme theme;
    host.engine()->setAccent(theme.accent());
    QObject::connect(&theme, &Theme::changed, &host, [&] { host.engine()->setAccent(theme.accent()); });
    QString error;
    if (!host.start(&error)) {
        err(error);
        return 1;
    }
    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, signalPipe) == 0) {
        std::signal(SIGTERM, onSignal);
        std::signal(SIGINT, onSignal);
        auto *notifier = new QSocketNotifier(signalPipe[0], QSocketNotifier::Read, &host);
        QObject::connect(notifier, &QSocketNotifier::activated, qApp, [] {
            qInfo().noquote() << "stopping";
            // systemd kills an engine that takes over 2 s to stop, and marks
            // it failed. Should closing ever hang (a camera driver, a stuck
            // reader), leave by ourselves first: the kernel closes the
            // camera and PipeWire drops the virtual one either way.
            std::thread([] {
                std::this_thread::sleep_for(std::chrono::milliseconds(1500));
                std::fputs("halo: still stopping after 1.5 s, leaving now\n", stderr);
                std::_Exit(0);
            }).detach();
            QCoreApplication::quit();
        });
    }
    qInfo().noquote() << "Halo engine" << HALO_VERSION << "running";
    return QCoreApplication::exec();
}

QString describe(const QJsonObject &reply) {
    const QJsonObject s = reply.value("settings").toObject();
    const QJsonObject st = reply.value("state").toObject();
    QStringList readers;
    for (const QJsonValue &v : st.value("readers").toArray())
        readers << v.toString();
    QStringList lines;
    lines << QStringLiteral("camera   %1 %2").arg(st.value("camera").toString(), st.value("cameraDevice").toString()).trimmed();
    QStringList doors;
    if (!st.value("outputDevice").toString().isEmpty())
        doors << st.value("outputDevice").toString();
    if (st.value("pipewire").toString() == QLatin1String("ok"))
        doors << QStringLiteral("PipeWire");
    lines << QStringLiteral("output   %1 %2").arg(st.value("output").toString(), doors.join(QStringLiteral(" + "))).trimmed();
    lines << QStringLiteral("showing  %1").arg(st.value("level").toString());
    lines << QStringLiteral("effect   %1 (blur %2%3)")
                 .arg(s.value("effect").toString())
                 .arg(s.value("blur").toInt())
                 .arg(s.value("mirror").toBool() ? QStringLiteral(", mirrored") : QString());
    const QString status = s.value("status").toString();
    if (!status.isEmpty())
        lines << QStringLiteral("status   %1%2")
                     .arg(status == QLatin1String("custom") ? s.value("statusText").toString() : status,
                          s.value("flipText").toBool() ? QStringLiteral(" (text flipped)") : QString())
                 + QStringLiteral(", size %1%").arg(s.value("statusSize").toInt(100));
    const QString screen = st.value("screen").toString();
    if (s.value("layout").toString() != QLatin1String("camera") || (screen != QLatin1String("off") && !screen.isEmpty()))
        lines << QStringLiteral("screen   %1, %2%3")
                     .arg(screen, s.value("layout").toString(),
                          st.value("screenDetail").toString().isEmpty() ? QString() : ": " + st.value("screenDetail").toString());
    lines << QStringLiteral("watching %1").arg(readers.isEmpty() ? QStringLiteral("nobody") : readers.join(", "));
    if (st.value("fps").toInt() > 0)
        lines << QStringLiteral("speed    %1 fps, model %2 ms").arg(st.value("fps").toInt()).arg(st.value("maskMs").toInt());
    if (st.value("safeMode").toBool())
        lines << QStringLiteral("SAFE MODE: effects are off. %1").arg(st.value("modelError").toString());
    return lines.join('\n');
}

int runStatus(const QStringList &args) {
    const QJsonObject reply = ControlClient::request({{"cmd", "get"}});
    if (args.contains(QStringLiteral("--json"))) {
        out(QString::fromUtf8(QJsonDocument(reply).toJson(QJsonDocument::Compact)));
        return reply.value("ok").toBool() ? 0 : 1;
    }
    if (!reply.value("ok").toBool()) {
        err(reply.value("error").toString() + ". Start it with: systemctl --user start halo");
        return 1;
    }
    out(describe(reply));
    return 0;
}

int runSet(const QString &key, const QString &value);

int runBackground(const QStringList &args) {
    const QString what = args.value(0).toLower();
    QJsonObject request;
    if (what.isEmpty()) {
        const QJsonObject reply = ControlClient::request({{"cmd", "get"}});
        if (!reply.value("ok").toBool()) {
            err(reply.value("error").toString());
            return 1;
        }
        const QJsonObject s = reply.value("settings").toObject();
        const QJsonArray filled = s.value("backgrounds").toArray();
        const int inUse = s.value("effect").toString() == QLatin1String("picture") ? s.value("background").toInt(-1) : -1;
        for (int i = 0; i < 6; ++i) {
            const QString path = filled.at(i).toString();
            out(QStringLiteral("%1 %2  %3").arg(i == inUse ? "▶" : " ").arg(i + 1)
                    .arg(path.isEmpty() ? QStringLiteral("(empty)") : QFileInfo(path).fileName()));
        }
        return 0;
    }
    if (what == QLatin1String("add")) {
        if (args.size() != 3) {
            err(QStringLiteral("usage: halo background add SLOT FILE"));
            return 2;
        }
        request = {{"cmd", "background"}, {"action", "add"}, {"slot", args[1].toInt()}, {"path", QFileInfo(args[2]).absoluteFilePath()}};
    } else if (what == QLatin1String("clear")) {
        if (args.size() != 2) {
            err(QStringLiteral("usage: halo background clear SLOT"));
            return 2;
        }
        request = {{"cmd", "background"}, {"action", "clear"}, {"slot", args[1].toInt()}};
    } else {
        return runSet(QStringLiteral("background"), what);
    }
    const QJsonObject reply = ControlClient::request(request, 30000);
    if (!reply.value("ok").toBool()) {
        err(reply.value("error").toString());
        return 1;
    }
    return 0;
}

int runScreen(const QStringList &args) {
    const QString what = args.value(0, QStringLiteral("bubble")).toLower();
    QJsonObject request;
    if (what == QLatin1String("pick"))
        request = {{"cmd", "screen"}, {"action", "pick"}};
    else if (what == QLatin1String("off") || what == QLatin1String("stop"))
        request = {{"cmd", "screen"}, {"action", "stop"}};
    else
        request = {{"cmd", "set"}, {"key", "layout"}, {"value", what}};
    const QJsonObject reply = ControlClient::request(request);
    if (!reply.value("ok").toBool()) {
        err(reply.value("error").toString());
        return 1;
    }
    if (request.value("cmd") == QLatin1String("screen") ? what == QLatin1String("pick") : what != QLatin1String("camera"))
        out(QStringLiteral("Pick a monitor or window in the desktop's picker, if it asks."));
    return 0;
}

int runSet(const QString &key, const QString &value) {
    const QJsonObject reply = ControlClient::request({{"cmd", "set"}, {"key", key}, {"value", value}});
    if (!reply.value("ok").toBool()) {
        err(reply.value("error").toString());
        return 1;
    }
    return 0;
}

// Wakes the camera (as the window's preview does), waits for the picture
// to settle, and saves one frame. The hold ends when this command's
// connection closes.
int runSnapshot(const QString &file) {
    QLocalSocket socket;
    socket.connectToServer(control::socketPath());
    if (!socket.waitForConnected(1000)) {
        err(QStringLiteral("the Halo engine isn't running. Start it with: systemctl --user start halo"));
        return 1;
    }
    auto ask = [&](const QJsonObject &request, int timeoutMs) -> QJsonObject {
        socket.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
        socket.flush();
        QByteArray buffer;
        while (!buffer.contains('\n') && socket.waitForReadyRead(timeoutMs))
            buffer += socket.readAll();
        return QJsonDocument::fromJson(buffer.left(buffer.indexOf('\n'))).object();
    };
    ask({{"cmd", "hold"}, {"on", true}}, 1000);
    // Give the camera time to open and the mask to form; stop early once the
    // effect is on screen.
    QElapsedTimer waited;
    waited.start();
    while (waited.elapsed() < 4000) {
        const QJsonObject st = ask({{"cmd", "get"}}, 1000).value("state").toObject();
        const QString level = st.value("level").toString();
        if (waited.elapsed() > 1500 && (level == QLatin1String("effects") || level == QLatin1String("passthrough")))
            break;
        QThread::msleep(200);
    }
    const QJsonObject reply = ask({{"cmd", "snapshot"}, {"path", QFileInfo(file).absoluteFilePath()}}, 3000);
    if (!reply.value("ok").toBool()) {
        err(reply.value("error").toString());
        return 1;
    }
    out(reply.value("path").toString());
    return 0;
}

QStringList modprobeFiles() {
    QStringList found;
    for (const QString &dir : {QStringLiteral("/etc/modprobe.d"), QStringLiteral("/usr/lib/modprobe.d")}) {
        for (const QFileInfo &file : QDir(dir).entryInfoList({QStringLiteral("*.conf")}, QDir::Files)) {
            QFile f(file.absoluteFilePath());
            if (!f.open(QIODevice::ReadOnly))
                continue;
            for (const QByteArray &line : f.readAll().split('\n'))
                if (line.trimmed().startsWith("options v4l2loopback")) {
                    found << file.absoluteFilePath();
                    break;
                }
        }
    }
    return found;
}

int runDoctor(const QStringList &args) {
    DoctorInput in;
    in.moduleLoaded = QFileInfo::exists(QStringLiteral("/sys/module/v4l2loopback"));
    const QList<devices::Node> nodes = devices::scan();
    for (const devices::Node &n : nodes)
        if (devices::isLoopback(n))
        {
            in.loopbackCards << n.card;
            in.loopbackDevices << n.path;
        }
    const Settings settings = Settings::load(Settings::defaultPath());
    in.label = settings.label;
    in.camera = devices::pickCamera(nodes, settings.camera);
    in.modprobeFiles = modprobeFiles();
    const QJsonObject reply = ControlClient::request({{"cmd", "get"}}, 1000);
    if (reply.value("ok").toBool())
        in.engine = reply;
    QProcess systemctl;
    systemctl.start(QStringLiteral("systemctl"), {"--user", "is-enabled", "halo"});
    if (systemctl.waitForFinished(3000))
        in.serviceEnabled = QString::fromUtf8(systemctl.readAllStandardOutput()).trimmed();

    const QList<Check> checks = doctor(in);
    bool allOk = true;
    QJsonArray json;
    for (const Check &c : checks) {
        allOk = allOk && (c.ok || c.warning);
        json.append(QJsonObject{{"name", c.name}, {"ok", c.ok}, {"warning", c.warning}, {"detail", c.detail}, {"fix", c.fix}});
    }
    if (args.contains(QStringLiteral("--json"))) {
        out(QString::fromUtf8(QJsonDocument(QJsonObject{{"ok", allOk}, {"checks", json}}).toJson(QJsonDocument::Compact)));
    } else {
        for (const Check &c : checks) {
            out(QStringLiteral("%1 %2: %3").arg(c.ok ? "✓" : c.warning ? "!" : "✗", c.name, c.detail));
            if (!c.ok && !c.fix.isEmpty())
                out(QStringLiteral("    fix: %1").arg(c.fix));
        }
    }
    return allOk ? 0 : 1;
}

}  // namespace

bool isHeadless(const QStringList &args) {
    return !args.isEmpty() && args.first() != QLatin1String("open");
}

int run(const QStringList &args) {
    const QString cmd = args.value(0);
    if (cmd == QLatin1String("--help") || cmd == QLatin1String("-h") || cmd == QLatin1String("help")) {
        std::fputs(usage, stdout);
        return 0;
    }
    if (cmd == QLatin1String("--version")) {
        out(QStringLiteral("halo " HALO_VERSION));
        return 0;
    }
    if (cmd == QLatin1String("engine"))
        return runEngine(args.mid(1));
    if (cmd == QLatin1String("status"))
        return runStatus(args.mid(1));
    if (cmd == QLatin1String("set")) {
        if (args.size() != 3) {
            err(QStringLiteral("usage: halo set KEY VALUE"));
            return 2;
        }
        return runSet(args[1], args[2]);
    }
    if (cmd == QLatin1String("toggle"))
        return runSet(QStringLiteral("effect"), QStringLiteral("toggle"));
    if (cmd == QLatin1String("say")) {
        if (args.size() < 2) {
            err(QStringLiteral("usage: halo say PRESET|TEXT|off"));
            return 2;
        }
        return runSet(QStringLiteral("status"), args.mid(1).join(' '));
    }
    if (cmd == QLatin1String("focus")) {
        if (args.size() != 2) {
            err(QStringLiteral("usage: halo focus MINUTES|stop"));
            return 2;
        }
        return runSet(QStringLiteral("focus"), args[1]);
    }
    if (cmd == QLatin1String("size")) {
        if (args.size() != 2) {
            err(QStringLiteral("usage: halo size bigger|smaller|reset|PERCENT"));
            return 2;
        }
        return runSet(QStringLiteral("statusSize"), args[1]);
    }
    if (cmd == QLatin1String("flip"))
        return runSet(QStringLiteral("flipText"), QStringLiteral("toggle"));
    if (cmd == QLatin1String("background") || cmd == QLatin1String("bg"))
        return runBackground(args.mid(1));
    if (cmd == QLatin1String("screen")) {
        if (args.size() > 2) {
            err(QStringLiteral("usage: halo screen [bubble|side|stage|screen|pick|off]"));
            return 2;
        }
        return runScreen(args.mid(1));
    }
    if (cmd == QLatin1String("snapshot")) {
        if (args.size() != 2) {
            err(QStringLiteral("usage: halo snapshot FILE"));
            return 2;
        }
        return runSnapshot(args[1]);
    }
    if (cmd == QLatin1String("doctor"))
        return runDoctor(args.mid(1));
    err(QStringLiteral("unknown command %1; see halo --help").arg(cmd));
    return 2;
}

QList<Check> doctor(const DoctorInput &in) {
    QList<Check> checks;

    // The /dev/video device is the second door, for apps that open devices
    // themselves (OBS, older browsers). Discord and today's browsers use the
    // PipeWire camera, so a missing device is only a warning.
    if (in.loopbackCards.contains(in.label)) {
    Check device;
    device.name = QStringLiteral("device camera");
    device.ok = in.moduleLoaded && in.loopbackCards.contains(in.label);
    device.warning = !device.ok;
    device.detail = device.ok ? QStringLiteral("\"%1\" exists, for apps that open /dev/video themselves").arg(in.label)
                  : !in.moduleLoaded ? QStringLiteral("v4l2loopback isn't loaded; only apps that open /dev/video themselves need it")
                                     : QStringLiteral("no device named \"%1\"; only apps that open /dev/video themselves need it").arg(in.label);
    device.fix = !in.moduleLoaded ? QStringLiteral("sudo pacman -S v4l2loopback-dkms v4l2loopback-utils")
                                  : QStringLiteral("sudo v4l2loopback-ctl add -n \"%1\" -x 1").arg(in.label);
    checks << device;
    }

    // Halo's first builds named their device after the Mac's own camera,
    // so call apps listed a second, black "FaceTime HD Camera".
    for (int i = 0; i < in.loopbackCards.size(); ++i) {
        if (in.loopbackCards[i] != QLatin1String("FaceTime HD Camera"))
            continue;
        Check old;
        old.name = QStringLiteral("old camera");
        old.warning = true;
        old.detail = QStringLiteral("%1 is still named \"FaceTime HD Camera\", so apps list a black camera by that name").arg(in.loopbackDevices.value(i));
        old.fix = QStringLiteral("sudo v4l2loopback-ctl delete %1").arg(in.loopbackDevices.value(i));
        checks << old;
    }

    // The bug that broke the camera once: two packages each set the module's
    // options, and only one file wins.
    if (in.modprobeFiles.size() > 1) {
        Check conflict;
        conflict.name = QStringLiteral("driver settings");
        conflict.warning = true;
        conflict.detail = QStringLiteral("%1 files set v4l2loopback's options, and only one wins: %2")
                              .arg(in.modprobeFiles.size())
                              .arg(in.modprobeFiles.join(", "));
        conflict.fix = QStringLiteral("keep only Halo's file");
        checks << conflict;
    }

    Check camera;
    camera.name = QStringLiteral("real camera");
    camera.ok = !in.camera.isEmpty();
    camera.detail = camera.ok ? in.camera : QStringLiteral("no camera found");
    camera.fix = QStringLiteral("check that the camera is connected and that no other program is using it");
    checks << camera;

    Check engine;
    engine.name = QStringLiteral("engine");
    engine.ok = !in.engine.isEmpty();
    engine.detail = engine.ok ? QStringLiteral("running") : QStringLiteral("not running");
    engine.fix = in.serviceEnabled == QLatin1String("enabled") ? QStringLiteral("systemctl --user restart halo; journalctl --user -u halo for why it stopped")
                                                               : QStringLiteral("systemctl --user enable --now halo");
    checks << engine;

    if (engine.ok) {
        const QJsonObject st = in.engine.value("state").toObject();
        Check output;
        output.name = QStringLiteral("writing");
        output.ok = st.value("output").toString() == QLatin1String("ok");
        output.detail = output.ok ? QStringList{st.value("outputDevice").toString(), st.value("pipewire").toString() == QLatin1String("ok") ? QStringLiteral("PipeWire") : QString()}.filter(QRegularExpression(".")).join(QStringLiteral(" and "))
                                  : st.value("output").toString() + ": " + st.value("outputDetail").toString();
        output.fix = QStringLiteral("journalctl --user -u halo");
        checks << output;

        Check pipewire;
        pipewire.name = QStringLiteral("PipeWire camera");
        pipewire.ok = st.value("pipewire").toString() == QLatin1String("ok");
        pipewire.detail = pipewire.ok ? QStringLiteral("\"%1\" is listed for Discord and browsers").arg(in.label)
                                      : st.value("pipewire").toString();
        pipewire.fix = QStringLiteral("systemctl --user restart pipewire wireplumber halo");
        checks << pipewire;

        Check effects;
        effects.name = QStringLiteral("effects");
        effects.ok = !st.value("safeMode").toBool() && st.value("modelError").toString().isEmpty();
        effects.warning = !effects.ok;
        effects.detail = effects.ok ? QStringLiteral("the person model works")
                                    : QStringLiteral("off, the picture is softened instead: %1").arg(st.value("modelError").toString());
        effects.fix = QStringLiteral("systemctl --user restart halo; if it keeps failing, report it with journalctl --user -u halo");
        checks << effects;
    }

    Check service;
    service.name = QStringLiteral("starts at login");
    service.ok = in.serviceEnabled == QLatin1String("enabled");
    service.warning = !service.ok;
    service.detail = service.ok ? QStringLiteral("yes") : QStringLiteral("no");
    service.fix = QStringLiteral("systemctl --user enable halo");
    checks << service;

    return checks;
}

}  // namespace cli

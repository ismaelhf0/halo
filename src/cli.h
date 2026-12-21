#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

// Halo's command line: `halo engine` runs the service, and the rest talk to
// it over the control socket, so they need no display and are what the bar,
// scripts and agents use.
namespace cli {

// Whether `args` (without the program name) is a command that runs without a
// window: everything but `open` and no arguments at all.
bool isHeadless(const QStringList &args);

// Runs a headless command and returns its exit code. Needs a
// QCoreApplication (or QGuiApplication) to exist.
int run(const QStringList &args);

// One check of `halo doctor`.
struct Check {
    QString name;
    bool ok = false;
    bool warning = false;  // not ok, but Halo still works
    QString detail;
    QString fix;  // what to do about it, when not ok
};

// The checks, from what is on this machine and what the engine says (an
// empty reply when it isn't running). Split out so tests can feed it.
struct DoctorInput {
    bool moduleLoaded = false;
    QStringList loopbackCards;  // card names of every v4l2loopback node
    QStringList loopbackDevices; // their paths, in the same order
    QString label;              // the one Halo writes
    QString camera;             // the camera found, or empty
    QStringList modprobeFiles;  // files setting "options v4l2loopback"
    QJsonObject engine;         // the engine's reply to "get", or {}
    QString serviceEnabled;     // systemctl's answer: "enabled", "disabled", ...
};
QList<Check> doctor(const DoctorInput &in);

// `halo setup`: the bar widget's id, and the /dev/video camera that
// `--device` adds, with the files it writes.
inline constexpr char kPluginId[] = "mael.halo";
inline constexpr int kDeviceNumber = 40;
inline constexpr char kModprobeFile[] = "/etc/modprobe.d/halo.conf";
inline constexpr char kModulesLoadFile[] = "/etc/modules-load.d/halo.conf";
QString modprobeConf(const QString &label);

// What `halo watch` prints for the bar: the few things a bar widget shows,
// from the engine's reply (or {} when it isn't running). The status is
// translated and has no countdown; the widget counts down from focusEndsAt.
QJsonObject barSummary(const QJsonObject &reply, qint64 nowMs);

}  // namespace cli

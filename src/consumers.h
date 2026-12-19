#pragma once

#include <QString>
#include <QStringList>

// Which apps are reading the virtual camera. v4l2loopback keeps no count of
// its readers, so this looks at which of the user's processes have the device
// open. It runs only when inotify reports the device being opened or closed,
// never on a timer.
namespace consumers {

// The names of the processes, other than `self`, that have `device` open,
// sorted and without duplicates. `proc` is /proc, or a fake one in tests.
QStringList find(const QString &device, long long self, const QString &proc = QStringLiteral("/proc"));

// A readable name for a process name: "vesktop" -> "Discord".
QString displayName(const QString &process);

}  // namespace consumers

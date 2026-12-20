#include "consumers.h"

#include <QFile>
#include <QHash>

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <climits>
#include <cstdlib>

namespace consumers {

QStringList find(const QString &device, long long self, const QString &proc) {
    const QByteArray target = device.toLocal8Bit();
    const QByteArray root = proc.toLocal8Bit();
    QStringList names;

    DIR *processes = opendir(root.constData());
    if (!processes)
        return names;
    while (dirent *entry = readdir(processes)) {
        char *end = nullptr;
        const long long pid = std::strtoll(entry->d_name, &end, 10);
        if (*end != '\0' || pid <= 0 || pid == self)
            continue;
        const QByteArray dir = root + '/' + entry->d_name;
        // Only the user's own processes can be read, so skip the rest
        // without trying.
        struct stat info {};
        if (stat(dir.constData(), &info) != 0 || info.st_uid != getuid())
            continue;
        DIR *fds = opendir((dir + "/fd").constData());
        if (!fds)
            continue;
        bool found = false;
        while (dirent *fd = readdir(fds)) {
            if (fd->d_name[0] == '.')
                continue;
            char link[PATH_MAX];
            const ssize_t length = readlink((dir + "/fd/" + fd->d_name).constData(), link, sizeof link);
            if (length == target.size() && qstrncmp(link, target.constData(), size_t(length)) == 0) {
                found = true;
                break;
            }
        }
        closedir(fds);
        if (!found)
            continue;
        QFile comm(QString::fromLocal8Bit(dir + "/comm"));
        const QString name = comm.open(QIODevice::ReadOnly) ? QString::fromLocal8Bit(comm.readAll()).trimmed() : QString();
        const QString shown = displayName(name);
        if (!names.contains(shown))
            names << shown;
    }
    closedir(processes);
    names.sort(Qt::CaseInsensitive);
    return names;
}

QString displayName(const QString &process) {
    static const QHash<QString, QString> known{
        {"vesktop", "Discord"},       {"Discord", "Discord"},   {"discord", "Discord"},
        {"legcord", "Discord"},       {"webcord", "Discord"},   {"chrome", "Chrome"},
        {"chromium", "Chromium"},     {"firefox", "Firefox"},   {"zoom", "Zoom"},
        {"obs", "OBS"},               {"teams", "Teams"},       {"slack", "Slack"},
        {"pipewire", "PipeWire"},     {"wireplumber", "PipeWire"}, {"ffmpeg", "ffmpeg"},
        {"brave", "Brave"},           {"signal-desktop", "Signal"}, {"halo", "Halo"},
    };
    if (process.isEmpty())
        return QStringLiteral("?");
    // Chromium and Electron name their threads and helpers after the app
    // with a suffix ("chrome_crashpad", "vesktop --type=...").
    for (auto it = known.begin(); it != known.end(); ++it)
        if (process == it.key() || process.startsWith(it.key() + '_') || process.startsWith(it.key() + '-'))
            return it.value();
    return process;
}

}  // namespace consumers

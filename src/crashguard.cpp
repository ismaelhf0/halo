#include "crashguard.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

bool CrashGuard::recordStart(qint64 nowMs) {
    QList<qint64> starts;
    QFile in(m_file);
    if (in.open(QIODevice::ReadOnly)) {
        for (const QByteArray &line : in.readAll().split('\n')) {
            bool ok = false;
            const qint64 at = line.trimmed().toLongLong(&ok);
            if (ok && nowMs - at < windowMs && at <= nowMs)
                starts << at;
        }
    }
    starts << nowMs;

    QDir().mkpath(QFileInfo(m_file).absolutePath());
    QSaveFile out(m_file);
    out.setDirectWriteFallback(false);
    if (out.open(QIODevice::WriteOnly)) {
        for (qint64 at : starts)
            out.write(QByteArray::number(at) + '\n');
        out.commit();
    }
    return starts.size() >= crashesForSafeMode;
}

void CrashGuard::markHealthy() {
    QFile::remove(m_file);
}

#pragma once

#include <QString>

// Notices an engine that keeps crashing and starts it in safe mode: the
// camera passes through with no model, which is the part most likely to be
// at fault. systemd restarts the engine after a crash, so without this a
// model that crashes on load would take the camera down in a loop.
//
// Each start is written to a small state file; a run that lasts
// `healthyAfterMs` clears it.
class CrashGuard {
public:
    static constexpr int crashesForSafeMode = 3;
    static constexpr qint64 windowMs = 60'000;
    static constexpr qint64 healthyAfterMs = 30'000;

    explicit CrashGuard(const QString &stateFile) : m_file(stateFile) {}

    // Records a start at `nowMs` and returns whether to run in safe mode:
    // true when this is the third start within a minute with no healthy run
    // between them.
    bool recordStart(qint64 nowMs);
    // The engine has run long enough to count as working.
    void markHealthy();

private:
    QString m_file;
};

#pragma once

#include <QImage>
#include <QMutex>
#include <QObject>
#include <QString>

#include <atomic>
#include <thread>

// Reads Halo's virtual camera the way a call app does, on a thread of its
// own, so the window's preview is exactly what the call sees. Reading it
// also counts as an app watching, which is what wakes the camera for the
// preview; stopping lets it go back to standby.
class FeedReader : public QObject {
    Q_OBJECT

public:
    explicit FeedReader(QObject *parent = nullptr);
    ~FeedReader() override;

    // Reads `device` while `active`; either may change at any time. A
    // device of "pipewire:<node name>" reads that PipeWire node instead.
    void setSource(const QString &device, bool active);
    // The newest frame, or a null image if none came since the last call.
    // Safe from any thread (the render thread calls it).
    QImage takeFrame();

signals:
    // Emitted from the reader's thread; at most one waits at a time.
    void frameReady();

private:
    void run(QString device);
    void runPipeWire(const QString &node);

public:
    // Called from PipeWire's callbacks, on the reader's thread.
    void publish(const QImage &image);

private:
    void stop();

    QString m_device;
    bool m_active = false;
    std::thread m_thread;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_pending{false};
    QMutex m_lock;
    QImage m_frame;
};

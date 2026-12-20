#pragma once

#include "io.h"

#include <chrono>
#include <cstdint>
#include <vector>

// Writes frames to a v4l2loopback device, which apps list as a webcam, and
// tells who reads it. v4l2loopback keeps no count of its readers, so the
// readers are found by looking at which of the user's processes have the
// device open, only when inotify reports it being opened or closed.
class Loopback : public FrameSink {
public:
    // Writes the loopback whose card is `label`, or `wanted` when that names
    // one. Looked up again at every open, so a device set up while the
    // engine runs is found.
    Loopback(QString label, QString wanted = QString()) : m_label(std::move(label)), m_wanted(std::move(wanted)) {}
    ~Loopback() override;

    QString device() const override { return m_device; }

    bool open(cv::Size size, QString *state, QString *detail) override;
    void close() override;
    bool isOpen() const override { return m_fd >= 0; }
    bool write(const cv::Mat &bgr) override;
    bool writeAgain() override;
    QStringList readers() override;
    void waitForReaders(int ms) override;
    int readersFd() const override { return m_inotify; }
    bool rescanPending() const override { return m_rescan; }

private:
    bool writeBuffer();
    void drainEvents();

    QString m_label;
    QString m_wanted;
    QString m_device;
    int m_fd = -1;
    int m_inotify = -1;
    cv::Size m_size;
    std::vector<uint8_t> m_buffer;
    QStringList m_readers;
    bool m_rescan = true;
    std::chrono::steady_clock::time_point m_rescanAt{};
};

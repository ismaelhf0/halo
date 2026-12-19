#pragma once

#include "io.h"

#include <vector>

// Reads a V4L2 camera directly, with memory-mapped buffers, rather than
// through OpenCV's VideoCapture: its read() can block forever on a camera
// that stalls, and the engine must notice a stall within a second. Every wait
// here is a poll() with a timeout.
//
// The Mac's camera only streams NV12 at a few fixed sizes (1920x1080,
// 1760x1328, ...). The nearest size at least as large as the one asked for
// is streamed and scaled down in YUV, before the one colour conversion.
class V4l2Camera : public FrameSource {
public:
    // `wanted` is a /dev/video path, or empty to find the Mac's camera. The
    // device is looked up again at every open, so a camera plugged in later
    // is found.
    explicit V4l2Camera(QString wanted = QString()) : m_wanted(std::move(wanted)) {}
    ~V4l2Camera() override { close(); }

    QString device() const override { return m_device; }

    bool open(cv::Size size, int fps, QString *error) override;
    void close() override;
    bool isOpen() const override { return m_fd >= 0; }
    Grab grab(cv::Mat &bgr, int timeoutMs) override;

private:
    struct Buffer {
        void *data = nullptr;
        size_t length = 0;
    };

    QString m_wanted;
    QString m_device;
    int m_fd = -1;
    std::vector<Buffer> m_buffers;
    cv::Size m_stream;  // what the camera sends
    cv::Size m_out;     // what grab() returns
    int m_stride = 0;
    cv::Mat m_nv12;     // the scaled-down frame, still NV12
};

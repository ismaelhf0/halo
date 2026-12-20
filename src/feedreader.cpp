#include "feedreader.h"

#include <opencv2/imgproc.hpp>

#include <linux/videodev2.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <vector>

FeedReader::FeedReader(QObject *parent) : QObject(parent) {}

FeedReader::~FeedReader() {
    stop();
}

void FeedReader::setSource(const QString &device, bool active) {
    if (device == m_device && active == m_active)
        return;
    stop();
    m_device = device;
    m_active = active;
    if (active && !device.isEmpty()) {
        m_running = true;
        m_thread = std::thread([this, device] { run(device); });
    }
}

void FeedReader::stop() {
    m_running = false;
    if (m_thread.joinable())
        m_thread.join();
    QMutexLocker lock(&m_lock);
    m_frame = QImage();
}

QImage FeedReader::takeFrame() {
    QMutexLocker lock(&m_lock);
    m_pending = false;
    QImage frame = m_frame;
    m_frame = QImage();
    return frame;
}

void FeedReader::run(QString device) {
    while (m_running) {
        // The device can vanish and come back (the engine restarting, the
        // module reloading); keep trying, gently.
        const int fd = ::open(device.toLocal8Bit().constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }
        v4l2_format format{};
        format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        if (ioctl(fd, VIDIOC_G_FMT, &format) < 0 || format.fmt.pix.pixelformat != V4L2_PIX_FMT_YUYV
            || format.fmt.pix.width == 0 || format.fmt.pix.height == 0) {
            ::close(fd);
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }
        const int w = int(format.fmt.pix.width), h = int(format.fmt.pix.height);
        const size_t stride = format.fmt.pix.bytesperline ? format.fmt.pix.bytesperline : size_t(w) * 2;

        // Streaming with mapped buffers, as call apps read it: v4l2loopback
        // never hands frames to a plain read().
        struct Mapped { void *data; size_t length; };
        std::vector<Mapped> buffers;
        bool ok = true;
        v4l2_requestbuffers request{};
        request.count = 3;
        request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        request.memory = V4L2_MEMORY_MMAP;
        if (ioctl(fd, VIDIOC_REQBUFS, &request) < 0 || request.count < 1)
            ok = false;
        for (unsigned i = 0; ok && i < request.count; ++i) {
            v4l2_buffer buf{};
            buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            buf.memory = V4L2_MEMORY_MMAP;
            buf.index = i;
            if (ioctl(fd, VIDIOC_QUERYBUF, &buf) < 0) { ok = false; break; }
            void *data = mmap(nullptr, buf.length, PROT_READ, MAP_SHARED, fd, buf.m.offset);
            if (data == MAP_FAILED) { ok = false; break; }
            buffers.push_back({data, buf.length});
            if (ioctl(fd, VIDIOC_QBUF, &buf) < 0) { ok = false; break; }
        }
        v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        if (ok && ioctl(fd, VIDIOC_STREAMON, &type) < 0)
            ok = false;

        cv::Mat rgb;
        while (ok && m_running) {
            pollfd pfd{fd, POLLIN, 0};
            const int ready = ::poll(&pfd, 1, 200);
            if (ready == 0)
                continue;
            if (ready < 0 || (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)))
                break;
            v4l2_buffer buf{};
            buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            buf.memory = V4L2_MEMORY_MMAP;
            if (ioctl(fd, VIDIOC_DQBUF, &buf) < 0) {
                if (errno == EAGAIN)
                    continue;
                break;
            }
            const cv::Mat yuyv(h, w, CV_8UC2, buffers[buf.index].data, stride);
            cv::cvtColor(yuyv, rgb, cv::COLOR_YUV2RGB_YUYV);
            ioctl(fd, VIDIOC_QBUF, &buf);
            QImage image(rgb.data, w, h, int(rgb.step), QImage::Format_RGB888);
            {
                QMutexLocker lock(&m_lock);
                m_frame = image.copy();
            }
            // One notification at a time: a busy GUI thread never queues up
            // frames it would skip anyway.
            if (!m_pending.exchange(true))
                emit frameReady();
        }
        ioctl(fd, VIDIOC_STREAMOFF, &type);
        for (const Mapped &m : buffers)
            munmap(m.data, m.length);
        ::close(fd);
        if (m_running)
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
}

#include "loopback.h"

#include "consumers.h"
#include "devices.h"
#include "effects.h"

#include <linux/videodev2.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <thread>

using Clock = std::chrono::steady_clock;

Loopback::~Loopback() {
    close();
}

bool Loopback::open(cv::Size size, QString *state, QString *detail) {
    close();
    m_device = devices::pickOutput(devices::scan(), m_label, m_wanted);
    if (m_device.isEmpty()) {
        *state = QStringLiteral("missing");
        *detail = QStringLiteral("no v4l2loopback device named \"%1\"").arg(m_label);
        return false;
    }
    m_fd = ::open(m_device.toLocal8Bit().constData(), O_WRONLY | O_CLOEXEC);
    if (m_fd < 0) {
        const int err = errno;
        *state = err == ENOENT ? QStringLiteral("missing") : err == EACCES ? QStringLiteral("denied") : QStringLiteral("failed");
        *detail = QString::fromLocal8Bit(std::strerror(err));
        return false;
    }

    // A device that isn't a v4l2loopback output (a real camera at that
    // number) refuses an output format, so this also checks what it is.
    v4l2_format format{};
    format.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    format.fmt.pix.width = size.width;
    format.fmt.pix.height = size.height;
    format.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
    format.fmt.pix.field = V4L2_FIELD_NONE;
    format.fmt.pix.bytesperline = size.width * 2;
    format.fmt.pix.sizeimage = size.width * size.height * 2;
    format.fmt.pix.colorspace = V4L2_COLORSPACE_SMPTE170M;
    if (ioctl(m_fd, VIDIOC_S_FMT, &format) < 0) {
        *state = QStringLiteral("failed");
        *detail = QString::fromLocal8Bit(std::strerror(errno));
        close();
        return false;
    }
    m_size = size;

    // Our own open and writes are on this fd, which stays open, so every
    // event after this is another process opening or closing the device.
    m_inotify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (m_inotify >= 0 && inotify_add_watch(m_inotify, m_device.toLocal8Bit().constData(), IN_OPEN | IN_CLOSE) < 0) {
        ::close(m_inotify);
        m_inotify = -1;
    }
    m_rescan = true;
    m_rescanAt = Clock::now();
    return true;
}

void Loopback::close() {
    if (m_fd >= 0)
        ::close(m_fd);
    if (m_inotify >= 0)
        ::close(m_inotify);
    m_fd = m_inotify = -1;
    m_buffer.clear();
    m_readers.clear();
}

bool Loopback::write(const cv::Mat &bgr) {
    if (m_fd < 0 || bgr.size() != m_size)
        return false;
    effects::toYuyv(bgr, m_buffer);
    return writeBuffer();
}

bool Loopback::writeAgain() {
    return m_fd >= 0 && !m_buffer.empty() && writeBuffer();
}

bool Loopback::writeBuffer() {
    const ssize_t written = ::write(m_fd, m_buffer.data(), m_buffer.size());
    return written == ssize_t(m_buffer.size());
}

void Loopback::drainEvents() {
    if (m_inotify < 0)
        return;
    char events[4096];
    bool any = false;
    while (::read(m_inotify, events, sizeof events) > 0)
        any = true;
    if (any) {
        // An app opens the device several times while it sets it up; look
        // once it has settled.
        m_rescan = true;
        m_rescanAt = Clock::now() + std::chrono::milliseconds(150);
    }
}

QStringList Loopback::readers() {
    if (m_fd < 0)
        return {};
    drainEvents();
    if (m_rescan && Clock::now() >= m_rescanAt) {
        m_rescan = false;
        m_readers = consumers::find(m_device, getpid());
    }
    return m_readers;
}

void Loopback::waitForReaders(int ms) {
    if (m_rescan)
        ms = std::min(ms, 150);
    if (m_inotify < 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        return;
    }
    pollfd fd{m_inotify, POLLIN, 0};
    ::poll(&fd, 1, ms);
}

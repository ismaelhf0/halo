#include "camera.h"

#include "devices.h"

#include <opencv2/imgproc.hpp>

#include <linux/videodev2.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>
#include <cmath>
#include <cstring>

namespace {

int xioctl(int fd, unsigned long request, void *arg) {
    int r;
    do
        r = ioctl(fd, request, arg);
    while (r < 0 && errno == EINTR);
    return r;
}

QString errorText(int err) {
    return QString::fromLocal8Bit(std::strerror(err));
}

// The smallest NV12 size the camera offers that covers `want` (so it can be
// cropped to it without upscaling), preferring the same shape. Falls back to
// the largest size.
cv::Size pickStreamSize(int fd, cv::Size want) {
    cv::Size best, largest;
    const double aspect = double(want.width) / want.height;
    v4l2_frmsizeenum size{};
    size.pixel_format = V4L2_PIX_FMT_NV12;
    for (size.index = 0; xioctl(fd, VIDIOC_ENUM_FRAMESIZES, &size) == 0; ++size.index) {
        if (size.type != V4L2_FRMSIZE_TYPE_DISCRETE)
            return want;  // a stepwise camera takes the size as is
        const cv::Size s(int(size.discrete.width), int(size.discrete.height));
        if (s.area() > largest.area())
            largest = s;
        if (s.width < want.width || s.height < want.height)
            continue;
        const bool sameShape = std::abs(double(s.width) / s.height - aspect) < 0.01;
        const bool bestSameShape = !best.empty() && std::abs(double(best.width) / best.height - aspect) < 0.01;
        if (best.empty() || (sameShape && !bestSameShape) || (sameShape == bestSameShape && s.area() < best.area()))
            best = s;
    }
    return best.empty() ? (largest.empty() ? want : largest) : best;
}

}  // namespace

bool V4l2Camera::open(cv::Size size, int fps, QString *error) {
    close();
    auto fail = [&](const QString &why) {
        if (error)
            *error = why;
        close();
        return false;
    };

    m_device = devices::pickCamera(devices::scan(), m_wanted);
    if (m_device.isEmpty())
        return fail(QStringLiteral("missing"));
    m_fd = ::open(m_device.toLocal8Bit().constData(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (m_fd < 0)
        return fail(errno == ENOENT ? QStringLiteral("missing") : errorText(errno));

    m_out = cv::Size(size.width & ~1, size.height & ~1);
    m_stream = pickStreamSize(m_fd, m_out);

    v4l2_format format{};
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    format.fmt.pix.width = m_stream.width;
    format.fmt.pix.height = m_stream.height;
    format.fmt.pix.pixelformat = V4L2_PIX_FMT_NV12;
    format.fmt.pix.field = V4L2_FIELD_NONE;
    if (xioctl(m_fd, VIDIOC_S_FMT, &format) < 0)
        return fail(errno == EBUSY ? QStringLiteral("busy") : errorText(errno));
    if (format.fmt.pix.pixelformat != V4L2_PIX_FMT_NV12)
        return fail(QStringLiteral("the camera doesn't offer NV12"));
    m_stream = cv::Size(int(format.fmt.pix.width), int(format.fmt.pix.height));
    m_stride = int(format.fmt.pix.bytesperline ? format.fmt.pix.bytesperline : format.fmt.pix.width);

    v4l2_streamparm parm{};
    parm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    parm.parm.capture.timeperframe = {1, unsigned(fps)};
    xioctl(m_fd, VIDIOC_S_PARM, &parm);  // a camera that ignores it still works

    // Three buffers: one being filled, one ready, one being read. More only
    // adds latency.
    v4l2_requestbuffers request{};
    request.count = 3;
    request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    request.memory = V4L2_MEMORY_MMAP;
    if (xioctl(m_fd, VIDIOC_REQBUFS, &request) < 0 || request.count < 2)
        return fail(errno == EBUSY ? QStringLiteral("busy") : errorText(errno));

    for (unsigned i = 0; i < request.count; ++i) {
        v4l2_buffer buf{};
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        if (xioctl(m_fd, VIDIOC_QUERYBUF, &buf) < 0)
            return fail(errorText(errno));
        void *data = mmap(nullptr, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, m_fd, buf.m.offset);
        if (data == MAP_FAILED)
            return fail(errorText(errno));
        m_buffers.push_back({data, buf.length});
        if (xioctl(m_fd, VIDIOC_QBUF, &buf) < 0)
            return fail(errorText(errno));
    }

    v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (xioctl(m_fd, VIDIOC_STREAMON, &type) < 0)
        return fail(errno == EBUSY ? QStringLiteral("busy") : errorText(errno));
    return true;
}

void V4l2Camera::close() {
    if (m_fd >= 0) {
        v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        xioctl(m_fd, VIDIOC_STREAMOFF, &type);
    }
    for (const Buffer &b : m_buffers)
        munmap(b.data, b.length);
    m_buffers.clear();
    if (m_fd >= 0)
        ::close(m_fd);
    m_fd = -1;
}

FrameSource::Grab V4l2Camera::grab(cv::Mat &bgr, int timeoutMs) {
    if (m_fd < 0)
        return Grab::Lost;
    pollfd pfd{m_fd, POLLIN, 0};
    const int ready = ::poll(&pfd, 1, timeoutMs);
    if (ready == 0 || (ready < 0 && errno == EINTR))
        return Grab::Timeout;
    if (ready < 0 || (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)))
        return Grab::Lost;

    v4l2_buffer buf{};
    buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    if (xioctl(m_fd, VIDIOC_DQBUF, &buf) < 0)
        return errno == EAGAIN ? Grab::Timeout : Grab::Lost;

    const auto *data = static_cast<const uchar *>(m_buffers[buf.index].data);
    const cv::Mat y(m_stream.height, m_stream.width, CV_8UC1, const_cast<uchar *>(data), size_t(m_stride));
    const cv::Mat uv(m_stream.height / 2, m_stream.width / 2, CV_8UC2,
                     const_cast<uchar *>(data) + size_t(m_stride) * m_stream.height, size_t(m_stride));

    // Crop to the output's shape, centred, then scale the luma and chroma
    // planes separately while still in YUV: half the bytes of BGR, and the
    // colour conversion then runs once at the small size.
    const double aspect = double(m_out.width) / m_out.height;
    int cw = m_stream.width, ch = m_stream.height;
    if (double(cw) / ch > aspect)
        cw = int(ch * aspect) & ~1;
    else
        ch = int(cw / aspect) & ~1;
    const int cx = ((m_stream.width - cw) / 2) & ~1, cy = ((m_stream.height - ch) / 2) & ~1;

    m_nv12.create(m_out.height * 3 / 2, m_out.width, CV_8UC1);
    cv::Mat yOut = m_nv12.rowRange(0, m_out.height);
    cv::Mat uvOut(m_out.height / 2, m_out.width / 2, CV_8UC2, m_nv12.ptr(m_out.height));
    const cv::Mat yCrop = y(cv::Rect(cx, cy, cw, ch));
    const cv::Mat uvCrop = uv(cv::Rect(cx / 2, cy / 2, cw / 2, ch / 2));
    if (yCrop.size() == m_out) {
        yCrop.copyTo(yOut);
        uvCrop.copyTo(uvOut);
    } else {
        cv::resize(yCrop, yOut, m_out, 0, 0, cv::INTER_LINEAR);
        cv::resize(uvCrop, uvOut, uvOut.size(), 0, 0, cv::INTER_LINEAR);
    }

    xioctl(m_fd, VIDIOC_QBUF, &buf);
    cv::cvtColor(m_nv12, bgr, cv::COLOR_YUV2BGR_NV12);
    return Grab::Frame;
}

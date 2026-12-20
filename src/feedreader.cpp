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

#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>
#include <spa/pod/builder.h>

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

void FeedReader::publish(const QImage &image) {
    {
        QMutexLocker lock(&m_lock);
        m_frame = image;
    }
    if (!m_pending.exchange(true))
        emit frameReady();
}

void FeedReader::run(QString device) {
    if (device.startsWith(QLatin1String("pipewire:"))) {
        runPipeWire(device.mid(9));
        return;
    }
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

// --- PipeWire ----------------------------------------------------------

namespace {

struct PwReader {
    FeedReader *owner = nullptr;
    pw_stream *stream = nullptr;
    spa_video_info_raw info{};
    bool failed = false;
    cv::Mat rgb;
};

const pw_stream_events kReaderEvents = [] {
    pw_stream_events e{};
    e.version = PW_VERSION_STREAM_EVENTS;
    e.state_changed = [](void *data, pw_stream_state, pw_stream_state state, const char *) {
        if (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED)
            static_cast<PwReader *>(data)->failed = true;
    };
    e.param_changed = [](void *data, uint32_t id, const spa_pod *param) {
        auto *r = static_cast<PwReader *>(data);
        if (id == SPA_PARAM_Format && param)
            spa_format_video_raw_parse(param, &r->info);
    };
    e.process = [](void *data) {
        auto *r = static_cast<PwReader *>(data);
        pw_buffer *b = pw_stream_dequeue_buffer(r->stream);
        if (!b)
            return;
        const spa_data &d = b->buffer->datas[0];
        const int w = int(r->info.size.width), h = int(r->info.size.height);
        const int stride = d.chunk->stride > 0 ? d.chunk->stride : w * 2;
        if (d.data && w > 0 && h > 0 && d.chunk->size >= uint32_t(stride * h)) {
            const cv::Mat yuyv(h, w, CV_8UC2, static_cast<uchar *>(d.data) + d.chunk->offset, size_t(stride));
            cv::cvtColor(yuyv, r->rgb, cv::COLOR_YUV2RGB_YUYV);
            r->owner->publish(QImage(r->rgb.data, w, h, int(r->rgb.step), QImage::Format_RGB888).copy());
        }
        pw_stream_queue_buffer(r->stream, b);
    };
    return e;
}();

} // namespace

void FeedReader::runPipeWire(const QString &node) {
    static std::once_flag once;
    std::call_once(once, [] { pw_init(nullptr, nullptr); });
    const QByteArray target = node.toUtf8();

    while (m_running) {
        pw_main_loop *loop = pw_main_loop_new(nullptr);
        // Named Halo so the engine leaves the window out of "seen in".
        pw_context *context = pw_context_new(pw_main_loop_get_loop(loop), pw_properties_new(PW_KEY_APP_NAME, "Halo", nullptr), 0);
        pw_core *core = context ? pw_context_connect(context, nullptr, 0) : nullptr;
        PwReader reader;
        reader.owner = this;
        spa_hook hook{};
        if (core) {
            reader.stream = pw_stream_new(core, "Halo preview",
                pw_properties_new(PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY, "Capture",
                                  PW_KEY_MEDIA_ROLE, "Camera", PW_KEY_TARGET_OBJECT, target.constData(),
                                  "node.dont-reconnect", "true", nullptr));
            pw_stream_add_listener(reader.stream, &hook, &kReaderEvents, &reader);
            uint8_t buffer[512];
            spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof buffer);
            const spa_pod *params[] = {static_cast<const spa_pod *>(spa_pod_builder_add_object(&b,
                SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
                SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
                SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
                SPA_FORMAT_VIDEO_format, SPA_POD_Id(SPA_VIDEO_FORMAT_YUY2)))};
            if (pw_stream_connect(reader.stream, PW_DIRECTION_INPUT, PW_ID_ANY,
                                  pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS), params, 1) < 0)
                reader.failed = true;
            // Turns of the loop short enough to notice stop() quickly.
            while (m_running && !reader.failed)
                pw_loop_iterate(pw_main_loop_get_loop(loop), 200);
            spa_hook_remove(&hook);
            pw_stream_destroy(reader.stream);
            pw_core_disconnect(core);
        }
        if (context)
            pw_context_destroy(context);
        pw_main_loop_destroy(loop);
        // The engine restarting or PipeWire coming back: try again, gently.
        for (int i = 0; i < 5 && m_running; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

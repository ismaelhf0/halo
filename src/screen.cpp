#include "screen.h"

#include "layout.h"

#include <opencv2/imgproc.hpp>

#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>
#include <spa/pod/builder.h>
#include <spa/utils/result.h>

#include <unistd.h>

namespace {

ScreenFeed *self(void *data) { return static_cast<ScreenFeed *>(data); }

const pw_stream_events kEvents = [] {
    pw_stream_events e{};
    e.version = PW_VERSION_STREAM_EVENTS;
    e.state_changed = [](void *data, pw_stream_state, pw_stream_state state, const char *error) { self(data)->onState(int(state), error); };
    e.param_changed = [](void *data, uint32_t id, const spa_pod *param) { self(data)->onParam(id, param); };
    e.process = [](void *data) { self(data)->onProcess(); };
    return e;
}();

}  // namespace

bool ScreenFeed::open(int fd, uint32_t node, QString *error) {
    close();
    static std::once_flag once;
    std::call_once(once, [] { pw_init(nullptr, nullptr); });
    m_ended = false;
    m_format = m_width = m_height = 0;

    auto fail = [&](const QString &why) {
        close();
        *error = why;
        return false;
    };

    m_loop = pw_thread_loop_new("halo-screen", nullptr);
    if (!m_loop) {
        ::close(fd);
        return fail(QStringLiteral("PipeWire couldn't start a thread"));
    }
    m_context = pw_context_new(pw_thread_loop_get_loop(m_loop), pw_properties_new(PW_KEY_APP_NAME, "Halo", nullptr), 0);
    if (!m_context || pw_thread_loop_start(m_loop) < 0) {
        ::close(fd);
        return fail(QStringLiteral("PipeWire couldn't start"));
    }
    pw_thread_loop_lock(m_loop);
    // The portal's remote: it sees only the stream the user picked.
    m_core = pw_context_connect_fd(m_context, fd, nullptr, 0);
    if (!m_core) {
        pw_thread_loop_unlock(m_loop);
        return fail(QStringLiteral("PipeWire refused the screen's connection"));
    }
    m_stream = pw_stream_new(m_core, "Halo screen",
                             pw_properties_new(PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE, "Screen", nullptr));
    m_hook = new spa_hook{};
    pw_stream_add_listener(m_stream, m_hook, &kEvents, this);

    // Plain memory in the 32-bit layouts compositors produce; no modifiers
    // are offered, so the compositor doesn't send GPU buffers.
    uint8_t buffer[1024];
    spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof buffer);
    spa_rectangle minSize = SPA_RECTANGLE(1, 1), defSize = SPA_RECTANGLE(1920, 1080), maxSize = SPA_RECTANGLE(16384, 16384);
    spa_fraction minRate = SPA_FRACTION(0, 1), defRate = SPA_FRACTION(uint32_t(m_fps), 1), maxRate = SPA_FRACTION(1000, 1);
    const spa_pod *params[] = {static_cast<const spa_pod *>(spa_pod_builder_add_object(&b,
        SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
        SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
        SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(5, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRA,
                                                         SPA_VIDEO_FORMAT_RGBx, SPA_VIDEO_FORMAT_RGBA),
        SPA_FORMAT_VIDEO_size, SPA_POD_CHOICE_RANGE_Rectangle(&defSize, &minSize, &maxSize),
        SPA_FORMAT_VIDEO_framerate, SPA_POD_CHOICE_RANGE_Fraction(&defRate, &minRate, &maxRate)))};
    const int res = pw_stream_connect(m_stream, PW_DIRECTION_INPUT, node,
                                      pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS), params, 1);
    pw_thread_loop_unlock(m_loop);
    if (res < 0)
        return fail(QStringLiteral("PipeWire refused the screen: %1").arg(QString::fromUtf8(spa_strerror(res))));
    return true;
}

void ScreenFeed::close() {
    if (m_loop)
        pw_thread_loop_stop(m_loop);
    if (m_stream) {
        spa_hook_remove(m_hook);
        pw_stream_destroy(m_stream);
        m_stream = nullptr;
    }
    if (m_core) {
        pw_core_disconnect(m_core);
        m_core = nullptr;
    }
    if (m_context) {
        pw_context_destroy(m_context);
        m_context = nullptr;
    }
    if (m_loop) {
        pw_thread_loop_destroy(m_loop);
        m_loop = nullptr;
    }
    delete m_hook;
    m_hook = nullptr;
    if (m_frames)
        m_frames->setLive(false);
}

void ScreenFeed::onState(int state, const char *) {
    if (state == PW_STREAM_STATE_STREAMING)
        m_frames->setLive(true);
    if (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED) {
        m_ended = true;
        m_frames->setLive(false);
    }
}

void ScreenFeed::onParam(uint32_t id, const spa_pod *param) {
    if (id != SPA_PARAM_Format || !param)
        return;
    spa_video_info_raw info{};
    if (spa_format_video_raw_parse(param, &info) < 0)
        return;
    m_format = info.format;
    m_width = info.size.width;
    m_height = info.size.height;
    uint8_t buffer[512];
    spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof buffer);
    const spa_pod *params[] = {static_cast<const spa_pod *>(spa_pod_builder_add_object(&b,
        SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
        SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(4, 2, 8),
        SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int((1 << SPA_DATA_MemPtr) | (1 << SPA_DATA_MemFd))))};
    pw_stream_update_params(m_stream, params, 1);
}

void ScreenFeed::onProcess() {
    pw_buffer *b = pw_stream_dequeue_buffer(m_stream);
    if (!b)
        return;
    // Converting a full screen costs; skip it when nobody shows it, or when
    // the last one was less than a frame ago.
    const auto now = std::chrono::steady_clock::now();
    const bool due = m_frames->wanted && now - m_lastFrame >= std::chrono::microseconds(1'000'000 / std::max(1, m_fps));
    const spa_data &d = b->buffer->datas[0];
    if (due && d.data && m_width > 0 && m_height > 0 && d.chunk->size > 0) {
        const int stride = d.chunk->stride > 0 ? d.chunk->stride : int(m_width) * 4;
        if (size_t(d.chunk->offset) + size_t(stride) * m_height <= d.maxsize) {
            const cv::Mat src(int(m_height), int(m_width), CV_8UC4, static_cast<uchar *>(d.data) + d.chunk->offset, size_t(stride));
            // Scale first, at four bytes a pixel, then drop the alpha on the
            // much smaller picture.
            const cv::Size fit = layout::fitted(src.size(), m_size);
            cv::resize(src, m_fit, fit, 0, 0, cv::INTER_AREA);
            const bool rgb = m_format == SPA_VIDEO_FORMAT_RGBx || m_format == SPA_VIDEO_FORMAT_RGBA;
            cv::cvtColor(m_fit, m_bgr, rgb ? cv::COLOR_RGBA2BGR : cv::COLOR_BGRA2BGR);
            m_frames->put(m_bgr);
            m_lastFrame = now;
        }
    }
    pw_stream_queue_buffer(m_stream, b);
}

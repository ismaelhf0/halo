#include "pwcamera.h"

#include "effects.h"

#include <QDebug>

#include <opencv2/imgproc.hpp>

#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>
#include <spa/param/props.h>
#include <spa/pod/builder.h>
#include <spa/utils/result.h>

#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cstring>

namespace {

void ensurePipeWire() {
    static std::once_flag once;
    std::call_once(once, [] { pw_init(nullptr, nullptr); });
}

PipeWireCamera *self(void *data) { return static_cast<PipeWireCamera *>(data); }

const pw_stream_events kStreamEvents = [] {
    pw_stream_events e{};
    e.version = PW_VERSION_STREAM_EVENTS;
    e.state_changed = [](void *data, pw_stream_state, pw_stream_state state, const char *error) {
        self(data)->onStateChanged(int(state), error);
    };
    e.param_changed = [](void *data, uint32_t id, const spa_pod *param) { self(data)->onParamChanged(id, param); };
    e.process = [](void *data) { self(data)->onProcess(); };
    return e;
}();

const pw_registry_events kRegistryEvents = [] {
    pw_registry_events e{};
    e.version = PW_VERSION_REGISTRY_EVENTS;
    e.global = [](void *data, uint32_t id, uint32_t, const char *type, uint32_t, const spa_dict *props) {
        self(data)->onGlobal(id, type, props);
    };
    e.global_remove = [](void *data, uint32_t id) { self(data)->onGlobalRemoved(id); };
    return e;
}();

const pw_core_events kCoreEvents = [] {
    pw_core_events e{};
    e.version = PW_VERSION_CORE_EVENTS;
    e.error = [](void *data, uint32_t id, int, int res, const char *message) { self(data)->onCoreError(id, res, message); };
    return e;
}();

// The formats offered: YUYV at the engine's size and rate, which every
// PipeWire camera reader (libwebrtc in Discord, Chrome and Firefox; OBS;
// GStreamer) takes.
const spa_pod *formatParam(spa_pod_builder *b, cv::Size size, int fps) {
    spa_rectangle rect = SPA_RECTANGLE(uint32_t(size.width), uint32_t(size.height));
    spa_fraction rate = SPA_FRACTION(uint32_t(fps), 1);
    return static_cast<const spa_pod *>(spa_pod_builder_add_object(b,
        SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
        SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
        SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        SPA_FORMAT_VIDEO_format, SPA_POD_Id(SPA_VIDEO_FORMAT_YUY2),
        SPA_FORMAT_VIDEO_size, SPA_POD_Rectangle(&rect),
        SPA_FORMAT_VIDEO_framerate, SPA_POD_Fraction(&rate)));
}

QString nameFrom(const spa_dict *props) {
    for (const char *key : {PW_KEY_APP_NAME, PW_KEY_APP_PROCESS_BINARY, PW_KEY_NODE_DESCRIPTION, PW_KEY_NODE_NAME}) {
        const char *v = spa_dict_lookup(props, key);
        if (v && *v)
            return QString::fromUtf8(v);
    }
    return {};
}

// What people call the app: "Discord" rather than "discord" or
// "WEBRTC VideoCapture".
QString pretty(QString name) {
    const QString lower = name.toLower();
    for (const char *known : {"discord", "firefox", "chromium", "chrome", "obs", "zoom", "teams", "slack", "signal", "telegram", "halo"})
        if (lower.contains(QLatin1String(known))) {
            QString n = QString::fromLatin1(known);
            if (n == QLatin1String("obs"))
                return QStringLiteral("OBS");
            n[0] = n[0].toUpper();
            return n;
        }
    return name;
}

} // namespace

PipeWireCamera::PipeWireCamera(QString label, int fps, QString nodeName)
    : m_label(std::move(label)), m_nodeName(std::move(nodeName)), m_fps(fps) {
    m_event = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
}

PipeWireCamera::~PipeWireCamera() {
    close();
    if (m_event >= 0)
        ::close(m_event);
}

bool PipeWireCamera::open(cv::Size size, QString *state, QString *detail) {
    close();
    ensurePipeWire();
    m_size = size;
    m_broken = false;
    {
        std::lock_guard lock(m_graphLock);
        m_error.clear();
    }
    {
        std::lock_guard lock(m_frameLock);
        m_yuyv.assign(size_t(size.width) * size_t(size.height) * 2, 0);
        m_haveFrame = false;
    }

    auto fail = [&](const QString &why) {
        close();
        *state = QStringLiteral("waiting");
        *detail = why;
        std::lock_guard lock(m_graphLock);
        m_error = why;
        return false;
    };

    m_loop = pw_thread_loop_new("halo-pipewire", nullptr);
    if (!m_loop)
        return fail(QStringLiteral("PipeWire couldn't start a thread"));
    m_context = pw_context_new(pw_thread_loop_get_loop(m_loop),
                               pw_properties_new(PW_KEY_APP_NAME, "Halo", nullptr), 0);
    if (!m_context)
        return fail(QStringLiteral("PipeWire couldn't make a context"));
    if (pw_thread_loop_start(m_loop) < 0)
        return fail(QStringLiteral("PipeWire's thread didn't start"));

    pw_thread_loop_lock(m_loop);
    m_core = pw_context_connect(m_context, nullptr, 0);
    if (!m_core) {
        pw_thread_loop_unlock(m_loop);
        return fail(QStringLiteral("PipeWire isn't running"));
    }
    m_coreHook = new spa_hook{};
    pw_core_add_listener(m_core, m_coreHook, &kCoreEvents, this);
    m_registry = pw_core_get_registry(m_core, PW_VERSION_REGISTRY, 0);
    m_registryHook = new spa_hook{};
    pw_registry_add_listener(m_registry, m_registryHook, &kRegistryEvents, this);

    const QByteArray label = m_label.toUtf8(), node = m_nodeName.toUtf8();
    pw_properties *props = pw_properties_new(
        PW_KEY_MEDIA_CLASS, "Video/Source",
        PW_KEY_MEDIA_TYPE, "Video",
        PW_KEY_MEDIA_CATEGORY, "Capture",
        PW_KEY_MEDIA_ROLE, "Camera",
        PW_KEY_NODE_NAME, node.constData(),
        PW_KEY_NODE_DESCRIPTION, label.constData(),
        PW_KEY_NODE_NICK, label.constData(),
        PW_KEY_MEDIA_NAME, label.constData(),
        "node.virtual", "false",
        nullptr);
    m_stream = pw_stream_new(m_core, label.constData(), props);
    if (!m_stream) {
        pw_thread_loop_unlock(m_loop);
        return fail(QStringLiteral("PipeWire refused the camera node"));
    }
    m_streamHook = new spa_hook{};
    pw_stream_add_listener(m_stream, m_streamHook, &kStreamEvents, this);

    uint8_t buffer[1024];
    spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof buffer);
    const spa_pod *params[] = {formatParam(&b, size, m_fps)};
    const int res = pw_stream_connect(m_stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
                                      pw_stream_flags(PW_STREAM_FLAG_DRIVER | PW_STREAM_FLAG_MAP_BUFFERS),
                                      params, 1);
    pw_thread_loop_unlock(m_loop);
    if (res < 0)
        return fail(QStringLiteral("PipeWire refused the camera node: %1").arg(QString::fromUtf8(spa_strerror(res))));

    m_open = true;
    *state = QStringLiteral("ok");
    detail->clear();
    return true;
}

void PipeWireCamera::close() {
    m_open = false;
    m_streaming = false;
    if (m_loop)
        pw_thread_loop_stop(m_loop);
    // With the thread stopped nothing calls back while it's torn down.
    if (m_stream) {
        spa_hook_remove(m_streamHook);
        pw_stream_destroy(m_stream);
        m_stream = nullptr;
    }
    if (m_registry) {
        spa_hook_remove(m_registryHook);
        pw_proxy_destroy(reinterpret_cast<pw_proxy *>(m_registry));
        m_registry = nullptr;
    }
    if (m_core) {
        spa_hook_remove(m_coreHook);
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
    delete m_streamHook;
    delete m_registryHook;
    delete m_coreHook;
    m_streamHook = m_registryHook = m_coreHook = nullptr;
    m_nodeId = 0xffffffffu;
    {
        std::lock_guard lock(m_graphLock);
        m_links.clear();
        m_nodeNames.clear();
        m_nodeClients.clear();
        m_clientNames.clear();
    }
    notify();
}

bool PipeWireCamera::isOpen() const { return m_open && !m_broken; }

bool PipeWireCamera::write(const cv::Mat &bgr) {
    if (!isOpen())
        return false;
    {
        std::lock_guard lock(m_frameLock);
        effects::toYuyv(bgr, m_yuyv);
        m_haveFrame = true;
    }
    trigger();
    return true;
}

bool PipeWireCamera::writeAgain() {
    if (!isOpen())
        return false;
    trigger();
    return true;
}

void PipeWireCamera::trigger() {
    // Only while an app is linked: an idle node costs nothing.
    if (!m_streaming || !m_loop)
        return;
    pw_thread_loop_lock(m_loop);
    if (m_stream)
        pw_stream_trigger_process(m_stream);
    pw_thread_loop_unlock(m_loop);
}

QStringList PipeWireCamera::readers() {
    uint64_t drained;
    while (m_event >= 0 && ::read(m_event, &drained, sizeof drained) > 0) {
    }
    if (!isOpen())
        return {};
    QStringList names;
    std::lock_guard lock(m_graphLock);
    const uint32_t me = m_nodeId;
    for (const Link &link : std::as_const(m_links)) {
        if (link.from != me)
            continue;
        QString name = m_nodeNames.value(link.to);
        const QString client = m_clientNames.value(m_nodeClients.value(link.to));
        if (!client.isEmpty())
            name = client;
        name = pretty(name.isEmpty() ? QStringLiteral("an app") : name);
        if (!names.contains(name))
            names << name;
    }
    // Linked, but the registry hasn't named the link yet.
    if (names.isEmpty() && m_streaming)
        names << QStringLiteral("an app");
    return names;
}

void PipeWireCamera::waitForReaders(int ms) {
    pollfd p{m_event, POLLIN, 0};
    ::poll(&p, 1, ms);
}

QString PipeWireCamera::pipewireState() const {
    if (isOpen())
        return QStringLiteral("ok");
    std::lock_guard lock(m_graphLock);
    return m_error.isEmpty() ? QStringLiteral("waiting") : m_error;
}

void PipeWireCamera::notify() {
    if (m_event >= 0) {
        const uint64_t one = 1;
        [[maybe_unused]] const ssize_t n = ::write(m_event, &one, sizeof one);
    }
}

// --- PipeWire's thread ---------------------------------------------------

void PipeWireCamera::onStateChanged(int state, const char *error) {
    if (m_stream)
        m_nodeId = pw_stream_get_node_id(m_stream);
    m_streaming = state == PW_STREAM_STATE_STREAMING;
    if (state == PW_STREAM_STATE_ERROR) {
        std::lock_guard lock(m_graphLock);
        m_error = QString::fromUtf8(error ? error : "error");
        m_broken = true;
    }
    notify();
    // A reader that just linked gets the current picture at once.
    if (m_streaming && m_stream)
        pw_stream_trigger_process(m_stream);
}

void PipeWireCamera::onParamChanged(uint32_t id, const spa_pod *param) {
    if (id != SPA_PARAM_Format || !param)
        return;
    spa_video_info_raw info{};
    if (spa_format_video_raw_parse(param, &info) < 0)
        return;
    const int stride = int(info.size.width) * 2;
    const int size = stride * int(info.size.height);
    uint8_t buffer[1024];
    spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof buffer);
    const spa_pod *params[] = {
        static_cast<const spa_pod *>(spa_pod_builder_add_object(&b,
            SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
            SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(4, 2, 8),
            SPA_PARAM_BUFFERS_blocks, SPA_POD_Int(1),
            SPA_PARAM_BUFFERS_size, SPA_POD_Int(size),
            SPA_PARAM_BUFFERS_stride, SPA_POD_Int(stride),
            SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int(1 << SPA_DATA_MemPtr))),
        static_cast<const spa_pod *>(spa_pod_builder_add_object(&b,
            SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta,
            SPA_PARAM_META_type, SPA_POD_Id(SPA_META_Header),
            SPA_PARAM_META_size, SPA_POD_Int(sizeof(spa_meta_header)))),
    };
    pw_stream_update_params(m_stream, params, 2);
}

void PipeWireCamera::onProcess() {
    pw_buffer *b = pw_stream_dequeue_buffer(m_stream);
    if (!b)
        return;
    spa_buffer *buf = b->buffer;
    spa_data &d = buf->datas[0];
    if (d.data) {
        const uint32_t stride = uint32_t(m_size.width) * 2;
        uint32_t size = 0;
        {
            std::lock_guard lock(m_frameLock);
            size = uint32_t(std::min<size_t>(d.maxsize, m_yuyv.size()));
            std::memcpy(d.data, m_yuyv.data(), size);
        }
        d.chunk->offset = 0;
        d.chunk->size = size;
        d.chunk->stride = int32_t(stride);
        if (auto *h = static_cast<spa_meta_header *>(spa_buffer_find_meta_data(buf, SPA_META_Header, sizeof(spa_meta_header)))) {
            h->pts = pw_stream_get_nsec(m_stream);
            h->flags = 0;
            h->seq = 0;
            h->dts_offset = 0;
        }
    }
    pw_stream_queue_buffer(m_stream, b);
}

void PipeWireCamera::onGlobal(uint32_t id, const char *type, const spa_dict *props) {
    if (!props)
        return;
    bool changed = false;
    {
        std::lock_guard lock(m_graphLock);
        if (std::strcmp(type, PW_TYPE_INTERFACE_Link) == 0) {
            const char *out = spa_dict_lookup(props, PW_KEY_LINK_OUTPUT_NODE);
            const char *in = spa_dict_lookup(props, PW_KEY_LINK_INPUT_NODE);
            if (out && in) {
                m_links.insert(id, Link{uint32_t(std::strtoul(out, nullptr, 10)), uint32_t(std::strtoul(in, nullptr, 10))});
                changed = true;
            }
        } else if (std::strcmp(type, PW_TYPE_INTERFACE_Node) == 0) {
            m_nodeNames.insert(id, nameFrom(props));
            if (const char *client = spa_dict_lookup(props, PW_KEY_CLIENT_ID))
                m_nodeClients.insert(id, uint32_t(std::strtoul(client, nullptr, 10)));
        } else if (std::strcmp(type, PW_TYPE_INTERFACE_Client) == 0) {
            m_clientNames.insert(id, nameFrom(props));
        }
    }
    if (changed)
        notify();
}

void PipeWireCamera::onGlobalRemoved(uint32_t id) {
    bool changed;
    {
        std::lock_guard lock(m_graphLock);
        changed = m_links.remove(id) > 0;
        m_nodeNames.remove(id);
        m_nodeClients.remove(id);
        m_clientNames.remove(id);
    }
    if (changed)
        notify();
}

void PipeWireCamera::onCoreError(uint32_t id, int res, const char *message) {
    // The connection itself broke (PipeWire restarted): the engine opens a
    // fresh one on its next try.
    if (id == PW_ID_CORE && res == -EPIPE) {
        {
            std::lock_guard lock(m_graphLock);
            m_error = QString::fromUtf8(message ? message : "PipeWire went away");
        }
        m_broken = true;
        m_streaming = false;
        notify();
    }
}

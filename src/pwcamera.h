#pragma once

#include "io.h"

#include <QHash>
#include <QString>

#include <atomic>
#include <mutex>
#include <vector>

struct pw_thread_loop;
struct pw_context;
struct pw_core;
struct pw_registry;
struct pw_stream;
struct spa_hook;

// Halo's camera as a PipeWire node: a "Video/Source" with the Camera role,
// which is what Discord, Firefox and Chrome list through PipeWire and the
// camera portal. It needs no kernel driver and no root, and it exists as
// long as the engine runs, whatever order things started in.
//
// The engine drives it: every write() pushes one frame through the graph.
// Readers are the apps linked to the node, named from PipeWire's registry,
// and an eventfd wakes the engine the moment one links or leaves.
class PipeWireCamera : public FrameSink {
public:
    // `nodeName` is PipeWire's id for the node ("halo-camera"); `label` is
    // what apps list ("Halo Camera").
    PipeWireCamera(QString label, int fps, QString nodeName = QStringLiteral("halo-camera"));
    ~PipeWireCamera() override;

    bool open(cv::Size size, QString *state, QString *detail) override;
    void close() override;
    bool isOpen() const override;
    QString device() const override { return {}; }
    bool write(const cv::Mat &bgr) override;
    bool writeAgain() override;
    QStringList readers() override;
    void waitForReaders(int ms) override;
    int readersFd() const override { return m_event; }
    QString pipewireState() const override;

    // The callbacks PipeWire calls on its own thread.
    void onStateChanged(int state, const char *error);
    void onParamChanged(uint32_t id, const struct spa_pod *param);
    void onProcess();
    void onGlobal(uint32_t id, const char *type, const struct spa_dict *props);
    void onGlobalRemoved(uint32_t id);
    void onCoreError(uint32_t id, int res, const char *message);

private:
    void notify();
    void trigger();

    QString m_label, m_nodeName;
    cv::Size m_size;
    int m_fps = 30;
    int m_event = -1;

    pw_thread_loop *m_loop = nullptr;
    pw_context *m_context = nullptr;
    pw_core *m_core = nullptr;
    pw_registry *m_registry = nullptr;
    pw_stream *m_stream = nullptr;
    spa_hook *m_coreHook = nullptr, *m_registryHook = nullptr, *m_streamHook = nullptr;

    std::atomic<bool> m_open{false}, m_broken{false}, m_streaming{false};
    std::atomic<uint32_t> m_nodeId{0xffffffffu};

    // The newest frame as YUYV, copied into PipeWire's buffer when the graph
    // asks for one.
    mutable std::mutex m_frameLock;
    std::vector<uchar> m_yuyv;
    bool m_haveFrame = false;

    // What the registry has told us, to name the apps linked to our node.
    mutable std::mutex m_graphLock;
    struct Link { uint32_t from = 0, to = 0; };
    QHash<uint32_t, Link> m_links;
    QHash<uint32_t, QString> m_nodeNames;    // node id -> app name
    QHash<uint32_t, uint32_t> m_nodeClients; // node id -> client id
    QHash<uint32_t, QString> m_clientNames;  // client id -> app name
    QString m_error;
};

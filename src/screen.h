#pragma once

#include <QString>

#include <opencv2/core.hpp>

#include <atomic>
#include <chrono>
#include <mutex>

struct pw_thread_loop;
struct pw_context;
struct pw_core;
struct pw_stream;
struct spa_hook;

// The newest picture of the shared screen, handed from whatever reads it
// (the portal's PipeWire stream, or a test) to the engine's output loop.
struct ScreenFrames {
    std::mutex lock;
    cv::Mat frame;  // BGR, fitted inside the engine's frame size
    long seq = 0;
    // A stream is running. A still screen sends no new frames, so this,
    // not the age of the last frame, says whether the screen is there.
    bool live = false;
    // Whether the engine shows it; frames aren't converted otherwise.
    std::atomic<bool> wanted{false};

    void put(const cv::Mat &bgr) {
        std::lock_guard l(lock);
        bgr.copyTo(frame);
        ++seq;
    }
    void setLive(bool on) {
        std::lock_guard l(lock);
        live = on;
        if (!on)
            frame.release();
    }
};

// Reads a screen-cast stream from the portal: a PipeWire remote opened by
// file descriptor, and the node id the portal gave. Frames are converted at
// most `fps` times a second, and only while someone wants them.
class ScreenFeed {
public:
    ScreenFeed(ScreenFrames *frames, cv::Size size, int fps) : m_frames(frames), m_size(size), m_fps(fps) {}
    ~ScreenFeed() { close(); }

    // Takes ownership of `fd`. False, with a reason, when PipeWire refuses.
    bool open(int fd, uint32_t node, QString *error);
    void close();
    bool isOpen() const { return m_loop != nullptr; }
    // Set from PipeWire's thread when the stream ends or fails.
    bool ended() const { return m_ended; }

    // PipeWire's callbacks.
    void onState(int state, const char *error);
    void onParam(uint32_t id, const struct spa_pod *param);
    void onProcess();

private:
    ScreenFrames *m_frames;
    cv::Size m_size;
    int m_fps;

    pw_thread_loop *m_loop = nullptr;
    pw_context *m_context = nullptr;
    pw_core *m_core = nullptr;
    pw_stream *m_stream = nullptr;
    spa_hook *m_hook = nullptr;

    std::atomic<bool> m_ended{false};
    uint32_t m_format = 0, m_width = 0, m_height = 0;
    std::chrono::steady_clock::time_point m_lastFrame{};
    cv::Mat m_bgr, m_fit;
};

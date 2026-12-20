#pragma once

// A camera that can stall or be busy, a virtual camera that counts what it
// is sent, and a model that can be slow, throw, or see nobody: the engine's
// parts for tests, with no hardware.

#include "engine.h"

#include <atomic>
#include <mutex>
#include <thread>

using namespace std::chrono_literals;

namespace fakes {

const cv::Size kSize(320, 240);

class FakeCamera : public FrameSource {
public:
    // Blink: bright, dark, bright...; Flat: a still, even grey (60).
    enum Mode { Deliver, Stall, Busy, Missing, Blink, Flat };
    std::atomic<int> mode{Deliver};
    std::atomic<int> opens{0};
    std::atomic<bool> open_{false};
    std::atomic<long> served{0};

    std::atomic<int> fps{0};  // the rate it was last opened at

    bool open(cv::Size, int rate, QString *error) override {
        ++opens;
        fps = rate;
        if (mode == Busy) { *error = QStringLiteral("busy"); return false; }
        if (mode == Missing) { *error = QStringLiteral("missing"); return false; }
        open_ = true;
        return true;
    }
    void close() override { open_ = false; }
    bool isOpen() const override { return open_; }
    QString device() const override { return QStringLiteral("/dev/fake-camera"); }
    Grab grab(cv::Mat &bgr, int timeoutMs) override {
        if (mode == Stall) {
            std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMs));
            return Grab::Timeout;
        }
        std::this_thread::sleep_for(33ms);
        if (mode == Flat) {
            bgr.create(kSize, CV_8UC3);
            bgr.setTo(cv::Scalar::all(60));
            ++served;
            return Grab::Frame;
        }
        if (mode == Blink) {
            bgr.create(kSize, CV_8UC3);
            bgr.setTo(cv::Scalar::all(served % 2 == 0 ? 220 : 40));
            ++served;
            return Grab::Frame;
        }
        // A bright frame with a dark square "person" in the middle, so a
        // blur visibly changes it.
        bgr.create(kSize, CV_8UC3);
        bgr.setTo(cv::Scalar(200, 200, 200));
        for (int y = 0; y < kSize.height; y += 8)
            bgr.row(y).setTo(cv::Scalar(0, 0, 0));
        ++served;
        return Grab::Frame;
    }
};

class FakeSink : public FrameSink {
public:
    std::atomic<bool> available{true};
    std::atomic<bool> open_{false};
    std::atomic<long> writes{0};
    std::atomic<long> repeats{0};
    std::mutex lock;
    QStringList readerList;
    cv::Mat last;

    bool open(cv::Size, QString *state, QString *detail) override {
        if (!available) { *state = QStringLiteral("missing"); *detail = QStringLiteral("not there"); return false; }
        open_ = true;
        return true;
    }
    void close() override { open_ = false; }
    bool isOpen() const override { return open_; }
    QString device() const override { return QStringLiteral("/dev/fake-loopback"); }
    bool write(const cv::Mat &bgr) override {
        std::lock_guard g(lock);
        bgr.copyTo(last);
        ++writes;
        return true;
    }
    bool writeAgain() override { ++repeats; return true; }
    QStringList readers() override { std::lock_guard g(lock); return readerList; }
    void waitForReaders(int ms) override { std::this_thread::sleep_for(std::chrono::milliseconds(std::min(ms, 50))); }

    void setReaders(const QStringList &r) { std::lock_guard g(lock); readerList = r; }
    long total() const { return writes + repeats; }
    cv::Mat lastFrame() { std::lock_guard g(lock); return last.clone(); }
};

class FakeMasker : public Masker {
public:
    std::atomic<bool> throws{false};
    std::atomic<int> delayMs{0};
    std::atomic<int> runs{0};
    std::atomic<bool> nobody{false};  // the person left the picture
    std::atomic<bool> brightIsPerson{false};  // for Blink: you're the bright frames
    std::atomic<bool> jitter{false};  // the edge jumps 3 columns every other run
    bool loaded() const override { return true; }
    cv::Mat run(const cv::Mat &frame) override {
        ++runs;
        if (delayMs)
            std::this_thread::sleep_for(std::chrono::milliseconds(int(delayMs)));
        if (throws)
            throw std::runtime_error("fake model failure");
        if (brightIsPerson)
            return cv::Mat(48, 64, CV_32F, cv::Scalar(cv::mean(frame)[0] > 128 ? 1.0f : 0.0f));
        // The person is the middle third.
        cv::Mat p(48, 64, CV_32F, cv::Scalar(0.0f));
        if (!nobody)
            p(jitter && runs % 2 ? cv::Rect(18, 0, 25, 48) : cv::Rect(21, 0, 22, 48)).setTo(1.0f);
        return p;
    }
};

struct Rig {
    FakeCamera *camera;
    FakeSink *sink;
    FakeMasker *masker;
    std::unique_ptr<Engine> engine;
};

inline Rig makeRig(Settings settings = {}, bool safeMode = false, bool withMasker = true) {
    settings.width = kSize.width;
    settings.height = kSize.height;
    Engine::Parts parts;
    auto camera = std::make_unique<FakeCamera>();
    auto sink = std::make_unique<FakeSink>();
    auto masker = std::make_unique<FakeMasker>();
    Rig rig{camera.get(), sink.get(), withMasker ? masker.get() : nullptr, nullptr};
    parts.source = std::move(camera);
    parts.sink = std::move(sink);
    if (withMasker)
        parts.masker = std::move(masker);
    Engine::Timing timing;
    timing.lingerMs = 300;
    timing.cameraRetryMs = 100;
    timing.outputRetryMs = 100;
    timing.standbyMs = 100;
    timing.stallMs = 600;
    timing.awayMs = 400;
    rig.engine = std::make_unique<Engine>(std::move(parts), settings, safeMode, timing);
    return rig;
}

}  // namespace fakes

#pragma once

#include <QString>
#include <QStringList>

#include <opencv2/core.hpp>

// The engine's three dependencies, as interfaces, so the tests can run the
// real engine on a camera that stalls, a model that throws, and a virtual
// camera nobody reads, with no hardware.

// Where frames come from: the real camera.
class FrameSource {
public:
    enum class Grab { Frame, Timeout, Lost };

    virtual ~FrameSource() = default;
    // Starts streaming at `size` (or the nearest the camera offers, cropped
    // to it). On failure `error` is "missing", "busy" or a sentence.
    virtual bool open(cv::Size size, int fps, QString *error) = 0;
    virtual void close() = 0;
    virtual bool isOpen() const = 0;
    // The device it opened last, for the status line.
    virtual QString device() const { return {}; }
    // Waits at most `timeoutMs` for the next frame and writes it, BGR at the
    // size asked for, into `bgr`. Lost means the camera went away and must be
    // opened again.
    virtual Grab grab(cv::Mat &bgr, int timeoutMs) = 0;
};

// Where frames go: the virtual camera, and who is reading it.
class FrameSink {
public:
    virtual ~FrameSink() = default;
    // On failure `state` is "missing", "denied" or "failed", with `detail`.
    virtual bool open(cv::Size size, QString *state, QString *detail) = 0;
    virtual void close() = 0;
    virtual bool isOpen() const = 0;
    virtual QString device() const { return {}; }
    virtual bool write(const cv::Mat &bgr) = 0;
    // Writes the last frame again without converting it: used to keep the
    // device alive in standby, and when nothing new has happened.
    virtual bool writeAgain() = 0;
    // The apps reading the virtual camera now, by display name. Cheap: it
    // rescans only after the device was opened or closed.
    virtual QStringList readers() = 0;
    // Sleeps until an app opens or closes the virtual camera, or `ms` pass.
    virtual void waitForReaders(int ms) = 0;

    // Open, and everything it writes to is open. A sink made of several
    // outputs can be open (writing to some) but not complete; the engine
    // keeps trying to open the rest.
    virtual bool complete() const { return isOpen(); }
    // A file descriptor that becomes readable when the readers may have
    // changed, for waiting on several sinks at once; -1 for none.
    virtual int readersFd() const { return -1; }
    // Whether readers() wants to be asked again soon even without an event
    // (it is letting a burst of opens settle).
    virtual bool rescanPending() const { return false; }
    // How the PipeWire camera is doing, for sinks that have one: "ok",
    // "waiting" (no PipeWire yet) or why it failed. Empty for none.
    virtual QString pipewireState() const { return {}; }
};

// Finds the person in a frame.
class Masker {
public:
    virtual ~Masker() = default;
    virtual bool loaded() const = 0;
    // The person probability, CV_32F 0..1, at any size. May throw.
    virtual cv::Mat run(const cv::Mat &bgr) = 0;
};

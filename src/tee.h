#pragma once

#include "io.h"

#include <memory>
#include <vector>

// Writes every frame to several outputs at once: the PipeWire camera, which
// apps that use PipeWire (Discord, Firefox, Chrome) see, and the v4l2loopback
// device, which apps that open /dev/video* directly see. Either works alone:
// one missing never stops the other.
class TeeSink : public FrameSink {
public:
    // The first output that has a device path is the one the window's
    // preview reads: the loopback.
    explicit TeeSink(std::vector<std::unique_ptr<FrameSink>> outputs) : m_outputs(std::move(outputs)) {}

    // Opens the outputs that aren't open, leaving the open ones alone.
    // True when at least one is open. `state` and `detail` describe the
    // outputs that failed.
    bool open(cv::Size size, QString *state, QString *detail) override;
    void close() override;
    bool isOpen() const override;
    bool complete() const override;
    QString device() const override;
    bool write(const cv::Mat &bgr) override;
    bool writeAgain() override;
    // Everyone reading any output, once each.
    QStringList readers() override;
    // Waits on every output's events together.
    void waitForReaders(int ms) override;
    QString pipewireState() const override;

private:
    std::vector<std::unique_ptr<FrameSink>> m_outputs;
};

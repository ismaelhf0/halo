#pragma once

#include "io.h"

#include <opencv2/core.hpp>
#include <opencv2/dnn.hpp>

#include <string>
#include <vector>

// Finds the person in a frame with MediaPipe's selfie segmentation, the
// landscape model (Google, Apache-2.0): 250 KB, made for video calls, and
// fed a 256x144 picture, the shape of a webcam frame. About 3 ms a frame on
// one CPU core, so it can run on every frame.
class Segmenter : public Masker {
public:
    // The model's bytes (TFLite); the app carries them compiled in. Returns
    // false with `error` set when OpenCV can't read them.
    bool load(const std::vector<uchar> &model, std::string *error = nullptr);
    bool loaded() const override { return !m_net.empty(); }

    // The person probability (CV_32F, 0..1) at the model's resolution.
    cv::Mat run(const cv::Mat &bgr) override;

private:
    cv::dnn::Net m_net;
    cv::Mat m_small;
};

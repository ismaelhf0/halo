#pragma once

#include "io.h"

#include <opencv2/core.hpp>
#include <opencv2/dnn.hpp>

#include <string>
#include <vector>

// Finds the person in a frame with PP-HumanSeg (OpenCV Zoo, Apache-2.0), a
// 6 MB model that works on a 192x192 image: small enough to run on one CPU
// core at webcam rates.
class Segmenter : public Masker {
public:
    // The model's bytes; the app carries them compiled in. Returns false with
    // `error` set when OpenCV can't read them.
    bool load(const std::vector<uchar> &model, std::string *error = nullptr);
    bool loaded() const override { return !m_net.empty(); }

    // The person probability (CV_32F, 0..1) at the model's resolution.
    cv::Mat run(const cv::Mat &bgr) override;

private:
    cv::dnn::Net m_net;
};

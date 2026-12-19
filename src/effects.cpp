#include "effects.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>

namespace effects {

cv::Mat coverFit(const cv::Mat &image, cv::Size size) {
    const double aspect = double(size.width) / size.height;
    int width = image.cols, height = image.rows;
    if (double(width) / height > aspect)
        width = std::max(1, int(height * aspect));
    else
        height = std::max(1, int(width / aspect));
    const cv::Rect crop((image.cols - width) / 2, (image.rows - height) / 2, width, height);
    cv::Mat out;
    cv::resize(image(crop), out, size, 0, 0, width > size.width ? cv::INTER_AREA : cv::INTER_LINEAR);
    return out;
}

cv::Mat shapeMask(const cv::Mat &probability, cv::Size size, bool solid, float threshold) {
    // Map threshold ± ramp to 0..1: everything above the ramp is fully the
    // person, so the model's uncertainty inside a face never turns into
    // see-through skin.
    const float ramp = solid ? 0.1f : 0.25f;
    cv::Mat ramped = (probability - (threshold - ramp)) * (0.5f / ramp);
    cv::min(cv::max(ramped, 0.0f), 1.0f, ramped);

    cv::Mat mask;
    cv::resize(ramped, mask, size, 0, 0, cv::INTER_LINEAR);
    if (solid) {
        cv::erode(mask, mask, cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(7, 7)));
        cv::GaussianBlur(mask, mask, cv::Size(0, 0), 2.0);
    } else {
        cv::GaussianBlur(mask, mask, cv::Size(0, 0), 3.0);
    }
    return mask;
}

void blurBackground(const cv::Mat &frame, int strength, cv::Mat &out) {
    strength = std::clamp(strength, 1, 100);
    const int kernel = strength * 2 + 1;
    cv::Mat small;
    cv::resize(frame, small, cv::Size(), 0.25, 0.25, cv::INTER_AREA);
    cv::GaussianBlur(small, small, cv::Size(kernel, kernel), 0);
    cv::resize(small, out, frame.size(), 0, 0, cv::INTER_LINEAR);
}

void composite(const cv::Mat &frame, const cv::Mat &background, const cv::Mat &mask, cv::Mat &out) {
    CV_Assert(frame.size() == background.size() && frame.size() == mask.size());
    cv::Mat inverse;
    cv::subtract(1.0f, mask, inverse);
    // blendLinear works on 8-bit images directly, so there is no float copy
    // of either frame.
    cv::blendLinear(frame, background, mask, inverse, out);
}

void toYuyv(const cv::Mat &bgr, std::vector<uint8_t> &out) {
    CV_Assert(bgr.type() == CV_8UC3 && bgr.cols % 2 == 0);
    static const auto tables = [] {
        std::array<std::array<uint8_t, 256>, 2> t{};
        for (int i = 0; i < 256; ++i) {
            t[0][i] = uint8_t(16 + (i * 219 + 127) / 255);   // luma: 0..255 -> 16..235
            t[1][i] = uint8_t(128 + ((i - 128) * 224) / 255);  // chroma: 0..255 -> 16..240
        }
        return t;
    }();
    const auto &luma = tables[0];
    const auto &chroma = tables[1];

    cv::Mat yuv;
    cv::cvtColor(bgr, yuv, cv::COLOR_BGR2YUV);
    out.resize(size_t(bgr.cols) * bgr.rows * 2);
    uint8_t *o = out.data();
    for (int y = 0; y < yuv.rows; ++y) {
        const uint8_t *p = yuv.ptr<uint8_t>(y);
        for (int x = 0; x < yuv.cols; x += 2, p += 6, o += 4) {
            o[0] = luma[p[0]];
            o[1] = chroma[(p[1] + p[4] + 1) >> 1];
            o[2] = luma[p[3]];
            o[3] = chroma[(p[2] + p[5] + 1) >> 1];
        }
    }
}

}  // namespace effects

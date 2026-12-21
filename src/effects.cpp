#include "effects.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <cmath>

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

cv::Mat guidedFilter(const cv::Mat &guide, const cv::Mat &p, int radius, float eps) {
    const cv::Size k(2 * radius + 1, 2 * radius + 1);
    auto box = [&](const cv::Mat &m) {
        cv::Mat out;
        cv::boxFilter(m, out, CV_32F, k, cv::Point(-1, -1), true, cv::BORDER_REFLECT);
        return out;
    };
    const cv::Mat meanI = box(guide), meanP = box(p);
    const cv::Mat varI = box(guide.mul(guide)) - meanI.mul(meanI);
    const cv::Mat covIP = box(guide.mul(p)) - meanI.mul(meanP);
    cv::Mat a = covIP / (varI + eps);
    cv::Mat b = meanP - a.mul(meanI);
    return box(a).mul(guide) + box(b);
}

cv::Mat shapeMask(const cv::Mat &probability, cv::Size size, bool solid, float threshold, const cv::Mat &guide, float tightness) {
    tightness = std::clamp(tightness, -0.5f, 0.5f);
    // A tighter cut asks the model to be surer before it counts as you.
    threshold = std::clamp(threshold + tightness * 0.4f, 0.2f, 0.8f);
    // Map threshold ± ramp to 0..1: everything above the ramp is fully the
    // person, so the model's uncertainty inside a face never turns into
    // see-through skin.
    const float ramp = solid ? 0.1f : 0.25f;
    cv::Mat ramped = (probability - (threshold - ramp)) * (0.5f / ramp);
    cv::min(cv::max(ramped, 0.0f), 1.0f, ramped);

    cv::Mat mask;
    if (guide.empty() || guide.size() != size) {
        cv::resize(ramped, mask, size, 0, 0, cv::INTER_LINEAR);
        if (solid) {
            cv::erode(mask, mask, cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(7, 7)));
            cv::GaussianBlur(mask, mask, cv::Size(0, 0), 2.0);
        } else {
            cv::GaussianBlur(mask, mask, cv::Size(0, 0), 3.0);
        }
        return mask;
    }

    // At half size: the edge detail that matters survives, at a quarter of
    // the cost.
    const cv::Size half(std::max(2, size.width / 2), std::max(2, size.height / 2));
    cv::Mat rough, gray, guideHalf;
    cv::resize(ramped, rough, half, 0, 0, cv::INTER_LINEAR);
    // A slightly soft start, so the model's blocky steps don't print.
    cv::GaussianBlur(rough, rough, cv::Size(0, 0), 1.5);
    cv::resize(guide, guideHalf, half, 0, 0, cv::INTER_AREA);
    cv::cvtColor(guideHalf, gray, cv::COLOR_BGR2GRAY);
    gray.convertTo(gray, CV_32F, 1.0 / 255);
    const int radius = std::max(3, half.height / 45);
    cv::Mat refined = guidedFilter(gray, rough, radius, solid ? 2e-3f : 4e-3f);
    if (solid) {
        // Picture mode: a firmer edge pulled in a touch, so no rim of the
        // real room shows against the picture.
        refined = (refined - 0.2f) * (1.0f / 0.65f);
    }
    // And the edge itself moves across its soft band.
    if (tightness != 0)
        refined = refined - tightness * 0.5f;
    cv::min(cv::max(refined, 0.0f), 1.0f, refined);
    cv::resize(refined, mask, size, 0, 0, cv::INTER_LINEAR);
    return mask;
}

cv::Mat softLight(const cv::Mat &background) {
    cv::Mat soft;
    cv::resize(background, soft, cv::Size(), 0.25, 0.25, cv::INTER_AREA);
    cv::GaussianBlur(soft, soft, cv::Size(0, 0), 3);
    cv::resize(soft, soft, background.size(), 0, 0, cv::INTER_LINEAR);
    return soft;
}

void lightWrapSoft(cv::Mat &out, const cv::Mat &soft, const cv::Mat &mask, float strength) {
    CV_Assert(out.size() == soft.size() && out.size() == mask.size());
    // Strongest just inside the edge, where the mask is part way: 4m(1-m)
    // peaks at the middle of the edge and is 0 inside and outside.
    cv::Mat band;
    cv::multiply(mask, 1.0f - mask, band, 4.0 * strength);
    cv::Mat keep;
    cv::subtract(1.0f, band, keep);
    cv::blendLinear(soft, out, band, keep, out);
}

void lightWrap(cv::Mat &out, const cv::Mat &background, const cv::Mat &mask, float strength) {
    CV_Assert(out.size() == background.size());
    lightWrapSoft(out, softLight(background), mask, strength);
}

void StudioLight::apply(cv::Mat &bgr, const cv::Mat &mask, int strength) {
    strength = std::clamp(strength, 0, 100);
    if (strength == 0 || bgr.empty() || mask.size() != bgr.size())
        return;
    if (strength != m_strength) {
        // Gamma below 1 opens the shadows of a face lit from one side or
        // from behind; the gain is the light. Highlights stay below white.
        const float k = strength / 100.0f;
        const float gamma = 1.0f / (1.0f + 0.45f * k);
        const float gain = 1.0f + 0.10f * k;
        m_lut.create(1, 256, CV_8U);
        for (int i = 0; i < 256; ++i)
            m_lut.at<uchar>(0, i) = cv::saturate_cast<uchar>(std::min(250.0f, 255.0f * std::pow(i / 255.0f, gamma) * gain));
        m_strength = strength;
    }
    cv::LUT(bgr, m_lut, m_lifted);
    cv::subtract(1.0f, mask, m_inverse);
    cv::blendLinear(m_lifted, bgr, mask, m_inverse, bgr);
}

void tune(cv::Mat &bgr, const Tuning &t, float gain) {
    if (bgr.empty() || (t.neutral() && std::abs(gain - 1.0f) < 0.002f))
        return;
    // Warmth, shadows, contrast, brightness and the anti-flicker gain are
    // all one table per channel: one pass over the picture.
    const float w = t.warmth / 100.0f;
    const float channelGain[3] = {1.0f - 0.14f * w, 1.0f + 0.02f * w, 1.0f + 0.12f * w};  // B, G, R
    const float lift = 1.0f / (1.0f + t.shadows / 100.0f * 0.7f);  // gamma below 1 lifts the dark
    const float contrast = t.contrast >= 0 ? 1.0f + t.contrast / 100.0f : 1.0f + t.contrast / 200.0f;
    const float offset = t.brightness * 0.6f;
    cv::Mat lut(1, 256, CV_8UC3);
    for (int i = 0; i < 256; ++i)
        for (int c = 0; c < 3; ++c) {
            float v = i * channelGain[c] * gain;
            v = 255.0f * std::pow(std::clamp(v / 255.0f, 0.0f, 1.0f), lift);
            v = (v - 128.0f) * contrast + 128.0f + offset;
            lut.at<cv::Vec3b>(0, i)[c] = cv::saturate_cast<uchar>(v);
        }
    cv::LUT(bgr, lut, bgr);

    if (t.saturation) {
        // Towards or away from its own grey.
        cv::Mat gray, gray3;
        cv::cvtColor(bgr, gray, cv::COLOR_BGR2GRAY);
        cv::cvtColor(gray, gray3, cv::COLOR_GRAY2BGR);
        const double s = 1.0 + t.saturation / 100.0;
        cv::addWeighted(bgr, s, gray3, 1.0 - s, 0, bgr);
    }
    if (t.sharpness > 0) {
        cv::Mat soft;
        cv::GaussianBlur(bgr, soft, cv::Size(0, 0), 1.4);
        const double k = t.sharpness / 100.0 * 1.2;
        cv::addWeighted(bgr, 1.0 + k, soft, -k, 0, bgr);
    }
}

float meanLuma(const cv::Mat &bgr, bool centre) {
    cv::Mat tiny;
    const cv::Mat area = centre ? bgr(cv::Rect(bgr.cols / 4, bgr.rows / 4, bgr.cols / 2, bgr.rows / 2)) : bgr;
    cv::resize(area, tiny, cv::Size(32, 18), 0, 0, cv::INTER_AREA);
    const cv::Scalar m = cv::mean(tiny);
    return float(0.114 * m[0] + 0.587 * m[1] + 0.299 * m[2]);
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

void Denoiser::apply(cv::Mat &bgr, int strength) {
    if (strength <= 0 || bgr.empty()) {
        m_last.release();
        return;
    }
    if (m_last.size() != bgr.size() || m_last.type() != bgr.type()) {
        bgr.copyTo(m_last);
        return;
    }
    // How much each pixel changed, at half size and slightly blurred, so
    // grain itself doesn't read as motion.
    const cv::Size half(bgr.cols / 2, bgr.rows / 2);
    cv::Mat small, lastSmall;
    cv::resize(bgr, small, half, 0, 0, cv::INTER_AREA);
    cv::resize(m_last, lastSmall, half, 0, 0, cv::INTER_AREA);
    cv::cvtColor(small, m_gray, cv::COLOR_BGR2GRAY);
    cv::cvtColor(lastSmall, m_lastGray, cv::COLOR_BGR2GRAY);
    cv::absdiff(m_gray, m_lastGray, m_diff);
    cv::GaussianBlur(m_diff, m_diff, cv::Size(5, 5), 0);
    // Weight of the past: up to 0.8 where still, none past ~6% change.
    const float most = 0.8f * strength / 100.0f;
    m_diff.convertTo(m_weight, CV_32F, -most / 16.0, most);
    cv::max(m_weight, 0.0f, m_weight);
    cv::resize(m_weight, m_weight, bgr.size(), 0, 0, cv::INTER_LINEAR);
    cv::Mat now;
    cv::subtract(1.0f, m_weight, now);
    cv::blendLinear(m_last, bgr, m_weight, now, bgr);
    bgr.copyTo(m_last);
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

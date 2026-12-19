#pragma once

#include <opencv2/core.hpp>

#include <cstdint>
#include <vector>

// The image steps of the pipeline, as plain functions on OpenCV matrices so
// each one can be tested on its own and measured on its own.
namespace effects {

// Scales and center-crops an image so it exactly fills `size`, like CSS
// object-fit: cover. Used for the camera frame and for background pictures.
cv::Mat coverFit(const cv::Mat &image, cv::Size size);

// Turns the model's person probability (CV_32F, 0..1, any size) into the
// blend mask at `size`. A blurred background forgives a soft edge, so blur
// mode ramps gently; a picture shows any leftover rim of the real room, so
// picture mode keeps the person solid and pulls the edge in a few pixels.
cv::Mat shapeMask(const cv::Mat &probability, cv::Size size, bool solid, float threshold = 0.5f);

// A strong blur that stays cheap: it runs at a quarter of the resolution and
// is scaled back up. `strength` is 1..100.
void blurBackground(const cv::Mat &frame, int strength, cv::Mat &out);

// out = frame where the mask is 1, background where it is 0, blended between.
void composite(const cv::Mat &frame, const cv::Mat &background, const cv::Mat &mask, cv::Mat &out);

// BGR to packed YUYV in BT.601 limited range, the format and range apps read
// webcams in. OpenCV's own BGR2YUV is full range, which apps would show with
// crushed blacks and oversaturated skin.
void toYuyv(const cv::Mat &bgr, std::vector<uint8_t> &out);

}  // namespace effects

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
//
// With `guide` (the camera frame the mask is for), the edge is then snapped
// to the frame's own edges with a guided filter: hair, ears and shoulders
// follow the picture rather than the model's 192-pixel guess.
//
// `tightness` (-0.5..0.5) moves the edge: positive pulls it in, negative
// lets it out.
cv::Mat shapeMask(const cv::Mat &probability, cv::Size size, bool solid, float threshold = 0.5f, const cv::Mat &guide = cv::Mat(),
                  float tightness = 0);

// He's guided filter: `p` smoothed everywhere except across the edges of
// `guide` (both CV_32F, one channel, the same size). `radius` in pixels;
// `eps` how strong an edge must be to be kept.
cv::Mat guidedFilter(const cv::Mat &guide, const cv::Mat &p, int radius, float eps);

// A little of the background's light over the person's edge, so the cutout
// sits in the scene instead of looking pasted on. In place on `out`.
void lightWrap(cv::Mat &out, const cv::Mat &background, const cv::Mat &mask, float strength = 0.35f);
// The same, with the background's light already worked out by
// softLight(): for a background that stays the same from frame to frame.
// Studio Light's lift on the person: shadows opened and a touch of light
// added, through `mask`, at 0..100. In place on `bgr`. Its table is kept
// between frames.
class StudioLight {
public:
    void apply(cv::Mat &bgr, const cv::Mat &mask, int strength);

private:
    cv::Mat m_lut, m_lifted, m_inverse;
    int m_strength = -1;
};

void lightWrapSoft(cv::Mat &out, const cv::Mat &soft, const cv::Mat &mask, float strength);
cv::Mat softLight(const cv::Mat &background);

// How the picture is tuned, for a camera with no controls of its own. Each
// is -100..100 with 0 for unchanged, except sharpness and shadows, 0..100.
struct Tuning {
    int brightness = 0, contrast = 0, saturation = 0, warmth = 0, sharpness = 0, shadows = 0;
    bool neutral() const { return !brightness && !contrast && !saturation && !warmth && !sharpness && !shadows; }
};
// Applies `tuning`, times an overall `gain` (the anti-flicker's), in place.
void tune(cv::Mat &bgr, const Tuning &tuning, float gain = 1.0f);
// The picture's average brightness, 0..255, from a tiny copy: cheap enough
// for every frame. With `centre`, only the middle half, where you are.
float meanLuma(const cv::Mat &bgr, bool centre = false);

// Smooths grain over time: each pixel leans on its last value where it
// barely changed, and not where something moved, so still areas calm down
// and motion stays sharp.
class Denoiser {
public:
    // `strength` 0..100; 0 passes frames through and forgets the last.
    void apply(cv::Mat &bgr, int strength);
    void reset() { m_last.release(); }

private:
    cv::Mat m_last, m_weight, m_gray, m_lastGray, m_diff;
};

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

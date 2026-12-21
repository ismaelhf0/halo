#pragma once

#include <opencv2/core.hpp>

// Center Stage: the camera follows you. From the person mask, where the
// frame should be cropped to keep your head and shoulders in the middle,
// and how that crop moves there without drifting or jittering.
namespace framing {

// Where to crop a frame of `frame` size so the person in `probability`
// (the model's 0..1 mask, any size) is framed head and shoulders, with
// room above the head. The full frame when nobody is there. Never zooms
// in more than `maxZoom`, and keeps the frame's aspect.
cv::Rect2f target(const cv::Mat &probability, cv::Size frame, float maxZoom = 2.0f);

// The crop on its way to the target: it starts moving only once the target
// is clearly somewhere else (a nod or a lean doesn't pan the picture), and
// eases there over about half a second.
class Follower {
public:
    // `dt` in seconds. Returns the crop to use now.
    cv::Rect2f step(const cv::Rect2f &target, cv::Size frame, double dt);
    bool moving() const { return m_moving; }
    void reset() { m_current = {}; m_goal = {}; m_moving = false; }

private:
    cv::Rect2f m_current, m_goal;
    bool m_moving = false;
};

// Draws `crop` of `in` over the whole of `out`, at `in`'s size, with
// sub-pixel placement so a slow pan glides instead of stepping.
void apply(const cv::Mat &in, const cv::Rect2f &crop, cv::Mat &out);

}  // namespace framing

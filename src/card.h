#pragma once

#include <QString>

#include <opencv2/core.hpp>

// The still picture the virtual camera shows when the camera can't deliver:
// the last frame, blurred and dimmed so it is clearly paused, with a short
// line saying why. With no last frame it is a plain dark card. Drawn once
// per reason, never per frame.
namespace card {

cv::Mat render(cv::Size size, const cv::Mat &lastFrame, const QString &title, const QString &detail = QString());

}  // namespace card

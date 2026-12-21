#pragma once

#include "overlay.h"

#include <QString>

#include <opencv2/core.hpp>

// How a shared screen and the camera share the picture. Pure functions on
// frames, so every layout is tested without a screen or a camera.
//
// Each layout is a Geometry: where the camera goes and how round it is,
// where the screen goes, and how visible each one is. Moving from one
// layout to another (or the bubble to another corner) is a mix of two
// geometries, drawn frame by frame, so every change glides.
namespace layout {

enum class Kind {
    Camera,  // the camera alone: no screen
    Screen,  // the screen alone; the camera stays off
    Bubble,  // the screen, with you in a round bubble in a corner
    Side,    // the screen beside a column of you
    Stage,   // the screen as a panel between you and the background
};

QString name(Kind kind);
Kind fromName(const QString &name, bool *ok = nullptr);
// Whether the layout shows the camera at all.
bool usesCamera(Kind kind);

// The bubble's diameter as a percentage of the frame height.
enum BubbleSize { Small = 22, Medium = 30, Large = 40 };
QString bubbleSizeName(int percent);
int bubbleSizeFromName(const QString &name);  // 0 if unknown

// Scales `screen` to fit inside `area` keeping its shape: the size it
// would take.
cv::Size fitted(cv::Size screen, cv::Size area);

struct Geometry {
    cv::Rect2f camera;      // where the camera is drawn, cropped to fill it
    float round = 0;        // 0: square corners; 1: fully round (a circle in a square)
    float cameraAlpha = 1;
    cv::Rect2f screen;      // the area the screen is fitted into
    float screenAlpha = 0;
    // 1: the screen sits behind you, drawn into the background (Stage);
    // 0: over the camera, as every other layout.
    float behind = 0;

    bool operator==(const Geometry &) const = default;
};

// For Stage, `bubbleCorner`'s side (left or right) is the panel's.
Geometry geometry(Kind kind, overlay::Corner bubbleCorner, int bubblePercent, cv::Size size);
// `t` from 0 (a) to 1 (b).
Geometry mix(const Geometry &a, const Geometry &b, float t);
// Slow at both ends, for motion that reads as smooth: 0..1 to 0..1.
float ease(float t);

// The screen as a floating panel on `background`, in place: fitted into
// `area`, with rounded corners and a soft shadow under it, at `alpha`.
// Stage draws it before you are composited over the background. `version`
// names the screen frame (its sequence number), so an unchanged one isn't
// scaled again; -1 for always.
void drawPanel(cv::Mat &background, const cv::Mat &screen, const cv::Rect2f &area, float alpha, qint64 version = -1);

// Draws `g` into `out` (resized to `size`). An empty `screen` or `camera`
// is left out.
void draw(const Geometry &g, const cv::Mat &screen, const cv::Mat &camera, cv::Size size, cv::Mat &out);

// The settled picture for `kind`. `camera` is the composed camera frame
// (effects applied), or empty when the layout doesn't use it or there is
// none yet: the space it would take is then left to the screen. With no
// screen, the camera fills the picture.
void compose(Kind kind, const cv::Mat &screen, const cv::Mat &camera, overlay::Corner bubbleCorner, int bubblePercent,
             cv::Size size, cv::Mat &out);

}  // namespace layout

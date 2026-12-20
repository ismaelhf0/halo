#include "layout.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>

namespace layout {

namespace {

// The space around a letterboxed screen: dark, but not black, so it reads
// as a frame rather than a broken picture.
const cv::Scalar kBackdrop(28, 24, 22);

// Draws `src` scaled to fit `area` (a rectangle of `dst`), centred.
void fitInto(const cv::Mat &src, cv::Mat &dst, const cv::Rect &area) {
    const cv::Size s = fitted(src.size(), area.size());
    if (s.width < 1 || s.height < 1)
        return;
    const cv::Rect r(area.x + (area.width - s.width) / 2, area.y + (area.height - s.height) / 2, s.width, s.height);
    cv::Mat roi = dst(r);
    cv::resize(src, roi, s, 0, 0, s.width < src.cols ? cv::INTER_AREA : cv::INTER_LINEAR);
}

// The middle of `src` with the shape of `shape`, as large as it fits.
cv::Mat centreCrop(const cv::Mat &src, cv::Size shape) {
    const double want = double(shape.width) / shape.height;
    int w = src.cols, h = src.rows;
    if (double(w) / h > want)
        w = std::max(1, int(h * want));
    else
        h = std::max(1, int(w / want));
    return src(cv::Rect((src.cols - w) / 2, (src.rows - h) / 2, w, h));
}

// A rounded-rectangle alpha mask, anti-aliased, cached by size and radius:
// a gliding bubble asks for a new one each frame, a settled one doesn't.
const cv::Mat &roundMask(cv::Size size, int radius) {
    thread_local cv::Size cachedSize;
    thread_local int cachedRadius = -1;
    thread_local cv::Mat cached;
    if (size != cachedSize || radius != cachedRadius) {
        cached.create(size, CV_8U);
        if (radius < 1) {
            cached.setTo(255);
        } else {
            cached.setTo(0);
            const int w = size.width, h = size.height;
            cv::rectangle(cached, cv::Rect(radius, 0, std::max(0, w - 2 * radius), h), cv::Scalar(255), cv::FILLED);
            cv::rectangle(cached, cv::Rect(0, radius, w, std::max(0, h - 2 * radius)), cv::Scalar(255), cv::FILLED);
            // Centres and radius at 1/16 pixel, so a shrinking bubble stays smooth.
            const int shift = 4, one = 1 << shift;
            const int r = int(std::lround((radius - 0.5) * one));
            for (const cv::Point2f c : {cv::Point2f(radius, radius), cv::Point2f(w - radius, radius),
                                        cv::Point2f(radius, h - radius), cv::Point2f(w - radius, h - radius)})
                cv::circle(cached, cv::Point(int(std::lround((c.x - 0.5f) * one)), int(std::lround((c.y - 0.5f) * one))), r,
                           cv::Scalar(255), cv::FILLED, cv::LINE_AA, shift);
        }
        cachedSize = size;
        cachedRadius = radius;
    }
    return cached;
}

cv::Rect pixels(const cv::Rect2f &r, cv::Size frame) {
    const cv::Rect rounded(int(std::lround(r.x)), int(std::lround(r.y)), int(std::lround(r.width)), int(std::lround(r.height)));
    return rounded & cv::Rect(0, 0, frame.width, frame.height);
}

cv::Rect2f bubbleRect(overlay::Corner corner, int percent, cv::Size size) {
    const int d = std::clamp(size.height * percent / 100, 32, size.height - 8);
    const int margin = std::max(8, size.height / 30);
    const bool left = corner == overlay::Corner::TopLeft || corner == overlay::Corner::BottomLeft;
    const bool top = corner == overlay::Corner::TopLeft || corner == overlay::Corner::TopRight;
    return cv::Rect2f(left ? margin : size.width - margin - d, top ? margin : size.height - margin - d, d, d);
}

}  // namespace

QString name(Kind kind) {
    switch (kind) {
    case Kind::Camera: return QStringLiteral("camera");
    case Kind::Screen: return QStringLiteral("screen");
    case Kind::Bubble: return QStringLiteral("bubble");
    case Kind::Side: return QStringLiteral("side");
    }
    return QStringLiteral("camera");
}

Kind fromName(const QString &name, bool *ok) {
    const QString n = name.trimmed().toLower();
    if (ok)
        *ok = true;
    if (n == QLatin1String("screen"))
        return Kind::Screen;
    if (n == QLatin1String("bubble") || n == QLatin1String("screen+me"))
        return Kind::Bubble;
    if (n == QLatin1String("side") || n == QLatin1String("side-by-side"))
        return Kind::Side;
    if (ok)
        *ok = n == QLatin1String("camera");
    return Kind::Camera;
}

bool usesCamera(Kind kind) { return kind != Kind::Screen; }

QString bubbleSizeName(int percent) {
    if (percent <= Small)
        return QStringLiteral("small");
    if (percent >= Large)
        return QStringLiteral("large");
    return QStringLiteral("medium");
}

int bubbleSizeFromName(const QString &name) {
    const QString n = name.trimmed().toLower();
    if (n == QLatin1String("small") || n == QLatin1String("s"))
        return Small;
    if (n == QLatin1String("medium") || n == QLatin1String("m"))
        return Medium;
    if (n == QLatin1String("large") || n == QLatin1String("l"))
        return Large;
    return 0;
}

cv::Size fitted(cv::Size screen, cv::Size area) {
    if (screen.width < 1 || screen.height < 1 || area.width < 1 || area.height < 1)
        return {0, 0};
    const double scale = std::min(double(area.width) / screen.width, double(area.height) / screen.height);
    return {std::max(1, int(screen.width * scale)), std::max(1, int(screen.height * scale))};
}

float ease(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t < 0.5f ? 4 * t * t * t : 1 - std::pow(-2 * t + 2, 3.0f) / 2;
}

Geometry geometry(Kind kind, overlay::Corner bubbleCorner, int bubblePercent, cv::Size size) {
    const cv::Rect2f full(0, 0, size.width, size.height);
    Geometry g;
    switch (kind) {
    case Kind::Camera:
        g.camera = full;
        g.screen = full;
        g.screenAlpha = 0;
        break;
    case Kind::Bubble:
        g.camera = bubbleRect(bubbleCorner, bubblePercent, size);
        g.round = 1;
        g.screen = full;
        g.screenAlpha = 1;
        break;
    case Kind::Side: {
        // You in a column on the right, a little over a third of the width;
        // the screen fills what's left.
        const int column = size.width * 36 / 100;
        const int gap = std::max(4, size.width / 160);
        g.camera = cv::Rect2f(size.width - column, 0, column, size.height);
        g.screen = cv::Rect2f(0, 0, size.width - column - gap, size.height);
        g.screenAlpha = 1;
        break;
    }
    case Kind::Screen: {
        // No camera: it shrinks away into the bubble's corner.
        const cv::Rect2f b = bubbleRect(bubbleCorner, bubblePercent, size);
        g.camera = cv::Rect2f(b.x + b.width * 0.3f, b.y + b.height * 0.3f, b.width * 0.4f, b.height * 0.4f);
        g.round = 1;
        g.cameraAlpha = 0;
        g.screen = full;
        g.screenAlpha = 1;
        break;
    }
    }
    return g;
}

Geometry mix(const Geometry &a, const Geometry &b, float t) {
    auto lerp = [t](float x, float y) { return x + (y - x) * t; };
    auto rect = [&](const cv::Rect2f &x, const cv::Rect2f &y) {
        return cv::Rect2f(lerp(x.x, y.x), lerp(x.y, y.y), lerp(x.width, y.width), lerp(x.height, y.height));
    };
    Geometry g;
    g.camera = rect(a.camera, b.camera);
    g.round = lerp(a.round, b.round);
    g.cameraAlpha = lerp(a.cameraAlpha, b.cameraAlpha);
    g.screen = rect(a.screen, b.screen);
    g.screenAlpha = lerp(a.screenAlpha, b.screenAlpha);
    return g;
}

void draw(const Geometry &g, const cv::Mat &screen, const cv::Mat &camera, cv::Size size, cv::Mat &out) {
    out.create(size, CV_8UC3);
    const bool showScreen = !screen.empty() && g.screenAlpha > 0.004f;
    const bool showCamera = !camera.empty() && g.cameraAlpha > 0.004f;
    const cv::Rect cam = pixels(g.camera, size);

    // The camera filling the frame, square and solid: a plain copy.
    if (showCamera && g.cameraAlpha >= 0.996f && g.round < 0.004f && cam == cv::Rect(0, 0, size.width, size.height)) {
        if (camera.size() == size)
            camera.copyTo(out);
        else
            cv::resize(centreCrop(camera, size), out, size, 0, 0, cv::INTER_AREA);
        return;
    }

    out.setTo(kBackdrop);
    if (showScreen) {
        const cv::Rect area = pixels(g.screen, size);
        if (g.screenAlpha >= 0.996f) {
            fitInto(screen, out, area);
        } else if (!area.empty()) {
            cv::Mat layer(size, CV_8UC3, kBackdrop);
            fitInto(screen, layer, area);
            cv::addWeighted(layer(area), g.screenAlpha, out(area), 1.0 - g.screenAlpha, 0, out(area));
        }
    }
    if (!showCamera || cam.width < 2 || cam.height < 2)
        return;

    cv::Mat face;
    cv::resize(centreCrop(camera, cam.size()), face, cam.size(), 0, 0, cam.width < camera.cols ? cv::INTER_AREA : cv::INTER_LINEAR);
    cv::Mat roi = out(cam);
    const int radius = int(std::lround(g.round * std::min(cam.width, cam.height) / 2.0));
    if (radius < 1 && g.cameraAlpha >= 0.996f) {
        face.copyTo(roi);
    } else {
        cv::Mat front, back;
        roundMask(cam.size(), radius).convertTo(front, CV_32F, g.cameraAlpha / 255.0);
        back = 1.0f - front;
        cv::blendLinear(face, roi, front, back, roi);
    }
    // A thin light ring keeps a round bubble apart from whatever is behind it.
    if (g.round > 0.9f && g.cameraAlpha > 0.6f && std::abs(cam.width - cam.height) <= 2) {
        const int d = std::min(cam.width, cam.height);
        cv::circle(out, {cam.x + cam.width / 2, cam.y + cam.height / 2}, d / 2 - 1, cv::Scalar(240, 240, 240),
                   std::max(2, d / 80), cv::LINE_AA);
    }
}

void compose(Kind kind, const cv::Mat &screen, const cv::Mat &camera, overlay::Corner bubbleCorner, int bubblePercent,
             cv::Size size, cv::Mat &out) {
    if (screen.empty())
        kind = Kind::Camera;
    else if (camera.empty() && kind != Kind::Camera)
        kind = Kind::Screen;
    if (kind == Kind::Camera && camera.empty()) {
        out.create(size, CV_8UC3);
        out.setTo(kBackdrop);
        return;
    }
    draw(geometry(kind, bubbleCorner, bubblePercent, size), screen, camera, size, out);
}

}  // namespace layout

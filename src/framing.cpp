#include "framing.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>

namespace framing {

namespace {

cv::Rect2f full(cv::Size frame) { return {0.0f, 0.0f, float(frame.width), float(frame.height)}; }

// Keeps the crop's aspect and puts it back inside the frame.
cv::Rect2f fit(cv::Rect2f r, cv::Size frame) {
    const float aspect = float(frame.width) / float(frame.height);
    r.width = std::clamp(r.width, 1.0f, float(frame.width));
    r.height = r.width / aspect;
    if (r.height > frame.height) {
        r.height = float(frame.height);
        r.width = r.height * aspect;
    }
    r.x = std::clamp(r.x, 0.0f, float(frame.width) - r.width);
    r.y = std::clamp(r.y, 0.0f, float(frame.height) - r.height);
    return r;
}

}  // namespace

cv::Rect2f target(const cv::Mat &probability, cv::Size frame, float maxZoom) {
    if (probability.empty() || frame.width <= 0 || frame.height <= 0)
        return full(frame);
    cv::Mat person = probability > 0.5f;
    // Nobody, or too little of someone to frame: the whole picture.
    if (cv::countNonZero(person) < int(person.total() / 50))
        return full(frame);

    // The top of the head: the first row with a real stretch of person,
    // so a stray speck above never counts.
    const int minRun = std::max(2, person.cols / 40);
    int top = -1;
    for (int y = 0; y < person.rows && top < 0; ++y)
        if (cv::countNonZero(person.row(y)) >= minRun)
            top = y;
    if (top < 0)
        return full(frame);

    // The head and shoulders: the band from the top of the head down a
    // third of the picture. Its centre is where you are, its width how big.
    const int bandEnd = std::min(person.rows, top + std::max(4, person.rows / 3));
    const cv::Mat band = person.rowRange(top, bandEnd);
    // Its centre, and the shoulder width: the widest row in it.
    double sumX = 0;
    long count = 0;
    int widest = 0;
    for (int y = 0; y < band.rows; ++y) {
        const uchar *row = band.ptr<uchar>(y);
        int first = -1, last = -1;
        for (int x = 0; x < band.cols; ++x)
            if (row[x]) {
                if (first < 0)
                    first = x;
                last = x;
                sumX += x;
                ++count;
            }
        if (first >= 0)
            widest = std::max(widest, last - first + 1);
    }
    if (count == 0)
        return full(frame);
    const float sx = float(frame.width) / float(person.cols);
    const float sy = float(frame.height) / float(person.rows);
    const float centreX = float(sumX / double(count) + 0.5) * sx;
    const float shoulders = float(widest) * sx;

    cv::Rect2f r;
    r.width = std::clamp(shoulders * 2.6f, float(frame.width) / std::max(1.0f, maxZoom), float(frame.width));
    r.height = r.width * float(frame.height) / float(frame.width);
    r.x = centreX - r.width / 2;
    // Room above the head: an eighth of the crop.
    r.y = float(top) * sy - r.height / 8;
    return fit(r, frame);
}

cv::Rect2f Follower::step(const cv::Rect2f &target, cv::Size frame, double dt) {
    const cv::Rect2f t = fit(target, frame);
    if (m_current.width <= 0) {
        m_current = m_goal = t;
        m_moving = false;
        return m_current;
    }
    // A new goal only when the target has clearly moved: more than a
    // twelfth of the frame, or a tenth bigger or smaller.
    const float dx = std::abs((t.x + t.width / 2) - (m_goal.x + m_goal.width / 2));
    const float dy = std::abs((t.y + t.height / 2) - (m_goal.y + m_goal.height / 2));
    const float dz = std::abs(t.width - m_goal.width) / m_goal.width;
    if (dx > frame.width / 12.0f || dy > frame.height / 12.0f || dz > 0.10f)
        m_goal = t;
    const float k = float(1.0 - std::exp(-std::max(0.0, dt) / 0.18));
    m_current.x += (m_goal.x - m_current.x) * k;
    m_current.y += (m_goal.y - m_current.y) * k;
    m_current.width += (m_goal.width - m_current.width) * k;
    m_current = fit(m_current, frame);
    // Close enough to stop: under a tenth of a pixel of the output.
    const float left = std::max({std::abs(m_goal.x - m_current.x), std::abs(m_goal.y - m_current.y),
                                 std::abs(m_goal.width - m_current.width)});
    m_moving = left > 0.1f;
    if (!m_moving)
        m_current = m_goal;
    return m_current;
}

void apply(const cv::Mat &in, const cv::Rect2f &crop, cv::Mat &out) {
    if (crop.width >= in.cols - 0.5f && crop.height >= in.rows - 0.5f) {
        if (out.data != in.data)
            in.copyTo(out);
        return;
    }
    const double scale = double(in.cols) / crop.width;
    const cv::Matx23d m(scale, 0, -crop.x * scale, 0, scale, -crop.y * scale);
    cv::Mat result;
    cv::warpAffine(in, result, m, in.size(), cv::INTER_LINEAR, cv::BORDER_REPLICATE);
    out = result;
}

}  // namespace framing

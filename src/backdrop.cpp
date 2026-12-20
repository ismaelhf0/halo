#include "backdrop.h"

#include "effects.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

#include <chrono>
#include <cmath>

namespace backdrop {

namespace {

// Drawn at a quarter of the size and scaled up: soft light needs no detail,
// and it is sixteen times less work.
cv::Mat gradient(cv::Size size, cv::Scalar top, cv::Scalar bottom) {
    cv::Mat img(size, CV_32FC3);
    for (int y = 0; y < size.height; ++y) {
        const double t = double(y) / std::max(1, size.height - 1);
        img.row(y).setTo(top * (1 - t) + bottom * t);
    }
    return img;
}

// A soft glow: brighter towards `centre`, fading out over `radius`.
void glow(cv::Mat &img, cv::Point2f centre, float radius, cv::Scalar colour, float strength) {
    for (int y = 0; y < img.rows; ++y) {
        auto *p = img.ptr<cv::Vec3f>(y);
        for (int x = 0; x < img.cols; ++x) {
            const float d = std::hypot(x - centre.x, y - centre.y) / radius;
            const float k = strength * std::max(0.0f, 1.0f - d * d);
            if (k > 0)
                for (int c = 0; c < 3; ++c)
                    p[x][c] += float(colour[c]) * k;
        }
    }
}

// Out-of-focus lights: discs added on top, then blurred.
void bokeh(cv::Mat &img, cv::RNG &rng, int count, const std::vector<cv::Scalar> &colours, float minR, float maxR, float alpha) {
    cv::Mat lights(img.size(), CV_32FC3, cv::Scalar::all(0));
    for (int i = 0; i < count; ++i) {
        const cv::Point centre(rng.uniform(0, img.cols), rng.uniform(0, img.rows));
        const int r = std::max(1, int(rng.uniform(minR, maxR) * img.rows));
        cv::circle(lights, centre, r, colours[size_t(i) % colours.size()] * rng.uniform(0.4, 1.0) * alpha, cv::FILLED, cv::LINE_AA);
    }
    cv::GaussianBlur(lights, lights, {0, 0}, img.rows / 90.0 + 0.8);
    img += lights;
}

cv::Mat finish(const cv::Mat &small, cv::Size size, int seed) {
    cv::Mat big, out;
    cv::resize(small, big, size, 0, 0, cv::INTER_CUBIC);
    cv::GaussianBlur(big, big, {0, 0}, size.height / 360.0 + 0.5);
    // A little grain, so smooth gradients don't band in the call's video.
    cv::Mat grain(size, CV_32FC3);
    cv::RNG rng(seed);
    rng.fill(grain, cv::RNG::NORMAL, 0, 1.6);
    big += grain;
    big.convertTo(out, CV_8UC3);
    return out;
}

}  // namespace

QString folder() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/halo/backgrounds");
}

bool isVideo(const QString &path) {
    static const QStringList kinds{"mp4", "webm", "mov", "mkv", "m4v", "avi", "gif"};
    return kinds.contains(QFileInfo(path).suffix().toLower());
}

QString thumbPath(const QString &path) {
    return path + QStringLiteral(".thumb.jpg");
}

cv::Mat firstFrame(const QString &path) {
    cv::Mat frame;
    if (!isVideo(path))
        frame = cv::imread(path.toStdString(), cv::IMREAD_COLOR);
    if (frame.empty()) {
        cv::VideoCapture video(path.toStdString(), cv::CAP_FFMPEG);
        if (video.isOpened())
            video.read(frame);
    }
    return frame;
}

bool writeThumb(const cv::Mat &frame, const QString &path) {
    if (frame.empty())
        return false;
    return cv::imwrite(path.toStdString(), effects::coverFit(frame, {320, 180}), {cv::IMWRITE_JPEG_QUALITY, 85});
}

cv::Mat starter(int index, cv::Size size) {
    const cv::Size s(std::max(16, size.width / 4), std::max(9, size.height / 4));
    cv::RNG rng(1000 + index);
    cv::Mat img;
    const float w = float(s.width), h = float(s.height);
    switch (index) {
    case 0:  // Dusk: violet into a warm horizon, lights over it.
        img = gradient(s, {92, 36, 58}, {70, 120, 236});
        glow(img, {w * 0.7f, h * 1.05f}, h * 0.9f, {60, 150, 255}, 0.55f);
        bokeh(img, rng, 26, {{90, 170, 255}, {170, 120, 255}, {120, 200, 255}}, 0.02f, 0.09f, 0.45f);
        break;
    case 1:  // Ocean: deep teal, light from above.
        img = gradient(s, {150, 120, 30}, {70, 40, 12});
        glow(img, {w * 0.35f, -h * 0.1f}, h * 1.1f, {230, 220, 140}, 0.5f);
        bokeh(img, rng, 18, {{255, 230, 160}, {220, 200, 120}}, 0.01f, 0.05f, 0.35f);
        break;
    case 2:  // Studio: a lit grey backdrop, darker at the edges.
        img = gradient(s, {62, 62, 66}, {38, 38, 42});
        glow(img, {w * 0.5f, h * 0.45f}, w * 0.6f, {120, 122, 128}, 0.9f);
        break;
    case 3:  // Forest: green shade with sun through the leaves.
        img = gradient(s, {70, 120, 50}, {22, 55, 25});
        glow(img, {w * 0.8f, h * 0.15f}, h * 0.9f, {120, 230, 220}, 0.45f);
        bokeh(img, rng, 34, {{140, 240, 220}, {90, 200, 150}, {160, 250, 255}}, 0.015f, 0.08f, 0.4f);
        break;
    default:  // Night city: dark blue with a crowd of warm lights.
        img = gradient(s, {48, 22, 14}, {70, 38, 24});
        bokeh(img, rng, 90, {{80, 170, 255}, {150, 210, 255}, {255, 190, 120}, {120, 120, 255}}, 0.008f, 0.04f, 0.6f);
        glow(img, {w * 0.5f, h * 1.1f}, h * 0.8f, {60, 110, 200}, 0.35f);
        break;
    }
    return finish(img, size, 77 + index);
}

cv::Mat drift(int i, int count, cv::Size size) {
    const cv::Size s(std::max(16, size.width / 4), std::max(9, size.height / 4));
    cv::Mat img = gradient(s, {84, 30, 40}, {60, 50, 20});
    cv::RNG rng(4242);
    const double phase = 2 * CV_PI * i / std::max(1, count);
    cv::Mat lights(s, CV_32FC3, cv::Scalar::all(0));
    const std::vector<cv::Scalar> colours{{255, 140, 160}, {255, 200, 120}, {180, 120, 255}, {140, 230, 255}};
    for (int k = 0; k < 16; ++k) {
        // Each light circles its own spot once per loop (or twice), so the
        // last frame runs straight into the first.
        const cv::Point2f home(rng.uniform(0.f, float(s.width)), rng.uniform(0.f, float(s.height)));
        const float orbit = rng.uniform(0.06f, 0.22f) * s.height;
        const double turns = rng.uniform(0, 2) + 1, start = rng.uniform(0.0, 2 * CV_PI);
        const cv::Point centre(int(home.x + orbit * std::cos(phase * turns + start)), int(home.y + orbit * std::sin(phase * turns + start)));
        const int r = std::max(2, int(rng.uniform(0.05f, 0.16f) * s.height));
        // Breathing: brighter and dimmer, also once per loop.
        const double level = 0.35 + 0.25 * std::sin(phase + k);
        cv::circle(lights, centre, r, colours[size_t(k) % colours.size()] * level, cv::FILLED, cv::LINE_AA);
    }
    cv::GaussianBlur(lights, lights, {0, 0}, s.height / 40.0 + 1);
    img += lights;
    return finish(img, size, 5);
}

QStringList makeStarters(const QString &dir, cv::Size size) {
    QDir().mkpath(dir);
    QStringList paths;
    for (int i = 0; i < 5; ++i) {
        const QString path = dir + QStringLiteral("/starter-%1.jpg").arg(i + 1);
        const cv::Mat img = starter(i, size);
        const bool ok = cv::imwrite(path.toStdString(), img, {cv::IMWRITE_JPEG_QUALITY, 92}) && writeThumb(img, thumbPath(path));
        paths << (ok ? path : QString());
    }
    // The loop: eight seconds at 24 frames a second.
    const QString path = dir + QStringLiteral("/starter-6-drift.mp4");
    const int count = 8 * 24;
    cv::VideoWriter writer;
    for (const int fourcc : {cv::VideoWriter::fourcc('a', 'v', 'c', '1'), cv::VideoWriter::fourcc('m', 'p', '4', 'v')})
        if (writer.open(path.toStdString(), cv::CAP_FFMPEG, fourcc, 24, size))
            break;
    bool ok = writer.isOpened();
    for (int i = 0; ok && i < count; ++i)
        writer.write(drift(i, count, size));
    writer.release();
    ok = ok && writeThumb(drift(0, count, size), thumbPath(path));
    paths << (ok ? path : QString());
    return paths;
}

}  // namespace backdrop

Backdrop::~Backdrop() {
    stopVideo();
}

bool Backdrop::open(const QString &path) {
    stopVideo();
    m_path = path;
    m_still.release();
    {
        std::lock_guard lock(m_lock);
        m_frame.release();
        ++m_seq;
    }
    if (path.isEmpty())
        return true;
    if (!backdrop::isVideo(path)) {
        const cv::Mat image = cv::imread(path.toStdString(), cv::IMREAD_COLOR);
        if (image.empty())
            return false;
        m_still = effects::coverFit(image, m_size);
        return true;
    }
    // Checked here, so a broken file is told at once, not on its thread.
    const cv::Mat first = backdrop::firstFrame(path);
    if (first.empty())
        return false;
    {
        std::lock_guard lock(m_lock);
        m_frame = effects::coverFit(first, m_size);
        ++m_seq;
    }
    m_running = true;
    m_video = std::thread([this, file = path.toStdString()] { videoLoop(file); });
    return true;
}

void Backdrop::setActive(bool active) {
    if (m_active.exchange(active) != active)
        m_wake.notify_all();
}

bool Backdrop::latest(cv::Mat &out, long *seq) {
    if (!m_still.empty()) {
        out = m_still;
        *seq = 0;
        return true;
    }
    std::lock_guard lock(m_lock);
    if (m_frame.empty())
        return false;
    if (*seq != m_seq) {
        m_frame.copyTo(out);
        *seq = m_seq;
    }
    return true;
}

void Backdrop::stopVideo() {
    if (!m_video.joinable())
        return;
    m_running = false;
    m_wake.notify_all();
    m_video.join();
}

void Backdrop::videoLoop(std::string path) {
    using Clock = std::chrono::steady_clock;
    cv::VideoCapture video(path, cv::CAP_FFMPEG);
    double fps = video.get(cv::CAP_PROP_FPS);
    if (!(fps >= 1 && fps <= 120))
        fps = 30;
    const auto period = std::chrono::microseconds(int64_t(1'000'000 / fps));
    cv::Mat raw, fitted;
    auto next = Clock::now();
    int failures = 0;

    while (m_running) {
        if (!m_active) {
            std::unique_lock lock(m_lock);
            m_wake.wait(lock, [&] { return !m_running || m_active; });
            next = Clock::now();
            continue;
        }
        if (!video.isOpened() || !video.read(raw) || raw.empty()) {
            // The end: back to the start. Seeking can fail on some files,
            // so opening again is the fallback.
            if (!(video.isOpened() && video.set(cv::CAP_PROP_POS_FRAMES, 0) && video.read(raw) && !raw.empty())) {
                video.open(path, cv::CAP_FFMPEG);
                if (!video.read(raw) || raw.empty()) {
                    if (++failures > 3) {
                        // Unreadable now: keep the last frame, check again slowly.
                        std::unique_lock lock(m_lock);
                        m_wake.wait_for(lock, std::chrono::seconds(2), [&] { return !m_running.load(); });
                    }
                    continue;
                }
            }
        }
        failures = 0;
        fitted = effects::coverFit(raw, m_size);
        {
            std::lock_guard lock(m_lock);
            std::swap(m_frame, fitted);
            ++m_seq;
        }
        next += period;
        if (next < Clock::now())
            next = Clock::now();
        std::this_thread::sleep_until(next);
    }
}

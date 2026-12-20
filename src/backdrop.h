#pragma once

#include <QString>
#include <QStringList>

#include <opencv2/core.hpp>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

// What goes behind you with the "picture" effect: a still picture or a
// video loop, from one of six slots the window shows as tiles.
namespace backdrop {

constexpr int kSlots = 6;

// Where added backgrounds are copied to, so moving the original never
// breaks a slot: ~/.local/share/halo/backgrounds.
QString folder();
// By file name: mp4, webm, mov, mkv, m4v, avi or gif.
bool isVideo(const QString &path);
// The tile's picture beside a background: "<path>.thumb.jpg".
QString thumbPath(const QString &path);

// Reads the first frame, for checking a file and for its thumbnail. Empty
// when it can't be read as a picture or a video.
cv::Mat firstFrame(const QString &path);
// Writes the thumbnail of `frame` (16:9, 320 wide).
bool writeThumb(const cv::Mat &frame, const QString &path);

// The starter set, drawn by code so nothing is downloaded: five stills and
// one slow-drifting light loop. Writes them (and their thumbnails) into
// `dir` and returns their paths, slot by slot; an empty path for any that
// couldn't be written. The loop takes a few seconds to render.
QStringList makeStarters(const QString &dir, cv::Size size);
// One starter still, 0..4, for tests and for makeStarters.
cv::Mat starter(int index, cv::Size size);
// Frame `i` of `count` of the drifting loop: the last runs into the first.
cv::Mat drift(int i, int count, cv::Size size);

}  // namespace backdrop

// The background the engine shows: a picture, held as is, or a video loop
// decoded on its own thread at the video's own speed and scaled to the
// frame once, so the output loop only copies the newest frame.
class Backdrop {
public:
    explicit Backdrop(cv::Size size) : m_size(size) {}
    ~Backdrop();

    // Opens `path` (empty: none). False when it can't be read.
    bool open(const QString &path);
    QString path() const { return m_path; }
    bool isVideo() const { return m_video.joinable(); }
    // A loop decodes only while it's shown.
    void setActive(bool active);

    // The newest frame and its number; `seq` changes when a new frame came.
    // False when there is none.
    bool latest(cv::Mat &out, long *seq);

private:
    void stopVideo();
    void videoLoop(std::string path);

    cv::Size m_size;
    QString m_path;
    cv::Mat m_still;

    std::thread m_video;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_active{false};
    std::mutex m_lock;
    std::condition_variable m_wake;
    cv::Mat m_frame;
    long m_seq = 0;
};

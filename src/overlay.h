#pragma once

#include <QColor>
#include <QImage>
#include <QList>
#include <QString>

#include <opencv2/core.hpp>

// Text drawn onto the camera feed: the status tag, and the away card. Each
// is drawn once into a small transparent image when its text changes (a
// countdown: once a second), then blended into every frame, which costs a
// few hundred thousand pixel operations at most.
namespace overlay {

enum class Style { Pill, Band, Neon };
enum class Corner { TopLeft, TopRight, BottomLeft, BottomRight };

QString styleName(Style style);
Style styleFromName(const QString &name, bool *ok = nullptr);
QString cornerName(Corner corner);
Corner cornerFromName(const QString &name, bool *ok = nullptr);

struct Layer {
    cv::Mat bgra;  // premultiplied alpha, the layout QImage uses
    cv::Point at;  // top-left corner in the frame
    bool empty() const { return bgra.empty(); }
};

// The status tag. `flip` mirrors the drawn text, for an app that mirrors
// the whole picture for the people watching, so they can read it.
// `scale` sizes the text: 1.0 is the default, about 1/24 of the frame height.
Layer tag(const QString &text, Style style, Corner corner, cv::Size frame, const QColor &accent, bool flip, double scale = 1.0);

// The away card's text, centred: a big title and a smaller line under it.
Layer away(const QString &title, const QString &detail, cv::Size frame, bool flip, double scale = 1.0);

// The now-playing card: the cover, the song and the artist, Spotify's mark
// (or a note for any other player) and how far into the song it is
// (`progress` 0..1, or below 0 to leave the bar out). In `corner`, moved
// `push` pixels towards the middle when a status tag sits in that corner.
// A row puts the words beside the cover; a column, under a bigger one.
// `scale` 1 is the default size; the card is kept within the frame.
Layer nowPlaying(const QString &title, const QString &artist, const QImage &art, bool spotify, double progress, Corner corner,
                 cv::Size frame, bool flip, double scale = 1.0, int push = 0, bool column = false);

// The to-do card: `title` over the tasks, each with a tick when done (its
// words struck through and dimmed), and the one being worked on marked in
// `accent`. In `corner`, moved `push` pixels towards the middle when other
// cards sit in that corner. Kept within the frame: long words are cut.
struct TodoRow {
    QString text;
    bool done = false;
    bool current = false;
};
Layer todoList(const QString &title, const QList<TodoRow> &rows, Corner corner, cv::Size frame, const QColor &accent,
               bool flip, double scale = 1.0, int push = 0);

// Draws `layer` over `bgr`, in place. A layer that falls partly outside the
// frame is clipped.
void blend(cv::Mat &bgr, const Layer &layer);
// The same, at `opacity` (0..1) and moved by `shift`: for fading and
// sliding a layer in or out.
void blend(cv::Mat &bgr, const Layer &layer, float opacity, cv::Point shift);

}  // namespace overlay

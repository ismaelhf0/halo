#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

// What the user chose, kept by the engine in ~/.config/halo/settings.json.
// Every value is checked on the way in, so a hand-edited or damaged file
// can't stop the camera: anything unreadable takes its default.
// One task on the to-do list.
struct Todo {
    QString text;
    bool done = false;
    bool operator==(const Todo &) const = default;
};

struct Settings {
    enum Effect { Off = 0, Blur = 1, Picture = 2 };

    int effect = Blur;
    // The effect Space turns back on.
    int lastEffect = Blur;
    int blur = 25;  // 1..100
    QString picture;
    // The six background slots the window shows: a picture or a video
    // loop each, or empty. Empty as a whole until the starter set is made.
    QStringList backgrounds;
    int background = -1;  // the slot in use, 0..5, or -1 for `picture` alone
    bool mirror = false;

    // The status on the feed: a preset id (see status.h), "custom" for
    // statusText, or empty for none.
    QString status;
    QString statusText;
    QString statusStyle = QStringLiteral("pill");         // pill, band, neon
    QString statusCorner = QStringLiteral("bottom-left");  // top-left ... bottom-right
    // Mirrors the status text, for an app that mirrors the picture for the
    // people watching. The video's own mirror never flips the text.
    bool flipText = false;
    // The status text's size, in percent of the default: 50..300.
    int statusSize = 100;
    // Shows the away card when nobody has been in the picture for a while.
    bool autoAway = true;
    // What's playing in a music app (Spotify, or any MPRIS player that
    // isn't a browser or a call app): "off"; "card", a now-playing card
    // with the cover in `musicCorner`, beside any status; or as the status
    // tag when none is chosen, "track" ("🎵 Song · Artist") or "generic"
    // ("🎵 Listening to music").
    QString music = QStringLiteral("off");
    QString musicCorner = QStringLiteral("top-left");
    // The card's layout, "row" (the words beside the cover) or "column"
    // (under a bigger one), and size in percent: 50..200.
    QString musicCard = QStringLiteral("row");
    int musicSize = 100;
    // Pauses the music while an app is watching the camera, and plays it
    // again when the call ends.
    bool musicPause = false;
    // When the focus countdown ends, in ms since the epoch; 0 for none.
    qint64 focusEndsAt = 0;

    // A shared screen in the picture (see layout.h): "camera" for none,
    // "screen", "bubble" (you in a round corner bubble) or "side". The
    // engine always starts on "camera": a screen is shared only when asked.
    QString layout = QStringLiteral("camera");
    int bubbleSize = 30;  // the bubble's diameter, in percent of the height
    QString bubbleCorner = QStringLiteral("bottom-right");
    bool pointer = true;  // the mouse pointer shows on the shared screen
    // Which side the screen's panel takes in "stage": "left" or "right".
    // Chosen, never moved by itself.
    QString stageSide = QStringLiteral("right");
    // The portal's memory of the last pick, so sharing again doesn't ask.
    QString screenToken;

    // The picture, tuned in software (the Mac's camera has no controls of
    // its own): -100..100, 0 unchanged; sharpness and shadows 0..100.
    int brightness = 0;
    int contrast = 0;
    int saturation = 0;
    int warmth = 0;
    int sharpness = 0;
    int shadows = 0;
    // Grain smoothed over time in dim light, 0..100.
    int denoise = 0;
    // Keeps the middle of the picture (you) evenly lit as the room changes.
    bool autoLight = false;

    // The cutout: tighter (positive) pulls the edge in, looser lets more
    // of the room's edge show, -50..50. Steadiness: 0 follows fast moves at
    // once, 100 keeps the edge calm. Dim: how much darker the background
    // is drawn, 0..100.
    // The to-do list, in order; shown on the camera as a card when
    // `todoShow` and it isn't empty. The task a focus countdown is for, by
    // its words, so editing the list never points it at another one.
    QList<Todo> todos;
    bool todoShow = true;
    QString todoCorner = QStringLiteral("top-left");
    QString focusTask;
    static constexpr int kMaxTodos = 12;
    static constexpr int kTodoLength = 80;
    // The task being worked on: the focus countdown's, while one runs and
    // it is still open; -1 for none.
    int currentTodo(qint64 nowMs) const;
    // Ticks off the open task with these words; false when there is none.
    bool finishTodo(const QString &text);

    // Center Stage: the picture follows you, cropped to your head and
    // shoulders. Studio Light: you lifted and the room dimmed, 0..100.
    bool centerStage = false;
    int studioLight = 0;

    int edgeTightness = 0;
    int steadiness = 50;
    int dimBackground = 0;

    // The mains frequency, "50" or "60", to keep lights from flickering in
    // the picture; "off" for none.
    QString flicker = QStringLiteral("off");

    // Fixed for the engine's run; a change takes effect on its next start.
    int width = 1280;
    int height = 720;
    int fps = 30;
    QString camera;  // a /dev/video path, or empty to find the Mac's camera
    QString output;  // a /dev/video path, or empty to find it by label
    // The name call apps list, beside the Mac's own camera, which is never
    // renamed, hidden or changed.
    QString label = QStringLiteral("Halo");

    bool operator==(const Settings &) const = default;

    QJsonObject toJson() const;
    static Settings fromJson(const QJsonObject &json);

    // Sets one value by the name the CLI and the control socket use
    // ("effect", "blur", "picture", "mirror", "status", "statusStyle",
    // "statusCorner", "flipText", "autoAway", "focus", "layout",
    // "bubbleSize", "bubbleCorner", "pointer", "background": a slot 1..6,
    // next or previous; "brightness", "contrast", "saturation", "warmth",
    // "sharpness", "shadows", "flicker", "denoise", "autoLight",
    // "edgeTightness", "steadiness", "dimBackground", "preset", "music",
    // "musicCorner", "musicCard", "musicSize", "musicPause", "stageSide",
    // and
    // "tuning" reset). Returns an error
    // sentence, or an empty string when it was applied. `nowMs` is the wall
    // clock, for "focus".
    QString set(const QString &key, const QString &value, qint64 nowMs = 0);

    // The picture presets: natural, warm, cool, studio, lowlight, vivid.
    // Each sets the tuning, noise reduction and auto light together.
    static QStringList presetNames();
    // The preset the tuning matches now, or empty for a custom mix.
    QString preset() const;

    static QString effectName(int effect);
    static int effectFromName(const QString &name);  // -1 if unknown

    static QString defaultPath();
    // A missing or unreadable file gives the defaults.
    static Settings load(const QString &path);
    // Atomic: a crash mid-write leaves the old file.
    bool save(const QString &path) const;
};

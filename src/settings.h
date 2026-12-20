#pragma once

#include <QJsonObject>
#include <QString>

// What the user chose, kept by the engine in ~/.config/halo/settings.json.
// Every value is checked on the way in, so a hand-edited or damaged file
// can't stop the camera: anything unreadable takes its default.
struct Settings {
    enum Effect { Off = 0, Blur = 1, Picture = 2 };

    int effect = Blur;
    // The effect Space turns back on.
    int lastEffect = Blur;
    int blur = 25;  // 1..100
    QString picture;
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
    // When the focus countdown ends, in ms since the epoch; 0 for none.
    qint64 focusEndsAt = 0;

    // Fixed for the engine's run; a change takes effect on its next start.
    int width = 1280;
    int height = 720;
    int fps = 30;
    QString camera;  // a /dev/video path, or empty to find the Mac's camera
    QString output;  // a /dev/video path, or empty to find it by label
    // The name call apps list. Not "FaceTime HD Camera": the Mac's own camera
    // has that name, and two cameras with one name can't be told apart.
    QString label = QStringLiteral("Halo Camera");

    bool operator==(const Settings &) const = default;

    QJsonObject toJson() const;
    static Settings fromJson(const QJsonObject &json);

    // Sets one value by the name the CLI and the control socket use
    // ("effect", "blur", "picture", "mirror", "status", "statusStyle",
    // "statusCorner", "flipText", "autoAway", "focus"). Returns an error
    // sentence, or an empty string when it was applied. `nowMs` is the wall
    // clock, for "focus".
    QString set(const QString &key, const QString &value, qint64 nowMs = 0);

    static QString effectName(int effect);
    static int effectFromName(const QString &name);  // -1 if unknown

    static QString defaultPath();
    // A missing or unreadable file gives the defaults.
    static Settings load(const QString &path);
    // Atomic: a crash mid-write leaves the old file.
    bool save(const QString &path) const;
};

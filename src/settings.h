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

    // Fixed for the engine's run; a change takes effect on its next start.
    int width = 1280;
    int height = 720;
    int fps = 30;
    QString camera;  // a /dev/video path, or empty to find the Mac's camera
    QString output;  // a /dev/video path, or empty to find it by label
    QString label = QStringLiteral("FaceTime HD Camera");

    bool operator==(const Settings &) const = default;

    QJsonObject toJson() const;
    static Settings fromJson(const QJsonObject &json);

    // Sets one value by the name the CLI and the control socket use
    // ("effect", "blur", "picture", "mirror"). Returns an error sentence, or
    // an empty string when it was applied.
    QString set(const QString &key, const QString &value);

    static QString effectName(int effect);
    static int effectFromName(const QString &name);  // -1 if unknown

    static QString defaultPath();
    // A missing or unreadable file gives the defaults.
    static Settings load(const QString &path);
    // Atomic: a crash mid-write leaves the old file.
    bool save(const QString &path) const;
};

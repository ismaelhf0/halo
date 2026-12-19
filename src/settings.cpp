#include "settings.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

QString Settings::effectName(int effect) {
    switch (effect) {
    case Off: return QStringLiteral("off");
    case Blur: return QStringLiteral("blur");
    case Picture: return QStringLiteral("picture");
    }
    return QStringLiteral("off");
}

int Settings::effectFromName(const QString &name) {
    const QString n = name.trimmed().toLower();
    if (n == QLatin1String("off") || n == QLatin1String("none"))
        return Off;
    if (n == QLatin1String("blur"))
        return Blur;
    if (n == QLatin1String("picture") || n == QLatin1String("background"))
        return Picture;
    return -1;
}

QJsonObject Settings::toJson() const {
    return {
        {"effect", effectName(effect)},
        {"lastEffect", effectName(lastEffect)},
        {"blur", blur},
        {"picture", picture},
        {"mirror", mirror},
        {"width", width},
        {"height", height},
        {"fps", fps},
        {"camera", camera},
        {"output", output},
        {"label", label},
    };
}

Settings Settings::fromJson(const QJsonObject &json) {
    Settings s;
    auto effect = [](const QJsonValue &v, int fallback) {
        const int e = effectFromName(v.toString());
        return e < 0 ? fallback : e;
    };
    s.effect = effect(json.value("effect"), s.effect);
    s.lastEffect = effect(json.value("lastEffect"), s.lastEffect);
    if (s.lastEffect == Off)
        s.lastEffect = Blur;
    s.blur = std::clamp(json.value("blur").toInt(s.blur), 1, 100);
    s.picture = json.value("picture").toString();
    s.mirror = json.value("mirror").toBool(s.mirror);
    // Even sizes, within what a webcam app accepts.
    s.width = std::clamp(json.value("width").toInt(s.width), 320, 1920) & ~1;
    s.height = std::clamp(json.value("height").toInt(s.height), 240, 1080) & ~1;
    s.fps = std::clamp(json.value("fps").toInt(s.fps), 5, 60);
    s.camera = json.value("camera").toString();
    s.output = json.value("output").toString();
    const QString label = json.value("label").toString().trimmed();
    if (!label.isEmpty())
        s.label = label.left(31);  // V4L2's card name holds 31 bytes
    return s;
}

QString Settings::set(const QString &key, const QString &value) {
    const QString v = value.trimmed();
    auto boolean = [&](bool *out) -> QString {
        const QString l = v.toLower();
        if (l == QLatin1String("on") || l == QLatin1String("true") || l == QLatin1String("1") || l == QLatin1String("yes"))
            *out = true;
        else if (l == QLatin1String("off") || l == QLatin1String("false") || l == QLatin1String("0") || l == QLatin1String("no"))
            *out = false;
        else if (l == QLatin1String("toggle"))
            *out = !*out;
        else
            return QStringLiteral("%1 takes on, off or toggle").arg(key);
        return {};
    };

    if (key == QLatin1String("effect")) {
        if (v.toLower() == QLatin1String("toggle")) {
            effect = effect == Off ? lastEffect : Off;
            return {};
        }
        const int e = effectFromName(v);
        if (e < 0)
            return QStringLiteral("effect takes off, blur, picture or toggle");
        effect = e;
        if (e != Off)
            lastEffect = e;
        return {};
    }
    if (key == QLatin1String("blur")) {
        bool ok = false;
        const int b = v.toInt(&ok);
        if (!ok || b < 1 || b > 100)
            return QStringLiteral("blur takes a number from 1 to 100");
        blur = b;
        return {};
    }
    if (key == QLatin1String("picture")) {
        if (!v.isEmpty() && !QFileInfo(v).isFile())
            return QStringLiteral("no picture at %1").arg(v);
        picture = v.isEmpty() ? QString() : QFileInfo(v).absoluteFilePath();
        if (!picture.isEmpty()) {
            effect = lastEffect = Picture;
        }
        return {};
    }
    if (key == QLatin1String("mirror"))
        return boolean(&mirror);
    return QStringLiteral("unknown setting %1").arg(key);
}

QString Settings::defaultPath() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/halo/settings.json");
}

Settings Settings::load(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return fromJson(QJsonDocument::fromJson(file.readAll()).object());
}

bool Settings::save(const QString &path) const {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QJsonDocument(toJson()).toJson(QJsonDocument::Indented));
    return file.commit();
}

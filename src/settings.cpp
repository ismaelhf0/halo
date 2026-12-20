#include "settings.h"

#include "overlay.h"
#include "status.h"

#include <QCoreApplication>
#include <QDateTime>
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
        {"status", status},
        {"statusText", statusText},
        {"statusStyle", statusStyle},
        {"statusCorner", statusCorner},
        {"flipText", flipText},
        {"statusSize", statusSize},
        {"autoAway", autoAway},
        {"focusEndsAt", double(focusEndsAt)},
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
    const QString st = json.value("status").toString();
    if (st == QLatin1String("custom") || status::find(st))
        s.status = st;
    s.statusText = json.value("statusText").toString().left(80);
    bool ok = false;
    overlay::styleFromName(json.value("statusStyle").toString(), &ok);
    if (ok)
        s.statusStyle = json.value("statusStyle").toString().toLower();
    overlay::cornerFromName(json.value("statusCorner").toString(), &ok);
    if (ok)
        s.statusCorner = overlay::cornerName(overlay::cornerFromName(json.value("statusCorner").toString()));
    s.flipText = json.value("flipText").toBool(s.flipText);
    s.statusSize = std::clamp(json.value("statusSize").toInt(s.statusSize), 50, 300);
    s.autoAway = json.value("autoAway").toBool(s.autoAway);
    s.focusEndsAt = std::max<qint64>(0, qint64(json.value("focusEndsAt").toDouble(0)));
    // Even sizes, within what a webcam app accepts.
    s.width = std::clamp(json.value("width").toInt(s.width), 320, 1920) & ~1;
    s.height = std::clamp(json.value("height").toInt(s.height), 240, 1080) & ~1;
    s.fps = std::clamp(json.value("fps").toInt(s.fps), 5, 60);
    s.camera = json.value("camera").toString();
    s.output = json.value("output").toString();
    const QString label = json.value("label").toString().trimmed();
    // Names earlier builds wrote: the first was the real camera's own.
    if (!label.isEmpty() && label != QLatin1String("FaceTime HD Camera") && label != QLatin1String("Halo Camera"))
        s.label = label.left(31);  // V4L2's card name holds 31 bytes
    return s;
}

QString Settings::set(const QString &key, const QString &value, qint64 nowMs) {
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
    if (key == QLatin1String("flipText"))
        return boolean(&flipText);
    if (key == QLatin1String("statusSize")) {
        // A percentage, or a step bigger or smaller from where it is.
        const QString l = v.toLower();
        int size;
        if (l == QLatin1String("bigger") || l == QLatin1String("up") || l == QLatin1String("+"))
            size = statusSize + 25;
        else if (l == QLatin1String("smaller") || l == QLatin1String("down") || l == QLatin1String("-"))
            size = statusSize - 25;
        else if (l == QLatin1String("reset") || l == QLatin1String("default"))
            size = 100;
        else {
            bool ok = false;
            size = QString(l).remove('%').toInt(&ok);
            if (!ok || size < 50 || size > 300)
                return QStringLiteral("statusSize takes 50 to 300 (percent), bigger, smaller or reset");
        }
        statusSize = std::clamp(size, 50, 300);
        return {};
    }
    if (key == QLatin1String("autoAway"))
        return boolean(&autoAway);
    if (key == QLatin1String("status")) {
        // A preset id, "off", or anything else as the user's own words.
        const QString l = v.toLower();
        if (l.isEmpty() || l == QLatin1String("off") || l == QLatin1String("none") || l == QLatin1String("clear")) {
            status.clear();
        } else if (status::find(l)) {
            status = l;
        } else {
            status = QStringLiteral("custom");
            statusText = v.left(80);
        }
        return {};
    }
    if (key == QLatin1String("statusStyle")) {
        bool ok = false;
        const overlay::Style style = overlay::styleFromName(v, &ok);
        if (!ok)
            return QStringLiteral("statusStyle takes pill, band or neon");
        statusStyle = overlay::styleName(style);
        return {};
    }
    if (key == QLatin1String("statusCorner")) {
        bool ok = false;
        const overlay::Corner corner = overlay::cornerFromName(v, &ok);
        if (!ok)
            return QStringLiteral("statusCorner takes top-left, top-right, bottom-left or bottom-right");
        statusCorner = overlay::cornerName(corner);
        return {};
    }
    if (key == QLatin1String("focus")) {
        const QString l = v.toLower();
        if (l == QLatin1String("off") || l == QLatin1String("stop") || l == QLatin1String("0")) {
            focusEndsAt = 0;
            return {};
        }
        bool ok = false;
        const int minutes = v.toInt(&ok);
        if (!ok || minutes < 1 || minutes > 600)
            return QStringLiteral("focus takes minutes, 1 to 600, or stop");
        focusEndsAt = (nowMs ? nowMs : QDateTime::currentMSecsSinceEpoch()) + qint64(minutes) * 60'000;
        return {};
    }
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

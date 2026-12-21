#include "settings.h"

#include "layout.h"
#include "overlay.h"
#include "status.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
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

namespace {

struct Preset {
    const char *name;
    int brightness, contrast, saturation, warmth, sharpness, shadows, denoise;
    bool autoLight;
};
// The look of each preset. Natural is the camera as it is.
const Preset kPresets[] = {
    {"natural", 0, 0, 0, 0, 0, 0, 0, false},
    {"warm", 4, 6, 10, 30, 10, 0, 0, false},
    {"cool", 0, 8, -5, -25, 15, 0, 0, false},
    {"studio", 2, 15, 5, 5, 25, 12, 15, true},
    {"lowlight", 10, -5, 5, 8, 0, 45, 60, true},
    {"vivid", 2, 15, 30, 5, 20, 0, 0, false},
};

}  // namespace

QStringList Settings::presetNames() {
    QStringList names;
    for (const Preset &p : kPresets)
        names << QString::fromLatin1(p.name);
    return names;
}

QString Settings::preset() const {
    for (const Preset &p : kPresets)
        if (brightness == p.brightness && contrast == p.contrast && saturation == p.saturation && warmth == p.warmth
            && sharpness == p.sharpness && shadows == p.shadows && denoise == p.denoise && autoLight == p.autoLight)
            return QString::fromLatin1(p.name);
    return {};
}

QJsonObject Settings::toJson() const {
    return {
        {"effect", effectName(effect)},
        {"lastEffect", effectName(lastEffect)},
        {"blur", blur},
        {"picture", picture},
        {"backgrounds", QJsonArray::fromStringList(backgrounds)},
        {"todos", [this] {
             QJsonArray list;
             for (const Todo &t : todos)
                 list.append(QJsonObject{{"text", t.text}, {"done", t.done}});
             return list;
         }()},
        {"todoShow", todoShow},
        {"todoCorner", todoCorner},
        {"focusTask", focusTask},
        {"background", background},
        {"mirror", mirror},
        {"status", status},
        {"statusText", statusText},
        {"statusStyle", statusStyle},
        {"statusCorner", statusCorner},
        {"flipText", flipText},
        {"statusSize", statusSize},
        {"autoAway", autoAway},
        {"music", music},
        {"musicCorner", musicCorner},
        {"musicCard", musicCard},
        {"musicSize", musicSize},
        {"musicPause", musicPause},
        {"focusEndsAt", double(focusEndsAt)},
        {"layout", layout},
        {"bubbleSize", bubbleSize},
        {"bubbleCorner", bubbleCorner},
        {"stageSide", stageSide},
        {"pointer", pointer},
        {"screenToken", screenToken},
        {"brightness", brightness},
        {"contrast", contrast},
        {"saturation", saturation},
        {"warmth", warmth},
        {"sharpness", sharpness},
        {"shadows", shadows},
        {"flicker", flicker},
        {"denoise", denoise},
        {"autoLight", autoLight},
        {"edgeTightness", edgeTightness},
        {"steadiness", steadiness},
        {"dimBackground", dimBackground},
        {"centerStage", centerStage},
        {"studioLight", studioLight},
        // Worked out from the rest; not read back.
        {"preset", preset()},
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
    // An empty list means the starter set isn't made yet; kept empty.
    if (!json.value("backgrounds").toArray().isEmpty()) {
        for (const QJsonValue &v : json.value("backgrounds").toArray())
            if (s.backgrounds.size() < 6)
                s.backgrounds << v.toString();
        while (s.backgrounds.size() < 6)
            s.backgrounds << QString();
    }
    s.background = std::clamp(json.value("background").toInt(-1), -1, 5);
    if (s.background >= 0 && (s.backgrounds.size() <= s.background || s.backgrounds[s.background].isEmpty()))
        s.background = -1;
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
    for (const QJsonValue &v : json.value("todos").toArray()) {
        const QString text = v.toObject().value("text").toString().simplified().left(kTodoLength);
        if (!text.isEmpty() && s.todos.size() < kMaxTodos)
            s.todos << Todo{text, v.toObject().value("done").toBool(false)};
    }
    s.todoShow = json.value("todoShow").toBool(true);
    {
        bool ok = false;
        const overlay::Corner c = overlay::cornerFromName(json.value("todoCorner").toString(), &ok);
        if (ok)
            s.todoCorner = overlay::cornerName(c);
    }
    s.focusTask = json.value("focusTask").toString().left(kTodoLength);
    layout::fromName(json.value("layout").toString(), &ok);
    if (ok)
        s.layout = layout::name(layout::fromName(json.value("layout").toString()));
    s.bubbleSize = std::clamp(json.value("bubbleSize").toInt(s.bubbleSize), int(layout::Small), int(layout::Large));
    overlay::cornerFromName(json.value("bubbleCorner").toString(), &ok);
    if (ok)
        s.bubbleCorner = overlay::cornerName(overlay::cornerFromName(json.value("bubbleCorner").toString()));
    if (json.value("stageSide").toString() == QLatin1String("left"))
        s.stageSide = QStringLiteral("left");
    s.pointer = json.value("pointer").toBool(s.pointer);
    s.screenToken = json.value("screenToken").toString().left(200);
    s.brightness = std::clamp(json.value("brightness").toInt(0), -100, 100);
    s.contrast = std::clamp(json.value("contrast").toInt(0), -100, 100);
    s.saturation = std::clamp(json.value("saturation").toInt(0), -100, 100);
    s.warmth = std::clamp(json.value("warmth").toInt(0), -100, 100);
    s.sharpness = std::clamp(json.value("sharpness").toInt(0), 0, 100);
    s.shadows = std::clamp(json.value("shadows").toInt(0), 0, 100);
    s.denoise = std::clamp(json.value("denoise").toInt(0), 0, 100);
    s.autoLight = json.value("autoLight").toBool(false);
    {
        const QString m = json.value("music").toString();
        if (m == QLatin1String("card") || m == QLatin1String("track") || m == QLatin1String("generic"))
            s.music = m;
        bool ok = false;
        const overlay::Corner c = overlay::cornerFromName(json.value("musicCorner").toString(), &ok);
        if (ok)
            s.musicCorner = overlay::cornerName(c);
        if (json.value("musicCard").toString() == QLatin1String("column"))
            s.musicCard = QStringLiteral("column");
        s.musicSize = std::clamp(json.value("musicSize").toInt(100), 50, 200);
    }
    s.musicPause = json.value("musicPause").toBool(false);
    s.edgeTightness = std::clamp(json.value("edgeTightness").toInt(0), -50, 50);
    s.steadiness = std::clamp(json.value("steadiness").toInt(50), 0, 100);
    s.dimBackground = std::clamp(json.value("dimBackground").toInt(0), 0, 100);
    s.centerStage = json.value("centerStage").toBool(false);
    s.studioLight = std::clamp(json.value("studioLight").toInt(0), 0, 100);
    const QString flicker = json.value("flicker").toString();
    if (flicker == QLatin1String("50") || flicker == QLatin1String("60"))
        s.flicker = flicker;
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

int Settings::currentTodo(qint64 nowMs) const {
    if (focusEndsAt <= nowMs || focusTask.isEmpty())
        return -1;
    for (int i = 0; i < todos.size(); ++i)
        if (!todos[i].done && todos[i].text == focusTask)
            return i;
    return -1;
}

bool Settings::finishTodo(const QString &text) {
    for (Todo &t : todos)
        if (!t.done && t.text == text) {
            t.done = true;
            return true;
        }
    return false;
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
        background = int(backgrounds.indexOf(picture));
        if (!picture.isEmpty()) {
            effect = lastEffect = Picture;
        }
        return {};
    }
    if (key == QLatin1String("background")) {
        // A slot, 1..6 as people count, or a step through the filled ones.
        QList<int> filled;
        for (int i = 0; i < backgrounds.size(); ++i)
            if (!backgrounds[i].isEmpty())
                filled << i;
        const QString l = v.toLower();
        int slot;
        if (l == QLatin1String("next") || l == QLatin1String("previous") || l == QLatin1String("prev")) {
            if (filled.isEmpty())
                return QStringLiteral("no backgrounds yet; add one first");
            const int at = filled.indexOf(background);
            const int step = l == QLatin1String("next") ? 1 : -1;
            slot = filled[at < 0 ? 0 : (at + step + filled.size()) % filled.size()];
        } else {
            bool ok = false;
            slot = v.toInt(&ok) - 1;
            if (!ok || slot < 0 || slot >= 6)
                return QStringLiteral("background takes a slot from 1 to 6, next or previous");
            if (!filled.contains(slot))
                return QStringLiteral("background slot %1 is empty").arg(slot + 1);
        }
        background = slot;
        picture = backgrounds[slot];
        effect = lastEffect = Picture;
        return {};
    }
    struct Tune { const char *key; int *value; int low, high, reset; };
    for (const Tune &t : {Tune{"brightness", &brightness, -100, 100, 0}, Tune{"contrast", &contrast, -100, 100, 0},
                          Tune{"saturation", &saturation, -100, 100, 0}, Tune{"warmth", &warmth, -100, 100, 0},
                          Tune{"sharpness", &sharpness, 0, 100, 0}, Tune{"shadows", &shadows, 0, 100, 0},
                          Tune{"denoise", &denoise, 0, 100, 0}, Tune{"edgeTightness", &edgeTightness, -50, 50, 0},
                          Tune{"steadiness", &steadiness, 0, 100, 50}, Tune{"dimBackground", &dimBackground, 0, 100, 0},
                          Tune{"studioLight", &studioLight, 0, 100, 0}}) {
        if (key != QLatin1String(t.key))
            continue;
        bool ok = false;
        const int n = v.toInt(&ok);
        if (v.toLower() == QLatin1String("reset")) {
            *t.value = t.reset;
            return {};
        }
        if (!ok || n < t.low || n > t.high)
            return QStringLiteral("%1 takes %2 to %3, or reset").arg(key).arg(t.low).arg(t.high);
        *t.value = n;
        return {};
    }
    if (key == QLatin1String("tuning")) {
        if (v.toLower() != QLatin1String("reset"))
            return QStringLiteral("tuning takes reset");
        brightness = contrast = saturation = warmth = sharpness = shadows = denoise = 0;
        autoLight = false;
        return {};
    }
    if (key == QLatin1String("autoLight"))
        return boolean(&autoLight);
    if (key == QLatin1String("centerStage"))
        return boolean(&centerStage);
    if (key == QLatin1String("preset")) {
        for (const Preset &p : kPresets) {
            if (v.toLower() != QLatin1String(p.name))
                continue;
            brightness = p.brightness;
            contrast = p.contrast;
            saturation = p.saturation;
            warmth = p.warmth;
            sharpness = p.sharpness;
            shadows = p.shadows;
            denoise = p.denoise;
            autoLight = p.autoLight;
            return {};
        }
        return QStringLiteral("preset takes %1").arg(presetNames().join(", "));
    }
    if (key == QLatin1String("output")) {
        // The /dev/video device to write as well, or off for the PipeWire
        // camera alone. Used from the engine's next start.
        static const QRegularExpression device(QStringLiteral("^/dev/video[0-9]{1,3}$"));
        if (v.toLower() == QLatin1String("off")) {
            output.clear();
            return {};
        }
        if (!device.match(v).hasMatch())
            return QStringLiteral("output takes a /dev/video device or off");
        output = v;
        return {};
    }
    if (key == QLatin1String("flicker")) {
        const QString l = QString(v.toLower()).remove(QStringLiteral("hz")).trimmed();
        if (l != QLatin1String("50") && l != QLatin1String("60") && l != QLatin1String("off"))
            return QStringLiteral("flicker takes 50, 60 or off");
        flicker = l;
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
    if (key == QLatin1String("music")) {
        const QString l = v.toLower();
        if (l == QLatin1String("on"))
            music = QStringLiteral("card");
        else if (l == QLatin1String("off") || l == QLatin1String("card") || l == QLatin1String("track") || l == QLatin1String("generic"))
            music = l;
        else
            return QStringLiteral("music takes off, card, track or generic");
        return {};
    }
    if (key == QLatin1String("musicCard")) {
        const QString l = v.toLower();
        if (l != QLatin1String("row") && l != QLatin1String("column"))
            return QStringLiteral("musicCard takes row or column");
        musicCard = l;
        return {};
    }
    if (key == QLatin1String("musicSize")) {
        const QString l = v.toLower();
        bool ok = true;
        const int n = l == QLatin1String("small") ? 75 : l == QLatin1String("medium") ? 100 : l == QLatin1String("large") ? 130 : v.toInt(&ok);
        if (!ok || n < 50 || n > 200)
            return QStringLiteral("musicSize takes small, medium, large or 50 to 200");
        musicSize = n;
        return {};
    }
    if (key == QLatin1String("musicCorner")) {
        bool ok = false;
        const overlay::Corner c = overlay::cornerFromName(v, &ok);
        if (!ok)
            return QStringLiteral("musicCorner takes top-left, top-right, bottom-left or bottom-right");
        musicCorner = overlay::cornerName(c);
        return {};
    }
    if (key == QLatin1String("musicPause"))
        return boolean(&musicPause);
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
    if (key == QLatin1String("layout")) {
        bool ok = false;
        const layout::Kind kind = layout::fromName(v, &ok);
        if (!ok)
            return QStringLiteral("layout takes camera, screen, bubble, side or stage");
        layout = layout::name(kind);
        return {};
    }
    if (key == QLatin1String("bubbleSize")) {
        int size = layout::bubbleSizeFromName(v);
        if (size == 0) {
            bool ok = false;
            size = QString(v).remove('%').toInt(&ok);
            if (!ok || size < layout::Small || size > layout::Large)
                return QStringLiteral("bubbleSize takes small, medium, large or %1 to %2 (percent)").arg(int(layout::Small)).arg(int(layout::Large));
        }
        bubbleSize = size;
        return {};
    }
    if (key == QLatin1String("stageSide")) {
        const QString l = v.toLower();
        if (l == QLatin1String("toggle"))
            stageSide = stageSide == QLatin1String("left") ? QStringLiteral("right") : QStringLiteral("left");
        else if (l == QLatin1String("left") || l == QLatin1String("right"))
            stageSide = l;
        else
            return QStringLiteral("stageSide takes left, right or toggle");
        return {};
    }
    if (key == QLatin1String("bubbleCorner")) {
        bool ok = false;
        const overlay::Corner corner = overlay::cornerFromName(v, &ok);
        if (!ok)
            return QStringLiteral("bubbleCorner takes top-left, top-right, bottom-left or bottom-right");
        bubbleCorner = overlay::cornerName(corner);
        return {};
    }
    if (key == QLatin1String("pointer"))
        return boolean(&pointer);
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
        // The session is for the first task still open.
        focusTask.clear();
        for (const Todo &t : std::as_const(todos))
            if (!t.done) {
                focusTask = t.text;
                break;
            }
        return {};
    }
    if (key == QLatin1String("todo"))
        return boolean(&todoShow);
    if (key == QLatin1String("todoCorner")) {
        bool ok = false;
        const overlay::Corner c = overlay::cornerFromName(v, &ok);
        if (!ok)
            return QStringLiteral("todoCorner takes top-left, top-right, bottom-left or bottom-right");
        todoCorner = overlay::cornerName(c);
        return {};
    }
    if (key == QLatin1String("todoAdd")) {
        const QString text = value.simplified().left(kTodoLength);
        if (text.isEmpty())
            return QStringLiteral("a task needs some words");
        if (todos.size() >= kMaxTodos)
            return QStringLiteral("the list holds %1 tasks; finish or remove one first").arg(kMaxTodos);
        todos << Todo{text, false};
        return {};
    }
    if (key == QLatin1String("todoClear")) {
        const QString l = v.toLower();
        if (l == QLatin1String("all"))
            todos.clear();
        else if (l == QLatin1String("done") || l.isEmpty())
            todos.removeIf([](const Todo &t) { return t.done; });
        else
            return QStringLiteral("todoClear takes done or all");
        return {};
    }
    if (key == QLatin1String("todoDone") || key == QLatin1String("todoUndo") || key == QLatin1String("todoToggle")
        || key == QLatin1String("todoRemove") || key == QLatin1String("todoTop")) {
        bool ok = false;
        const int n = v.toInt(&ok);
        if (!ok || n < 1 || n > todos.size())
            return todos.isEmpty() ? QStringLiteral("the list is empty")
                                   : QStringLiteral("pick a task from 1 to %1").arg(todos.size());
        Todo &t = todos[n - 1];
        if (key == QLatin1String("todoDone"))
            t.done = true;
        else if (key == QLatin1String("todoUndo"))
            t.done = false;
        else if (key == QLatin1String("todoToggle"))
            t.done = !t.done;
        else if (key == QLatin1String("todoRemove"))
            todos.removeAt(n - 1);
        else
            todos.move(n - 1, 0);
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

#include "status.h"

#include "settings.h"

#include <QCoreApplication>

namespace status {

const QList<Preset> &presets() {
    // QT_TRANSLATE_NOOP marks them for the catalogs; they are translated
    // when drawn, so a language switch reaches a status already on screen.
    static const QList<Preset> list{
        {"brb", "☕", QT_TRANSLATE_NOOP("Status", "Be right back"), true},
        {"working", "💻", QT_TRANSLATE_NOOP("Status", "Working hard"), false},
        {"deepwork", "🎧", QT_TRANSLATE_NOOP("Status", "Deep work"), false},
        {"creative", "🎨", QT_TRANSLATE_NOOP("Status", "Being creative"), false},
        {"debugging", "🐛", QT_TRANSLATE_NOOP("Status", "Debugging"), false},
        {"shipping", "🚀", QT_TRANSLATE_NOOP("Status", "Shipping"), false},
        {"thinking", "💭", QT_TRANSLATE_NOOP("Status", "Thinking"), false},
        {"meeting", "📅", QT_TRANSLATE_NOOP("Status", "In a meeting"), false},
        {"call", "📞", QT_TRANSLATE_NOOP("Status", "In a call"), false},
        {"eating", "🍜", QT_TRANSLATE_NOOP("Status", "Eating"), false},
        {"listening", "👂", QT_TRANSLATE_NOOP("Status", "Just listening"), false},
        {"dnd", "🔕", QT_TRANSLATE_NOOP("Status", "Do not disturb"), false},
        {"lunch", "🥪", QT_TRANSLATE_NOOP("Status", "Out for lunch"), true},
    };
    return list;
}

const Preset *find(const QString &id) {
    for (const Preset &p : presets())
        if (id == QLatin1String(p.id))
            return &p;
    return nullptr;
}

namespace {

QString presetText(const Preset &p) {
    return QString::fromUtf8(p.emoji) + ' ' + QCoreApplication::translate("Status", p.text);
}

}  // namespace

QString countdown(qint64 msLeft) {
    const qint64 seconds = std::max<qint64>(0, (msLeft + 999) / 1000);
    const qint64 h = seconds / 3600, m = (seconds / 60) % 60, s = seconds % 60;
    if (h > 0)
        return QStringLiteral("%1:%2:%3").arg(h).arg(m, 2, 10, QChar('0')).arg(s, 2, 10, QChar('0'));
    return QStringLiteral("%1:%2").arg(m).arg(s, 2, 10, QChar('0'));
}

QString line(const Settings &settings, qint64 nowMs) {
    QString text;
    if (settings.status == QLatin1String("custom"))
        text = settings.statusText.trimmed();
    else if (const Preset *p = find(settings.status); p && !p->away)
        text = presetText(*p);

    if (settings.focusEndsAt > nowMs) {
        const QString left = countdown(settings.focusEndsAt - nowMs);
        text = text.isEmpty() ? QStringLiteral("⏳ %1").arg(QCoreApplication::translate("Status", "Focus · %1").arg(left))
                              : text + QStringLiteral(" · ") + left;
    }
    return text;
}

bool isAway(const Settings &settings) {
    const Preset *p = find(settings.status);
    return p && p->away;
}

QString awayTitle(const Settings &settings) {
    if (const Preset *p = find(settings.status); p && p->away)
        return presetText(*p);
    return presetText(*find(QStringLiteral("brb")));
}

QString awayDetail(qint64 awayMs) {
    const int minutes = int(awayMs / 60000);
    if (minutes < 1)
        return QCoreApplication::translate("Status", "Just stepped away");
    return QCoreApplication::translate("Status", "Away for %n min", "", minutes);
}

}  // namespace status

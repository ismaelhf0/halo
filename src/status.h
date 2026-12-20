#pragma once

#include <QList>
#include <QString>

struct Settings;

// The status shown on the camera feed: a preset ("Deep work") or the user's
// own words, with a focus countdown beside it when one is running.
namespace status {

struct Preset {
    const char *id;     // what `halo say` and the settings file use
    const char *emoji;
    const char *text;   // English; translated where it is drawn
    bool away;          // shown as the full "away" card, not a tag
};

const QList<Preset> &presets();
const Preset *find(const QString &id);

// The tag to draw, already translated: "🎧 Deep work · 24:13", or empty
// for none. `nowMs` is the wall clock, for the countdown.
QString line(const Settings &settings, qint64 nowMs);

// Whether the chosen status is itself an away one ("Be right back").
bool isAway(const Settings &settings);

// The away card's two lines, translated: "☕ Be right back" and
// "away 3 min". `awayMs` is how long the person has been gone.
QString awayTitle(const Settings &settings);
QString awayDetail(qint64 awayMs);

// "24:13", or "1:02:09" past an hour.
QString countdown(qint64 msLeft);

}  // namespace status

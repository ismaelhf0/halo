#include "ladder.h"

namespace ladder {

Level decide(const Input &in) {
    if (!in.haveFrame || in.frameAgeMs > frameStaleMs)
        return Level::Card;
    if (!in.effectOn)
        return Level::Passthrough;
    if (!in.maskAvailable || in.maskAgeMs < 0 || in.maskAgeMs > maskStaleMs)
        return Level::Softened;
    return Level::Effects;
}

QString name(Level level) {
    switch (level) {
    case Level::Effects: return QStringLiteral("effects");
    case Level::Softened: return QStringLiteral("softened");
    case Level::Passthrough: return QStringLiteral("passthrough");
    case Level::Card: return QStringLiteral("card");
    }
    return {};
}

}  // namespace ladder

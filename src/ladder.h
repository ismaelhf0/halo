#pragma once

#include <QString>

#include <cstdint>

// What the virtual camera shows, decided fresh for every frame from how
// healthy each stage is. The rule behind it: the call always gets a picture,
// and the room is never shown by surprise. If the person mask goes missing
// while an effect is on, the whole frame is softened rather than sent raw.
namespace ladder {

enum class Level {
    Effects,      // the chosen effect, on a fresh person mask
    Softened,     // an effect is on but no usable mask: the whole frame, blurred
    Passthrough,  // no effect chosen: the camera as it is
    Card,         // the camera isn't delivering: a still card with the reason
};

struct Input {
    bool haveFrame = false;     // a camera frame has arrived since it opened
    int64_t frameAgeMs = 0;     // how old the newest camera frame is
    bool effectOn = false;      // the user chose blur, a picture, or Studio Light
    bool hidesRoom = true;      // the effect hides the room (blur, a picture)
    bool maskAvailable = false; // the model is loaded and not in safe mode
    int64_t maskAgeMs = -1;     // how old the newest mask is; -1 for none yet
};

// A camera frame older than this means the camera stalled.
constexpr int64_t frameStaleMs = 1000;
// A mask older than this no longer lines up with someone who moved.
constexpr int64_t maskStaleMs = 1500;

Level decide(const Input &in);

// "effects", "softened", "passthrough", "card": the names the control
// socket and the CLI use.
QString name(Level level);

}  // namespace ladder

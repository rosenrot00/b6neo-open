#include "update_chord.h"

void update_chord_init(UpdateChord *chord, uint8_t raw_pressed)
{
    if (!chord) return;
    chord->pressed_since_ms = 0u;
    chord->armed = (raw_pressed & KEY_RAW_ALL) == 0u;
    chord->tracking = false;
}

bool update_chord_poll(UpdateChord *chord, uint32_t now_ms,
                          uint8_t raw_pressed)
{
    if (!chord) return false;
    uint8_t keys = raw_pressed & KEY_RAW_ALL;
    if (keys == 0u) {
        chord->armed = true;
        chord->tracking = false;
        return false;
    }
    if (!chord->armed) return false;
    if (keys != (KEY_RAW_MINUS | KEY_RAW_PLUS)) {
        chord->tracking = false;
        return false;
    }
    if (!chord->tracking) {
        chord->pressed_since_ms = now_ms;
        chord->tracking = true;
        return false;
    }
    if ((uint32_t)(now_ms - chord->pressed_since_ms) <
        UPDATE_CHORD_HOLD_MS) return false;
    chord->armed = false;
    chord->tracking = false;
    return true;
}

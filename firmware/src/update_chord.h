#ifndef UPDATE_CHORD_H
#define UPDATE_CHORD_H

#include <stdbool.h>
#include <stdint.h>

#include "key_events.h"

enum { UPDATE_CHORD_HOLD_MS = 1000u };

typedef struct {
    uint32_t pressed_since_ms;
    bool armed;
    bool tracking;
} UpdateChord;

/* A chord already held during startup is ignored until every key is released. */
void update_chord_init(UpdateChord *chord, uint8_t raw_pressed);

/* Emits once after 1000 ms of uninterrupted, exact PLUS|MINUS. Other keys,
 * including ENTER, cancel the timer. A full release rearms the detector. */
bool update_chord_poll(UpdateChord *chord, uint32_t now_ms,
                          uint8_t raw_pressed);

#endif

#ifndef APP_KEY_EVENTS_H
#define APP_KEY_EVENTS_H

#include <stdbool.h>
#include <stdint.h>

/* Hardware-independent pressed-bit mask. The device's PC14/PA10/PC15 raw
 * values already match MINUS/PLUS/ENTER respectively. */
enum {
    KEY_RAW_MINUS = 1u << 0,
    KEY_RAW_PLUS = 1u << 1,
    KEY_RAW_ENTER = 1u << 2,
    KEY_RAW_ALL = 7u
};

typedef enum {
    KEY_EVENT_NONE,
    KEY_EVENT_SHORT,
    KEY_EVENT_LONG,
    KEY_EVENT_REPEAT
} KeyEventKind;

typedef struct {
    KeyEventKind kind;
    uint8_t key; /* One of KEY_RAW_MINUS/PLUS/ENTER. */
} KeyEvent;

typedef struct {
    uint16_t debounce_ms;
    uint16_t enter_long_ms;
    uint16_t repeat_delay_ms;
    uint16_t repeat_period_ms;
} KeyTiming;

typedef struct {
    uint8_t candidate;
    uint8_t stable;
    uint32_t candidate_since_ms;
    uint32_t pressed_since_ms;
    uint32_t next_repeat_ms;
    bool enter_long_sent;
    bool suppress_until_release;
} KeyFilter;

/* Key timing defaults for debounce, long ENTER and bounded +/− repeat.
 * Holding a key repeats numeric changes without blocking the program loop. */
extern const KeyTiming key_timing_default;

/* All timestamps are monotonic milliseconds, modulo 2^32. Poll at 5–10 ms;
 * a delayed poll emits at most one event, preventing a burst after rendering. */
void key_filter_init(KeyFilter *filter, uint32_t now_ms,
                        uint8_t raw_pressed);
KeyEvent key_filter_poll(KeyFilter *filter,
                              const KeyTiming *timing,
                              uint32_t now_ms, uint8_t raw_pressed);

#endif

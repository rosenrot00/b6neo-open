#include "key_events.h"

const KeyTiming key_timing_default = {
    .debounce_ms = 5u,
    .enter_long_ms = 2000u,
    .repeat_delay_ms = 500u,
    .repeat_period_ms = 125u,
};

static KeyEvent event(KeyEventKind kind, uint8_t key)
{
    KeyEvent result = {kind, key};
    return result;
}

static bool single_key(uint8_t pressed)
{
    return pressed != 0u && (pressed & (uint8_t)(pressed - 1u)) == 0u;
}

static bool due(uint32_t now_ms, uint32_t deadline_ms)
{
    /* Valid for periods shorter than 2^31 ms, including timer wrap. */
    return (int32_t)(now_ms - deadline_ms) >= 0;
}

void key_filter_init(KeyFilter *filter, uint32_t now_ms,
                        uint8_t raw_pressed)
{
    if (!filter) return;
    filter->candidate = raw_pressed & KEY_RAW_ALL;
    filter->stable = filter->candidate;
    filter->candidate_since_ms = now_ms;
    filter->pressed_since_ms = now_ms;
    filter->next_repeat_ms = now_ms;
    filter->enter_long_sent = false;
    /* Ignore a key held during startup until it is fully released. */
    filter->suppress_until_release = filter->stable != 0u;
}

KeyEvent key_filter_poll(KeyFilter *filter,
                              const KeyTiming *timing,
                              uint32_t now_ms, uint8_t raw_pressed)
{
    KeyEvent none = event(KEY_EVENT_NONE, 0u);
    if (!filter || !timing || timing->debounce_ms == 0u ||
        timing->repeat_period_ms == 0u) return none;
    raw_pressed &= KEY_RAW_ALL;
    if (raw_pressed != filter->candidate) {
        filter->candidate = raw_pressed;
        filter->candidate_since_ms = now_ms;
        return none;
    }
    if (filter->candidate != filter->stable &&
        (uint32_t)(now_ms - filter->candidate_since_ms) >=
            timing->debounce_ms) {
        uint8_t old = filter->stable;
        uint8_t current = filter->candidate;
        filter->stable = current;
        if (current == 0u) {
            bool short_enter = old == KEY_RAW_ENTER &&
                               !filter->enter_long_sent &&
                               !filter->suppress_until_release;
            filter->suppress_until_release = false;
            filter->enter_long_sent = false;
            return short_enter ? event(KEY_EVENT_SHORT,
                                       KEY_RAW_ENTER) : none;
        }
        if (old != 0u || !single_key(current)) {
            filter->suppress_until_release = true;
            return none;
        }
        filter->pressed_since_ms = now_ms;
        filter->next_repeat_ms = now_ms + timing->repeat_delay_ms;
        filter->enter_long_sent = false;
        if (filter->suppress_until_release ||
            current == KEY_RAW_ENTER) return none;
        return event(KEY_EVENT_SHORT, current);
    }
    if (filter->candidate == filter->stable &&
        !filter->suppress_until_release &&
        filter->stable == KEY_RAW_ENTER &&
        !filter->enter_long_sent &&
        (uint32_t)(now_ms - filter->pressed_since_ms) >=
            timing->enter_long_ms) {
        filter->enter_long_sent = true;
        return event(KEY_EVENT_LONG, KEY_RAW_ENTER);
    }
    if (filter->candidate == filter->stable &&
        !filter->suppress_until_release &&
        (filter->stable == KEY_RAW_MINUS ||
         filter->stable == KEY_RAW_PLUS) &&
        due(now_ms, filter->next_repeat_ms)) {
        /* Schedule from now, not the old deadline: no backlog after a slow
         * frame render or temporarily paused input poll. */
        filter->next_repeat_ms = now_ms + timing->repeat_period_ms;
        return event(KEY_EVENT_REPEAT, filter->stable);
    }
    return none;
}

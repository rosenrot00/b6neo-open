#include "key_events.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

static void expect(KeyFilter *filter, uint32_t at, uint8_t raw,
                   KeyEventKind kind, uint8_t key)
{
    KeyEvent got = key_filter_poll(filter, &key_timing_default,
                                         at, raw);
    assert(got.kind == kind && got.key == key);
}

int main(void)
{
    KeyFilter f;
    key_filter_init(&f, 0u, 0u);
    /* A two-millisecond bounce is ignored; the next stable press is fast. */
    expect(&f, 10u, KEY_RAW_PLUS, KEY_EVENT_NONE, 0u);
    expect(&f, 12u, 0u, KEY_EVENT_NONE, 0u);
    expect(&f, 20u, KEY_RAW_PLUS, KEY_EVENT_NONE, 0u);
    expect(&f, 25u, KEY_RAW_PLUS, KEY_EVENT_SHORT,
           KEY_RAW_PLUS);
    expect(&f, 524u, KEY_RAW_PLUS, KEY_EVENT_NONE, 0u);
    expect(&f, 525u, KEY_RAW_PLUS, KEY_EVENT_REPEAT,
           KEY_RAW_PLUS);
    expect(&f, 649u, KEY_RAW_PLUS, KEY_EVENT_NONE, 0u);
    expect(&f, 650u, KEY_RAW_PLUS, KEY_EVENT_REPEAT,
           KEY_RAW_PLUS);
    expect(&f, 2000u, KEY_RAW_PLUS, KEY_EVENT_REPEAT,
           KEY_RAW_PLUS); /* One event, not accumulated backlog. */
    expect(&f, 2001u, 0u, KEY_EVENT_NONE, 0u);
    expect(&f, 2006u, 0u, KEY_EVENT_NONE, 0u);

    /* Short ENTER is delivered only on debounced release. */
    expect(&f, 2100u, KEY_RAW_ENTER, KEY_EVENT_NONE, 0u);
    expect(&f, 2105u, KEY_RAW_ENTER, KEY_EVENT_NONE, 0u);
    expect(&f, 2300u, 0u, KEY_EVENT_NONE, 0u);
    expect(&f, 2305u, 0u, KEY_EVENT_SHORT, KEY_RAW_ENTER);

    /* Long ENTER at 2000 ms suppresses the short release event. */
    expect(&f, 2400u, KEY_RAW_ENTER, KEY_EVENT_NONE, 0u);
    expect(&f, 2405u, KEY_RAW_ENTER, KEY_EVENT_NONE, 0u);
    expect(&f, 4404u, KEY_RAW_ENTER, KEY_EVENT_NONE, 0u);
    expect(&f, 4405u, KEY_RAW_ENTER, KEY_EVENT_LONG,
           KEY_RAW_ENTER);
    expect(&f, 4500u, 0u, KEY_EVENT_NONE, 0u);
    expect(&f, 4505u, 0u, KEY_EVENT_NONE, 0u);

    /* Pending release debounce must not turn a physically released ENTER
     * into a long event right at the threshold. */
    expect(&f, 4510u, KEY_RAW_ENTER, KEY_EVENT_NONE, 0u);
    expect(&f, 4515u, KEY_RAW_ENTER, KEY_EVENT_NONE, 0u);
    expect(&f, 6514u, 0u, KEY_EVENT_NONE, 0u);
    expect(&f, 6515u, 0u, KEY_EVENT_NONE, 0u);
    expect(&f, 6519u, 0u, KEY_EVENT_SHORT, KEY_RAW_ENTER);

    /* A chord never produces a spurious single-key action. */
    expect(&f, 6600u, KEY_RAW_PLUS | KEY_RAW_MINUS,
           KEY_EVENT_NONE, 0u);
    expect(&f, 6605u, KEY_RAW_PLUS | KEY_RAW_MINUS,
           KEY_EVENT_NONE, 0u);
    expect(&f, 7700u, KEY_RAW_PLUS | KEY_RAW_MINUS,
           KEY_EVENT_NONE, 0u);
    expect(&f, 7800u, 0u, KEY_EVENT_NONE, 0u);
    expect(&f, 7805u, 0u, KEY_EVENT_NONE, 0u);

    /* The updater may launch the app while + and - are still held. Once
     * both are released, normal navigation must recover without reboot. */
    key_filter_init(&f, 0u, KEY_RAW_PLUS | KEY_RAW_MINUS);
    expect(&f, 10u, 0u, KEY_EVENT_NONE, 0u);
    expect(&f, 15u, 0u, KEY_EVENT_NONE, 0u);
    expect(&f, 20u, KEY_RAW_MINUS, KEY_EVENT_NONE, 0u);
    expect(&f, 25u, KEY_RAW_MINUS, KEY_EVENT_SHORT,
           KEY_RAW_MINUS);
    expect(&f, 30u, 0u, KEY_EVENT_NONE, 0u);
    expect(&f, 35u, 0u, KEY_EVENT_NONE, 0u);

    /* A raw ENTER stop inside the regulator resets the filter while the
     * button is held. Its release must not request a second START. */
    key_filter_init(&f, 100u, KEY_RAW_ENTER);
    expect(&f, 110u, KEY_RAW_ENTER, KEY_EVENT_NONE, 0u);
    expect(&f, 120u, 0u, KEY_EVENT_NONE, 0u);
    expect(&f, 125u, 0u, KEY_EVENT_NONE, 0u);
    expect(&f, 130u, KEY_RAW_ENTER, KEY_EVENT_NONE, 0u);
    expect(&f, 135u, KEY_RAW_ENTER, KEY_EVENT_NONE, 0u);
    expect(&f, 140u, 0u, KEY_EVENT_NONE, 0u);
    expect(&f, 145u, 0u, KEY_EVENT_SHORT, KEY_RAW_ENTER);

    /* Unsigned elapsed and deadline comparisons work across millisecond
     * counter wrap, provided polling gaps stay under 2^31 ms. */
    key_filter_init(&f, UINT32_MAX - 10u, 0u);
    expect(&f, UINT32_MAX - 8u, KEY_RAW_MINUS,
           KEY_EVENT_NONE, 0u);
    expect(&f, UINT32_MAX - 3u, KEY_RAW_MINUS,
           KEY_EVENT_SHORT, KEY_RAW_MINUS);
    expect(&f, 495u, KEY_RAW_MINUS,
           KEY_EVENT_NONE, 0u);
    expect(&f, 496u, KEY_RAW_MINUS,
           KEY_EVENT_REPEAT, KEY_RAW_MINUS);

    puts("key debounce, long ENTER, bounded repeat and wrap passed");
    return 0;
}

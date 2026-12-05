#include "buzzer.h"
#include "clock.h"

#include <stdbool.h>
#include <stdint.h>

/* TIMER1 channel 0 drives the buzzer on PA0. The normal key tone is 2700 Hz
 * for 50 ms. Volume changes the compare duty, and Low also halves the
 * duration. */
enum {
    RCU_APB1RST = 0x40021010u,
    RCU_APB1EN = 0x4002101Cu,
    RCU_APB2EN = 0x40021018u,
    GPIOA_CTL0 = 0x40010800u,
    GPIOA_BOP = 0x40010810u,
    TIMER1 = 0x40000000u,
    TIMER_CTL0 = 0x00u,
    TIMER_SWEVG = 0x14u,
    TIMER_CHCTL0 = 0x18u,
    TIMER_CHCTL2 = 0x20u,
    TIMER_PSC = 0x28u,
    TIMER_CAR = 0x2Cu,
    TIMER_CH0CV = 0x34u,
    TIMER1_RCU_BIT = 1u,
    GPIOA_RCU_BIT = 1u << 2u,
    PA0 = 1u,
    INITIAL_PERIOD = 383u,
    KEY_PERIOD = 1000000u / 2700u,
    REPEAT_PAUSE_MS = 30000u
};

#ifdef KEY_SOUND_TEST
extern uint32_t key_sound_test_read(uint32_t address);
extern void key_sound_test_write(uint32_t address, uint32_t value);
static uint32_t read32(uint32_t address)
{ return key_sound_test_read(address); }
static void write32(uint32_t address, uint32_t value)
{ key_sound_test_write(address, value); }
#else
static uint32_t read32(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }
static void write32(uint32_t address, uint32_t value)
{ *(volatile uint32_t *)(uintptr_t)address = value; }
#endif

static bool ready;
static bool playing;
static uint32_t started_ms;
static uint16_t length_ms;

typedef struct {
    uint16_t period, duration_ms;
} Tone;

#define TONE(hz, ms) {1000000u / (hz), (ms)}
#define GAP(ms) {0u, (ms)}
static const Tone charge_start[] = {TONE(2349, 80), GAP(35), TONE(2960, 140), GAP(0)};
static const Tone discharge_start[] = {TONE(3136, 80), GAP(35), TONE(2349, 140), GAP(0)};
static const Tone storage_start[] = {TONE(2637, 80), GAP(35), TONE(2637, 140), GAP(0)};
static const Tone complete[] = {
    TONE(2093, 90), GAP(30), TONE(2637, 90), GAP(30), TONE(3136, 240), GAP(0)
};
static const Tone stopped[] = {TONE(2093, 130), GAP(0)};
static const Tone fault[] = {TONE(2960, 90), GAP(75), TONE(2960, 185), GAP(0)};
#undef TONE
#undef GAP

static const Tone *next_tone;
static const Tone *repeat_from;
static KeySoundLevel program_level;

static void pa0_low_output(void)
{
    write32(GPIOA_BOP, PA0 << 16u);
    write32(GPIOA_CTL0, (read32(GPIOA_CTL0) & ~15u) | 2u);
}

void key_sound_init(void)
{
    ready = false;
    playing = false;
    next_tone = repeat_from = 0;
    write32(RCU_APB2EN, read32(RCU_APB2EN) | GPIOA_RCU_BIT);
    write32(RCU_APB1EN, read32(RCU_APB1EN) | TIMER1_RCU_BIT);
    (void)read32(RCU_APB1EN);
    pa0_low_output();

    uint32_t reset = read32(RCU_APB1RST);
    write32(RCU_APB1RST, reset | TIMER1_RCU_BIT);
    write32(RCU_APB1RST, reset & ~TIMER1_RCU_BIT);
    write32(TIMER1 + TIMER_CTL0, 0u);
    write32(TIMER1 + TIMER_CHCTL2, 0u);
    write32(TIMER1 + TIMER_CHCTL0, 0x60u); /* PWM mode 0. */
    write32(TIMER1 + TIMER_PSC, board_timer3_prescaler());
    write32(TIMER1 + TIMER_CAR, INITIAL_PERIOD);
    write32(TIMER1 + TIMER_CH0CV, 0u);
    write32(TIMER1 + TIMER_SWEVG, 1u);
    /* Configure the PA0 alternate function before starting a tone. Leave the
     * channel and counter disabled during initialization. */
    write32(GPIOA_CTL0, (read32(GPIOA_CTL0) & ~15u) | 11u);
    ready = true;
}

static void pwm_stop(void)
{
    write32(TIMER1 + TIMER_CHCTL2, 0u);
    write32(TIMER1 + TIMER_CTL0, 0u);
    write32(TIMER1 + TIMER_CH0CV, 0u);
}

void key_sound_stop(void)
{
    if (ready && playing) pwm_stop();
    playing = false;
    next_tone = repeat_from = 0;
}

static void play_tone(Tone tone, KeySoundLevel level, uint32_t now_ms)
{
    if (tone.period == 0u) {
        pwm_stop();
    } else {
        static const uint8_t duty_percent[] = {0u, 2u, 5u, 10u};
        /* Load period and compare values before enabling the channel and
         * starting the counter. */
        write32(TIMER1 + TIMER_CAR, tone.period);
        write32(TIMER1 + TIMER_CH0CV,
                (uint32_t)tone.period * duty_percent[(unsigned)level] / 100u);
        write32(TIMER1 + TIMER_CHCTL2, 1u);
        write32(TIMER1 + TIMER_CTL0, 1u);
    }
    started_ms = now_ms;
    length_ms = tone.duration_ms;
    playing = true;
}

uint32_t key_sound_start(KeySoundLevel level, uint32_t now_ms)
{
    if (!ready) return 0u;
    if (repeat_from) key_sound_stop();
    if (level <= KEY_SOUND_OFF || level > KEY_SOUND_HIGH || next_tone) return 0u;
    const Tone tone = {KEY_PERIOD, level == KEY_SOUND_LOW ? 25u : 50u};
    play_tone(tone, level, now_ms);
    return tone.duration_ms;
}

void program_sound_start(ProgramSound sound, KeySoundLevel level,
                         bool repeat, uint32_t now_ms)
{
    static const Tone *const patterns[] = {
        0, charge_start, discharge_start, storage_start, complete, stopped, fault
    };
    if (!ready || sound <= PROGRAM_SOUND_NONE || sound > PROGRAM_SOUND_FAULT) return;
    key_sound_stop();
    if (level <= KEY_SOUND_OFF || level > KEY_SOUND_HIGH) return;
    const Tone *first = patterns[sound];
    program_level = level;
    next_tone = first + 1;
    if (sound == PROGRAM_SOUND_COMPLETE && repeat) repeat_from = first;
    play_tone(*first, level, now_ms);
}

void key_sound_tick(uint32_t now_ms)
{
    if (!playing || (uint32_t)(now_ms - started_ms) < length_ms) return;
    if (next_tone && next_tone->duration_ms) {
        play_tone(*next_tone++, program_level, now_ms);
    } else if (repeat_from) {
        next_tone = repeat_from;
        play_tone((Tone){0u, REPEAT_PAUSE_MS}, program_level, now_ms);
    } else {
        key_sound_stop();
    }
}

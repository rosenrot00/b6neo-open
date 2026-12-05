#ifndef BUZZER_H
#define BUZZER_H

#include <stdbool.h>
#include <stdint.h>

/* Keys and program signals use the same four volume levels. */
typedef enum {
    KEY_SOUND_OFF = 0,
    KEY_SOUND_LOW = 1,
    KEY_SOUND_MID = 2,
    KEY_SOUND_HIGH = 3
} KeySoundLevel;

typedef enum {
    PROGRAM_SOUND_NONE = 0,
    PROGRAM_SOUND_CHARGE_START,
    PROGRAM_SOUND_DISCHARGE_START,
    PROGRAM_SOUND_STORAGE_START,
    PROGRAM_SOUND_COMPLETE,
    PROGRAM_SOUND_STOPPED,
    PROGRAM_SOUND_FAULT
} ProgramSound;

/* Only TIMER1 channel 0 / PA0 is used. Call init after clock setup. */
void key_sound_init(void);
/* Return the duration of the tone, or zero if the buzzer stays silent. */
uint32_t key_sound_start(KeySoundLevel level, uint32_t now_ms);
void program_sound_start(ProgramSound sound, KeySoundLevel level,
                         bool repeat, uint32_t now_ms);
void key_sound_tick(uint32_t now_ms);
void key_sound_stop(void);

#endif

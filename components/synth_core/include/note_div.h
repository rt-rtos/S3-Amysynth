#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NOTE_DIV_PPQ 48

typedef enum {
    NOTE_DIV_4BAR  = 0,
    NOTE_DIV_2BAR  = 1,
    NOTE_DIV_1_1   = 2,
    NOTE_DIV_1_2   = 3,
    NOTE_DIV_1_4   = 4,
    NOTE_DIV_1_8   = 5,
    NOTE_DIV_1_16  = 6,
    NOTE_DIV_1_32  = 7,
    NOTE_DIV_1_2T  = 8,
    NOTE_DIV_1_4T  = 9,
    NOTE_DIV_1_8T  = 10,
    NOTE_DIV_1_16T = 11,
    NOTE_DIV_1_32T = 12,
    NOTE_DIV_1_2D  = 13,
    NOTE_DIV_1_4D  = 14,
    NOTE_DIV_1_8D  = 15,
    NOTE_DIV_1_16D = 16,
    NOTE_DIV_1_32D = 17,
    NOTE_DIV_8BAR  = 18,
    NOTE_DIV_16BAR = 19,
    NOTE_DIV_COUNT
} note_div_t;

#define NOTE_DIV_STD_COUNT NOTE_DIV_8BAR

uint16_t note_div_ticks(note_div_t div);
const char *note_div_label(note_div_t div);
note_div_t note_div_lfo_picker_step(note_div_t div, int direction);

static inline float note_div_hz(note_div_t div, float bpm)
{
    const float ticks_per_second_per_bpm = NOTE_DIV_PPQ / 60.0f;
    return ticks_per_second_per_bpm * bpm / (float)note_div_ticks(div);
}

static inline float note_div_ms(note_div_t div, float bpm)
{
    const float ms_per_tick_at_1_bpm = 60000.0f / NOTE_DIV_PPQ;
    return ms_per_tick_at_1_bpm * (float)note_div_ticks(div) / bpm;
}

#ifdef __cplusplus
}
#endif

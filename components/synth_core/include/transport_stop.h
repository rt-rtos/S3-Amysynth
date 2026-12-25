#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    TSTOP_LET_RING = 0,
    TSTOP_CUT,
    TSTOP_CUT_AT_QUARTER_NOTE,
    TSTOP_FADE,
    TSTOP_MODE_COUNT
} tstop_mode_t;
_Static_assert(TSTOP_LET_RING == 0 && TSTOP_CUT == 1 && TSTOP_CUT_AT_QUARTER_NOTE == 2 && TSTOP_FADE == 3,
               "saved in projects");

typedef enum {
    TSTOP_FADE_QUARTER_NOTE = 0,
    TSTOP_FADE_1_BAR,
    TSTOP_FADE_2_BARS,
    TSTOP_FADE_4_BARS,
    TSTOP_FADE_COUNT
} tstop_fade_t;
_Static_assert(TSTOP_FADE_QUARTER_NOTE == 0 && TSTOP_FADE_1_BAR == 1 &&
               TSTOP_FADE_2_BARS == 2 && TSTOP_FADE_4_BARS == 3, "saved in projects");

typedef struct {
    uint8_t mode;
    uint8_t fade_idx;
} transport_stop_params_t;

void         transport_stop_file_defaults(transport_stop_params_t *out);

tstop_mode_t transport_stop_get_mode(void);
void         transport_stop_set_mode(uint8_t mode);
uint8_t      transport_stop_get_fade_idx(void);
void         transport_stop_set_fade_idx(uint8_t idx);
uint32_t     transport_stop_fade_ticks(uint8_t idx);
bool         transport_stop_is_armed(void);

void transport_set_playing(bool playing);
void transport_stop_press(void);
void transport_stop_play_press(void);
void transport_stop_service(void);
void transport_stop_reset(void);

#pragma once

#include "u8g2.h"
#include "seq_model.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UI_MODE_SEQUENCER = 0,
    UI_MODE_ARP       = 1,
    UI_MODE_DRONE     = 2,
    UI_MODE_PROG      = 3,
    UI_MODE_FM        = 5,
    UI_MODE_DEV       = 7,
    UI_MODE_WT        = 8,
    UI_MODE_MIXER     = 9,
    UI_MODE_DROP      = 10,
} ui_mode_t;

#define DISPLAY_BANNER_NOT_FM       0xFF
#define DISPLAY_BANNER_ALGO_CUSTOM  0xFE
#define DISPLAY_BANNER_SOLO_ON      0xFD
#define DISPLAY_BANNER_SOLO_OFF     0xFC
#define DISPLAY_BANNER_SOLO_CLEARED 0xFB

typedef struct {
    seq_layer_t layers[SEQ_MAX_LAYERS];
    uint8_t     num_layers;
    uint8_t     active_layer_idx;
    uint8_t     current_step;
    bool        playing;
    uint8_t     selected_track;
    uint8_t     selected_step;
    bool        pitch_edit_held;
    bool        patch_select_held;
    bool        drum_pcm;
    uint8_t     banner_frames_left;
    uint8_t     banner_code;

    ui_mode_t   ui_mode;
    bool        menu_open;
    uint8_t     menu_cursor;
    bool        menu_editing;
} synth_ui_state_t;

void display_seq_draw_frame(u8g2_t *u8g2, const synth_ui_state_t *state, uint16_t bpm);

const char *display_drum_track_label(uint8_t track);

#ifdef __cplusplus
}
#endif

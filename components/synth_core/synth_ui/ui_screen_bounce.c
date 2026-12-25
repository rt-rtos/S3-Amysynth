#include "sdkconfig.h"
#include "synth_ui/synth_ui_internal.h"
#include "synth_ui/ui_menu_row.h"
#include "sequencer_core.h"
#include "custompatches/clip_bounce.h"
#include "custompatches/clip_player.h"
#include "custompatches/sample_rec.h"
#include "synth_slots.h"
#include "seq_clamp.h"
#include <stdio.h>

typedef enum {
    CLIP_ROW_PLAY = 0,
    CLIP_ROW_LEVEL,
    CLIP_ROW_TEMPO,
    CLIP_ROW_CLEAR,
    CLIP_ROW_KIND_COUNT
} clip_row_kind_t;

enum {
    BOUNCE_ROW_SLOT = 0,
    BOUNCE_ROW_MAX_BARS,
    BOUNCE_ROW_FORMAT,
    BOUNCE_ROW_TAIL,
    BOUNCE_ROW_AFTER,
    BOUNCE_ROW_MEM,
    BOUNCE_ROW_REC,
    BOUNCE_ROW_CANCEL,
    BOUNCE_ROW_UNDO,
    BOUNCE_ROW_FIRST_CLIP,
    BOUNCE_ROW_SAMPLE = BOUNCE_ROW_FIRST_CLIP + CLIP_ROW_KIND_COUNT * CLIP_SLOT_COUNT,
    BOUNCE_ROW_SAMPLE_CANCEL,
    BOUNCE_ROW_BACK,
    BOUNCE_ROW_COUNT
};

#define MEM_SHOWN_MAX_KB    9999u
#define CLIP_LEVEL_STEP_PCT 5
#define CLIP_LEVEL_MAX_PCT  100

static menu_item_view_t s_items[BOUNCE_ROW_COUNT];

static uint8_t s_target_slot = 0;
static char    s_start_error[MENU_VALUE_LEN];
static char    s_sample_error[MENU_VALUE_LEN];

static uint8_t clip_row_index(uint8_t slot, clip_row_kind_t kind)
{
    return (uint8_t)(BOUNCE_ROW_FIRST_CLIP + slot * CLIP_ROW_KIND_COUNT + kind);
}

static bool is_clip_row(uint8_t idx)
{
    return idx >= BOUNCE_ROW_FIRST_CLIP && idx < BOUNCE_ROW_SAMPLE;
}

static uint8_t slot_of_clip_row(uint8_t idx)
{
    return (uint8_t)((idx - BOUNCE_ROW_FIRST_CLIP) / CLIP_ROW_KIND_COUNT);
}

static clip_row_kind_t kind_of_clip_row(uint8_t idx)
{
    return (clip_row_kind_t)((idx - BOUNCE_ROW_FIRST_CLIP) % CLIP_ROW_KIND_COUNT);
}

static int max_bars_choice_index(uint8_t max_bars)
{
    for (int i = 0; i < CLIP_BOUNCE_MAX_BARS_CHOICE_COUNT; i++) {
        if (clip_bounce_max_bars_choices[i] == max_bars) return i;
    }
    return 0;
}

const char *bounce_menu_title(void)
{
    return "BOUNCE";
}

static const char *slot_state_text(uint8_t slot)
{
    switch (clip_player_slot_state(slot)) {
        case CLIP_SLOT_ALLOCATED: return "used";
        case CLIP_SLOT_CLEARING:  return "...";
        case CLIP_SLOT_EMPTY:
        default:                  return "empty";
    }
}

static const char *tail_text(clip_tail_t tail)
{
    switch (tail) {
        case CLIP_TAIL_NONE: return "Off";
        case CLIP_TAIL_BEAT: return "Beat";
        case CLIP_TAIL_BAR:
        default:             return "Bar";
    }
}

static void build_shape_rows(void)
{
    clip_bounce_settings_t shape;
    clip_bounce_get_settings(&shape);

    menu_row_set(&s_items[BOUNCE_ROW_SLOT], "Slot", "%u %s",
                 s_target_slot + 1u, slot_state_text(s_target_slot));
    menu_row_set(&s_items[BOUNCE_ROW_MAX_BARS], "Max", "%u %s",
                 shape.max_bars, (shape.max_bars == 1) ? "bar" : "bars");
    menu_row_set(&s_items[BOUNCE_ROW_FORMAT], "Fmt", shape.stereo ? "Stereo" : "Mono");
    menu_row_set(&s_items[BOUNCE_ROW_TAIL], "Tail", "%s", tail_text(shape.tail));
    menu_row_set(&s_items[BOUNCE_ROW_AFTER], "After",
                 (shape.sources_after == CLIP_SOURCES_CLEARED) ? "Clear" : "Mute");
    menu_row_set(&s_items[BOUNCE_ROW_MEM], "Mem", "%u KB %s",
                 (unsigned)SEQ_CLAMP_U32(clip_bounce_bytes_for(&shape) / 1024u, 0, MEM_SHOWN_MAX_KB),
                 clip_bounce_fits(&shape) ? "ok" : "full");
}

static void build_rec_row(void)
{
    menu_item_view_t *row = &s_items[BOUNCE_ROW_REC];
    switch (clip_bounce_get_state()) {
        case CLIP_BOUNCE_ARMED:
            menu_row_set(row, "Rec", "Waiting");
            break;
        case CLIP_BOUNCE_RECORDING:
            menu_row_set(row, "Rec", "%s %u/%u", clip_bounce_stop_is_pending() ? "End" : "Rec",
                         clip_bounce_bars_done(), clip_bounce_bars_total());
            break;
        case CLIP_BOUNCE_TAIL:
            menu_row_set(row, "Rec", "Tail");
            break;
        case CLIP_BOUNCE_READY:
            menu_row_set(row, "Rec", "Done");
            break;
        case CLIP_BOUNCE_IDLE:
        default:
            menu_row_set(row, "Rec", "%s", (s_start_error[0] != '\0') ? s_start_error : "Start");
            break;
    }
}

static const char *clip_playback_text(uint8_t slot)
{
    if (clip_player_slot_state(slot) != CLIP_SLOT_ALLOCATED) return "empty";
    return clip_player_get_unmuted(slot) ? "Play" : "Mute";
}

static void build_clip_rows(uint8_t slot)
{
    const unsigned clip_number = slot + 1u;
    char label[MENU_LABEL_LEN];

    snprintf(label, sizeof(label), "Clip %u", clip_number);
    menu_row_set(&s_items[clip_row_index(slot, CLIP_ROW_PLAY)], label, "%s", clip_playback_text(slot));

    snprintf(label, sizeof(label), "Clip %u Lvl", clip_number);
    menu_row_set(&s_items[clip_row_index(slot, CLIP_ROW_LEVEL)], label, "%u%%",
                 clip_player_get_level(slot));

    snprintf(label, sizeof(label), "Clip %u Tempo", clip_number);
    menu_row_set(&s_items[clip_row_index(slot, CLIP_ROW_TEMPO)], label,
                 (clip_player_get_tempo_mode(slot) == CLIP_TEMPO_VARI) ? "Vari" : "Stretch");

    snprintf(label, sizeof(label), "Clip %u Clr", clip_number);
    menu_row_set_action(&s_items[clip_row_index(slot, CLIP_ROW_CLEAR)], label);
}

static void build_sample_row(void)
{
    menu_item_view_t *row = &s_items[BOUNCE_ROW_SAMPLE];
    switch (sample_rec_get_state()) {
        case SAMPLE_REC_ARMED:
            menu_row_set(row, "Sample", "Rec!");
            break;
        case SAMPLE_REC_RECORDING:
            menu_row_set(row, "Sample", "Rec %u%%", sample_rec_get_progress_pct());
            break;
        case SAMPLE_REC_READY:
            menu_row_set(row, "Sample", "Assign?");
            break;
        case SAMPLE_REC_IDLE:
        default:
            if (s_sample_error[0] != '\0') menu_row_set(row, "Sample", "%s", s_sample_error);
            else menu_row_set(row, "Sample", "Arm T%u", ui_state.selected_track + 1u);
            break;
    }
}

const menu_item_view_t *bounce_menu_build_items(void)
{
    build_shape_rows();
    build_rec_row();
    menu_row_set_action(&s_items[BOUNCE_ROW_CANCEL], "Cancel");
    menu_row_set_action(&s_items[BOUNCE_ROW_UNDO], "Undo bounce");
    for (uint8_t slot = 0; slot < CLIP_SLOT_COUNT; slot++) build_clip_rows(slot);
    build_sample_row();
    menu_row_set_action(&s_items[BOUNCE_ROW_SAMPLE_CANCEL], "Smp Cancel");
    menu_row_set_action(&s_items[BOUNCE_ROW_BACK], "< Back");
    return s_items;
}

uint8_t bounce_menu_item_count(void)
{
    return BOUNCE_ROW_COUNT;
}

bool bounce_menu_item_is_back(uint8_t idx)
{
    return idx == BOUNCE_ROW_BACK;
}

bool bounce_menu_item_is_value(uint8_t idx)
{
    switch (idx) {
        case BOUNCE_ROW_SLOT:
        case BOUNCE_ROW_MAX_BARS:
        case BOUNCE_ROW_FORMAT:
        case BOUNCE_ROW_TAIL:
        case BOUNCE_ROW_AFTER:
            return true;
        default:
            return is_clip_row(idx) && kind_of_clip_row(idx) != CLIP_ROW_CLEAR;
    }
}

static const char *start_failure_reason(void)
{
    clip_bounce_settings_t shape;
    clip_bounce_get_settings(&shape);
    if (clip_player_slot_state(s_target_slot) != CLIP_SLOT_EMPTY) return "slot used";
    if (!sequencer_core_get_playing())                            return "play first";
    if (!clip_bounce_fits(&shape))                                return "no room";
    return "failed";
}

static void start_bounce(void)
{
    s_start_error[0] = '\0';
    if (!clip_bounce_start(s_target_slot))
        snprintf(s_start_error, sizeof(s_start_error), "%s", start_failure_reason());
}

static void click_rec_row(void)
{
    switch (clip_bounce_get_state()) {
        case CLIP_BOUNCE_IDLE:      start_bounce();       break;
        case CLIP_BOUNCE_ARMED:     clip_bounce_cancel(); break;
        case CLIP_BOUNCE_RECORDING: clip_bounce_stop();   break;
        default:                    break;
    }
}

static void arm_sample_on_selected_track(void)
{
    uint8_t layer = ui_state.active_layer_idx;
    if (ui_state.layers[layer].type != SEQ_LAYER_DRUM) {
        snprintf(s_sample_error, sizeof(s_sample_error), "drum layer?");
    } else if (!sample_rec_arm(layer, ui_state.selected_track)) {
        snprintf(s_sample_error, sizeof(s_sample_error), "failed");
    }
}

static void click_sample_row(void)
{
    s_sample_error[0] = '\0';
    switch (sample_rec_get_state()) {
        case SAMPLE_REC_IDLE:  arm_sample_on_selected_track(); break;
        case SAMPLE_REC_ARMED: sample_rec_start();             break;
        case SAMPLE_REC_READY: sample_rec_assign();            break;
        default:               break;
    }
}

static void cancel_sample(void)
{
    s_sample_error[0] = '\0';
    sample_rec_cancel();
}

static void clear_clip(uint8_t slot)
{
    if (clip_player_slot_state(slot) != CLIP_SLOT_EMPTY) clip_player_clear(slot);
}

bool bounce_menu_handle_click(uint8_t idx)
{
    if (bounce_menu_item_is_value(idx)) {
        bool now_editing = !ui_state.menu_editing;
        return now_editing;
    }
    switch (idx) {
        case BOUNCE_ROW_REC:           click_rec_row();            break;
        case BOUNCE_ROW_CANCEL:        clip_bounce_cancel();       break;
        case BOUNCE_ROW_UNDO:          clip_bounce_request_undo(); break;
        case BOUNCE_ROW_SAMPLE:        click_sample_row();         break;
        case BOUNCE_ROW_SAMPLE_CANCEL: cancel_sample();            break;
        default:
            if (is_clip_row(idx)) clear_clip(slot_of_clip_row(idx));
            break;
    }
    return false;
}

static void edit_shape_row(uint8_t idx, int delta)
{
    clip_bounce_settings_t shape;
    clip_bounce_get_settings(&shape);
    switch (idx) {
        case BOUNCE_ROW_MAX_BARS: {
            int choice = max_bars_choice_index(shape.max_bars) + delta;
            shape.max_bars = clip_bounce_max_bars_choices[
                SEQ_CLAMP_INT(choice, 0, CLIP_BOUNCE_MAX_BARS_CHOICE_COUNT - 1)];
            break;
        }
        case BOUNCE_ROW_FORMAT:
            shape.stereo = !shape.stereo;
            break;
        case BOUNCE_ROW_TAIL:
            shape.tail = (clip_tail_t)SEQ_CLAMP_INT((int)shape.tail + delta,
                                                    CLIP_TAIL_NONE, CLIP_TAIL_BAR);
            break;
        case BOUNCE_ROW_AFTER:
            shape.sources_after = (shape.sources_after == CLIP_SOURCES_CLEARED) ? CLIP_SOURCES_MUTED
                                                                                : CLIP_SOURCES_CLEARED;
            break;
        default:
            return;
    }
    clip_bounce_set_settings(&shape);
}

static void edit_clip_row(uint8_t slot, clip_row_kind_t kind, int delta)
{
    switch (kind) {
        case CLIP_ROW_PLAY:
            if (clip_player_slot_state(slot) == CLIP_SLOT_ALLOCATED)
                clip_player_set_unmuted(slot, !clip_player_get_unmuted(slot));
            break;
        case CLIP_ROW_LEVEL: {
            int level_pct = (int)clip_player_get_level(slot) + delta * CLIP_LEVEL_STEP_PCT;
            clip_player_set_level(slot, SEQ_CLAMP_U8(level_pct, 0, CLIP_LEVEL_MAX_PCT));
            break;
        }
        case CLIP_ROW_TEMPO: {
            bool is_vari = (clip_player_get_tempo_mode(slot) == CLIP_TEMPO_VARI);
            clip_player_set_tempo_mode(slot, is_vari ? CLIP_TEMPO_STRETCH : CLIP_TEMPO_VARI);
            break;
        }
        default:
            break;
    }
}

void bounce_menu_edit_value(uint8_t idx, int delta)
{
    if (delta == 0) return;
    if (idx == BOUNCE_ROW_SLOT) {
        s_target_slot = SEQ_CLAMP_U8((int)s_target_slot + delta, 0, CLIP_SLOT_COUNT - 1);
    } else if (is_clip_row(idx)) {
        edit_clip_row(slot_of_clip_row(idx), kind_of_clip_row(idx), delta);
    } else {
        edit_shape_row(idx, delta);
    }
}

void bounce_menu_reset(void)
{
    s_start_error[0] = '\0';
    s_sample_error[0] = '\0';
}

static bool bounce_changed_since_last_poll(void)
{
    static clip_bounce_state_t s_seen_state = CLIP_BOUNCE_IDLE;
    static uint8_t             s_seen_bars_done;
    static bool                s_seen_stop_set;

    clip_bounce_state_t state     = clip_bounce_get_state();
    uint8_t             bars_done = clip_bounce_bars_done();
    bool                stop_set  = clip_bounce_stop_is_pending();
    bool changed = state != s_seen_state || bars_done != s_seen_bars_done
                || stop_set != s_seen_stop_set;
    s_seen_state     = state;
    s_seen_bars_done = bars_done;
    s_seen_stop_set  = stop_set;
    return changed;
}

static bool clip_changed_since_last_poll(uint8_t slot)
{
    static clip_slot_state_t s_seen_state[CLIP_SLOT_COUNT];
    static bool              s_seen_playing[CLIP_SLOT_COUNT];

    clip_slot_state_t state   = clip_player_slot_state(slot);
    bool              playing = clip_player_get_unmuted(slot);
    bool changed = state != s_seen_state[slot] || playing != s_seen_playing[slot];
    s_seen_state[slot]   = state;
    s_seen_playing[slot] = playing;
    return changed;
}

static bool sampler_changed_since_last_poll(void)
{
    static sample_rec_state_t s_seen_state = SAMPLE_REC_IDLE;
    static uint8_t            s_seen_progress_pct;

    sample_rec_state_t state        = sample_rec_get_state();
    uint8_t            progress_pct = sample_rec_get_progress_pct();
    bool changed = state != s_seen_state || progress_pct != s_seen_progress_pct;
    s_seen_state        = state;
    s_seen_progress_pct = progress_pct;
    return changed;
}

void bounce_menu_service(void)
{
    if (!menu_bounce_page_open()) return;

    bool changed = bounce_changed_since_last_poll();
    for (uint8_t slot = 0; slot < CLIP_SLOT_COUNT; slot++) {
        if (clip_changed_since_last_poll(slot)) changed = true;
    }
    if (sampler_changed_since_last_poll()) changed = true;

    if (changed) ui_force_redraw = true;
}

#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "drop_core.h"
#include "sequencer_core.h"
#include "sequencer.h"
#include "patch_names.h"
#include "seq_clamp.h"
#include "quantizer.h"
#include <string.h>

_Static_assert(DROP_VIEW_COLS == DROP_COLS && DROP_VIEW_ROWS == DROP_ROWS &&
               DROP_VIEW_CELL_W == DROP_CELL_W_PX && DROP_VIEW_CELL_H == DROP_CELL_H_PX &&
               DROP_VIEW_SEGS == DROP_SEG_MAX && DROP_VIEW_BALLS == DROP_VIEW_BALLS_MAX,
               "display_drop.h mirrors drop_core.h");

#define ROOT_NOTE_MAX              127
#define SPLIT_RATIO_DEFAULT_PCT    50
#define SPLIT_RATIO_PCT_PER_DETENT 5

typedef struct {
    bool held;
    bool turned_while_held;
    bool long_pressed;
} button_hold_t;

static uint8_t       s_cursor  = DROP_CUR_ENABLE;
static bool          s_editing = false;
static button_hold_t s_buttons[DROP_BUTTON_COUNT];

enum {
    SCALE_CHOICE_GLOBAL = 0,
    SCALE_CHOICE_CHORD,
    SCALE_CHOICE_FIRST_OWN
};

static const char *const s_short_name_by_scale_index[] = {
    [QUANTIZER_SCALE_CHROMATIC]        = "CHRM",
    [QUANTIZER_SCALE_MAJOR]            = "MAJ",
    [QUANTIZER_SCALE_NATURAL_MINOR]    = "MIN",
    [QUANTIZER_SCALE_DORIAN]           = "DOR",
    [QUANTIZER_SCALE_PHRYGIAN]         = "PHRY",
    [QUANTIZER_SCALE_LYDIAN]           = "LYD",
    [QUANTIZER_SCALE_MIXOLYDIAN]       = "MIXO",
    [QUANTIZER_SCALE_MINOR_PENTATONIC] = "mPNT",
    [QUANTIZER_SCALE_MAJOR_PENTATONIC] = "MPNT",
    [QUANTIZER_SCALE_HARMONIC_MINOR]   = "HMIN",
    [QUANTIZER_SCALE_LOCRIAN]          = "LOCR",
    [QUANTIZER_SCALE_WHOLE_TONE]       = "WHOL",
};
#define SHORT_NAME_COUNT \
    (sizeof(s_short_name_by_scale_index) / sizeof(s_short_name_by_scale_index[0]))

static int current_scale_choice(void)
{
    switch (drop_get_quant_mode()) {
        case ARP_QUANT_GLOBAL: return SCALE_CHOICE_GLOBAL;
        case ARP_QUANT_CHORD:  return SCALE_CHOICE_CHORD;
        default:               return SCALE_CHOICE_FIRST_OWN + (int)drop_get_scale();
    }
}

static void step_scale_choice(int dir)
{
    int last   = SCALE_CHOICE_FIRST_OWN + QUANTIZER_SCALE_COUNT - 1;
    int choice = SEQ_CLAMP_INT(current_scale_choice() + dir, 0, last);
    if (choice == SCALE_CHOICE_GLOBAL) {
        drop_set_quant_mode(ARP_QUANT_GLOBAL);
    } else if (choice == SCALE_CHOICE_CHORD) {
        drop_set_quant_mode(ARP_QUANT_CHORD);
    } else {
        drop_set_scale((uint8_t)(choice - SCALE_CHOICE_FIRST_OWN));
        drop_set_quant_mode(ARP_QUANT_OWN);
    }
}

static const char *current_scale_label(void)
{
    int choice = current_scale_choice();
    if (choice == SCALE_CHOICE_GLOBAL) return "GLOB";
    if (choice == SCALE_CHOICE_CHORD)  return "CHRD";
    unsigned scale_index = (unsigned)(choice - SCALE_CHOICE_FIRST_OWN);
    if (scale_index < SHORT_NAME_COUNT) return s_short_name_by_scale_index[scale_index];
    const quantizer_scale_t *scale = quantizer_get_scale((uint8_t)scale_index);
    return scale ? scale->name : "?";
}

static inline bool cursor_on_cell(void)
{
    return s_cursor >= DROP_CUR_CELL0;
}

static inline uint8_t cursor_col(void)
{
    return (uint8_t)((s_cursor - DROP_CUR_CELL0) % DROP_COLS);
}

static inline uint8_t cursor_row(void)
{
    return (uint8_t)((s_cursor - DROP_CUR_CELL0) / DROP_COLS);
}

static inline uint8_t cursor_for_cell(int col, int row)
{
    return (uint8_t)(DROP_CUR_CELL0 + row * DROP_COLS + col);
}

bool synth_ui_drop_cursor_cell(uint8_t *col, uint8_t *row)
{
    if (!cursor_on_cell()) return false;
    *col = cursor_col();
    *row = cursor_row();
    return true;
}

static void build_segments_view(drop_view_t *out)
{
    out->seg_count = drop_get_seg_count();
    for (uint8_t i = 0; i < out->seg_count && i < DROP_VIEW_SEGS; i++) {
        drop_seg_t seg;
        if (!drop_get_seg(i, &seg)) break;
        out->segs[i].col                = seg.col;
        out->segs[i].row                = seg.row;
        out->segs[i].angle              = seg.angle_index;
        out->segs[i].type               = seg.type;
        out->segs[i].split_left_percent = seg.split_left_percent;
    }
}

static void build_balls_view(drop_view_t *out)
{
    drop_ball_pos_t balls[DROP_VIEW_BALLS_MAX];
    uint32_t loop_ticks = drop_loop_ticks();
    uint32_t loop_tick  = sequencer_core_loop_pos(sequencer_ticks(), loop_ticks);
    out->ball_count = drop_view_balls(loop_tick, balls);
    for (uint8_t i = 0; i < out->ball_count; i++) {
        out->balls[i].x = balls[i].x;
        out->balls[i].y = balls[i].y;
    }
}

static uint8_t root_note_of(drop_voice_id_t voice)
{
    return voice == DROP_VOICE_SUB ? drop_get_sub_root_note() : drop_get_root_note();
}

void drop_build_view(drop_view_t *out)
{
    memset(out, 0, sizeof(*out));
    drop_voice_id_t focus = drop_get_focus();
    out->enabled         = drop_get_enabled();
    out->muted           = drop_get_muted(focus);
    out->focus           = (uint8_t)focus;
    out->patch           = drop_get_patch(focus);
    out->patch_select    = ui_state.patch_select_held;
    out->patch_name      = patch_name_for(out->patch);
    ui_note_name(root_note_of(focus), out->root_name);
    out->scale_str       = current_scale_label();
    out->degrees_per_row = drop_get_degrees_per_row();
    out->rate_str        = note_div_label(drop_get_rate());
    out->loop_bars       = drop_get_loop_bars();
    out->seed16          = (uint16_t)(drop_get_seed() & 0xFFFFu);
    out->seed_frozen     = drop_get_seed_frozen();
    out->bounce_q8       = drop_get_bounce_q8();
    build_segments_view(out);
    drop_jackpot_get_map(out->jackpot);
    out->spawn_col       = DROP_SPAWN_COL;
    if (sequencer_core_get_playing() && out->enabled) build_balls_view(out);
    out->cursor          = s_cursor;
    out->editing         = s_editing;
    out->banner          = ui_solo_banner_text();
}

uint32_t drop_view_build_and_hash(drop_view_t *out)
{
    drop_build_view(out);
    return FNV1A_VALUE(FNV1A_OFFSET, *out);
}

static bool get_segment_at_cursor(drop_seg_t *out)
{
    return cursor_on_cell() && drop_get_seg_at(cursor_col(), cursor_row(), out);
}

static void rotate_segment(int dir)
{
    drop_seg_t seg;
    if (!get_segment_at_cursor(&seg)) return;
    seg.angle_index = (uint8_t)(((int)seg.angle_index + dir + DROP_SEG_ANGLES) % DROP_SEG_ANGLES);
    drop_set_seg(&seg);
}

static void cycle_segment_type(int dir)
{
    drop_seg_t seg;
    if (!get_segment_at_cursor(&seg)) return;
    seg.type = (uint8_t)(((int)seg.type + dir + DROP_SEG_TYPE_COUNT) % DROP_SEG_TYPE_COUNT);
    if (seg.type == DROP_SEG_SPLIT && seg.split_left_percent == 0)
        seg.split_left_percent = SPLIT_RATIO_DEFAULT_PCT;
    drop_set_seg(&seg);
}

static void adjust_split_ratio(int dir)
{
    drop_seg_t seg;
    if (!get_segment_at_cursor(&seg) || seg.type != DROP_SEG_SPLIT) return;
    int percent = (int)seg.split_left_percent + dir * SPLIT_RATIO_PCT_PER_DETENT;
    seg.split_left_percent = (uint8_t)SEQ_CLAMP_INT(percent, 0, 100);
    drop_set_seg(&seg);
}

static void place_or_remove_segment(void)
{
    if (!cursor_on_cell()) return;
    bool removed = drop_remove_seg(cursor_col(), cursor_row());
    if (removed) return;
    drop_seg_t seg = { .col = cursor_col(), .row = cursor_row(), .angle_index = 0,
                       .type = DROP_SEG_PLAIN, .split_left_percent = SPLIT_RATIO_DEFAULT_PCT };
    (void)drop_set_seg(&seg);
}

static void toggle_jackpot_cell(void)
{
    if (!cursor_on_cell()) return;
    drop_jackpot_set(cursor_col(), cursor_row(), !drop_jackpot_at(cursor_col(), cursor_row()));
}

static void toggle_focus(void)
{
    drop_set_focus(drop_get_focus() == DROP_VOICE_SUB ? DROP_VOICE_MAIN : DROP_VOICE_SUB);
}

enum {
    BOUNCE_Q8_HALVES_AIR_TIME_EVERY_BOUNCE     = 128,
    BOUNCE_Q8_HALVES_AIR_TIME_EVERY_2ND_BOUNCE = 181,
    BOUNCE_Q8_LONG_TRILL                       = 218
};

_Static_assert(BOUNCE_Q8_HALVES_AIR_TIME_EVERY_BOUNCE < DROP_BOUNCE_DEFAULT_Q8 &&
               DROP_BOUNCE_DEFAULT_Q8 < BOUNCE_Q8_HALVES_AIR_TIME_EVERY_2ND_BOUNCE &&
               BOUNCE_Q8_HALVES_AIR_TIME_EVERY_2ND_BOUNCE < BOUNCE_Q8_LONG_TRILL,
               "the search for the next stop needs them ascending");

static const uint8_t s_bounce_stops_q8[] = {
    BOUNCE_Q8_HALVES_AIR_TIME_EVERY_BOUNCE,
    DROP_BOUNCE_DEFAULT_Q8,
    BOUNCE_Q8_HALVES_AIR_TIME_EVERY_2ND_BOUNCE,
    BOUNCE_Q8_LONG_TRILL,
};
#define BOUNCE_STOP_COUNT ((int)(sizeof(s_bounce_stops_q8) / sizeof(s_bounce_stops_q8[0])))

static void raise_bounce_to_next_stop(void)
{
    uint8_t current_q8 = drop_get_bounce_q8();
    for (int i = 0; i < BOUNCE_STOP_COUNT; i++) {
        if (s_bounce_stops_q8[i] > current_q8) {
            drop_set_bounce_q8(s_bounce_stops_q8[i]);
            return;
        }
    }
}

static void lower_bounce_to_next_stop(void)
{
    uint8_t current_q8 = drop_get_bounce_q8();
    for (int i = BOUNCE_STOP_COUNT - 1; i >= 0; i--) {
        if (s_bounce_stops_q8[i] < current_q8) {
            drop_set_bounce_q8(s_bounce_stops_q8[i]);
            return;
        }
    }
}

static void step_focused_root_note(int dir)
{
    drop_voice_id_t focus = drop_get_focus();
    uint8_t note = (uint8_t)SEQ_CLAMP_INT((int)root_note_of(focus) + dir, 0, ROOT_NOTE_MAX);
    if (focus == DROP_VOICE_SUB) drop_set_sub_root_note(note);
    else                         drop_set_root_note(note);
}

static void edit_at_cursor(int dir)
{
    switch (s_cursor) {
        case DROP_CUR_ENABLE:
            drop_set_enabled(!drop_get_enabled());
            break;
        case DROP_CUR_FOCUS:
            toggle_focus();
            break;
        case DROP_CUR_ROOT:
            step_focused_root_note(dir);
            break;
        case DROP_CUR_SCALE:
            step_scale_choice(dir);
            break;
        case DROP_CUR_DEGREES_PER_ROW:
            drop_set_degrees_per_row((uint8_t)SEQ_CLAMP_INT((int)drop_get_degrees_per_row() + dir,
                                                            1, DROP_DEGREES_PER_ROW_MAX));
            break;
        case DROP_CUR_BARS:
            drop_set_loop_bars((uint8_t)SEQ_CLAMP_INT((int)drop_get_loop_bars() + dir,
                                                      1, DROP_LOOP_BARS_MAX));
            break;
        case DROP_CUR_SEED:
            drop_reroll_seed();
            break;
        case DROP_CUR_RATE:
            drop_set_rate((note_div_t)SEQ_CLAMP_INT((int)drop_get_rate() + dir,
                                                    0, NOTE_DIV_STD_COUNT - 1));
            break;
        case DROP_CUR_BOUNCE:
            if (dir > 0) raise_bounce_to_next_stop();
            else         lower_bounce_to_next_stop();
            break;
        default:
            rotate_segment(dir);
            break;
    }
}

static void move_cursor(int delta)
{
    s_cursor = (uint8_t)SEQ_CLAMP_INT((int)s_cursor + delta, 0, DROP_CUR_COUNT - 1);
}

static void move_cursor_by_rows(int rows)
{
    if (!cursor_on_cell()) {
        if (rows > 0) s_cursor = cursor_for_cell(DROP_SPAWN_COL, 0);
        return;
    }
    int row = (int)cursor_row() + rows;
    if (row < 0) {
        s_cursor = DROP_CUR_ENABLE;
        return;
    }
    if (row > DROP_ROWS - 1) row = DROP_ROWS - 1;
    s_cursor = cursor_for_cell(cursor_col(), row);
}

void synth_ui_drop_handle_encoder(long delta, bool shift, bool move_by_rows)
{
    if (delta == 0) return;
    int dir = (delta > 0) ? 1 : -1;
    if (s_buttons[DROP_BUTTON_SEGMENT].held) {
        s_buttons[DROP_BUTTON_SEGMENT].turned_while_held = true;
        if (shift) adjust_split_ratio(dir);
        else       rotate_segment(dir);
    } else if (s_buttons[DROP_BUTTON_JACKPOT].held) {
        s_buttons[DROP_BUTTON_JACKPOT].turned_while_held = true;
    } else if (shift) {
        cycle_segment_type(dir);
    } else if (s_editing) {
        edit_at_cursor(dir);
    } else if (move_by_rows) {
        move_cursor_by_rows((int)delta);
    } else {
        move_cursor((int)delta);
    }
    ui_force_redraw = true;
}

void synth_ui_drop_handle_button(void)
{
    s_editing = !s_editing;
    ui_force_redraw = true;
}

void synth_ui_drop_mark_focus_hold_turned(void)
{
    s_buttons[DROP_BUTTON_FOCUS].turned_while_held = true;
    ui_force_redraw = true;
}

static void start_hold(button_hold_t *hold)
{
    hold->held              = true;
    hold->turned_while_held = false;
    hold->long_pressed      = false;
}

void synth_ui_drop_button_edge(drop_button_t button, bool down)
{
    if (button >= DROP_BUTTON_COUNT) return;
    button_hold_t *hold = &s_buttons[button];
    if (down) {
        start_hold(hold);
        return;
    }
    bool tapped = hold->held && !hold->turned_while_held && !hold->long_pressed;
    hold->held = false;
    if (!tapped) return;
    switch (button) {
        case DROP_BUTTON_SEGMENT: place_or_remove_segment(); break;
        case DROP_BUTTON_FOCUS:   toggle_focus();            break;
        default:                  toggle_jackpot_cell();     break;
    }
    ui_force_redraw = true;
}

void synth_ui_drop_mark_long_press(drop_button_t button)
{
    if (button < DROP_BUTTON_COUNT) s_buttons[button].long_pressed = true;
}

bool synth_ui_drop_hold_was_turned(drop_button_t button)
{
    return button < DROP_BUTTON_COUNT && s_buttons[button].turned_while_held;
}

void synth_ui_drop_seed_button_edge(bool down)
{
    /* Shares Button 0's hold: a turn during it sets the split ratio, and then the seed must stay. */
    button_hold_t *hold = &s_buttons[DROP_BUTTON_SEGMENT];
    if (down) {
        start_hold(hold);
        return;
    }
    bool released_without_turn = hold->held && !hold->turned_while_held;
    hold->held = false;
    if (!released_without_turn) return;
    if (hold->long_pressed) drop_set_seed_frozen(!drop_get_seed_frozen());
    else                    drop_reroll_seed();
    ui_force_redraw = true;
}

#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "sequencer_core.h"
#include "display_ratchet.h"
#include "amy.h"
#include "seq_core_config.h"
#include "seq_clamp.h"
#include <string.h>

_Static_assert(SEQ_MAX_RATCHET <= TICKLANE_MAX_MARKS, "every hit fits the lane's marks");
_Static_assert(SEQ_TICKS_PER_STEP <= TICKLANE_MAX_COLS, "every tick fits the lane's columns");

#define REFUSAL_FLASH_MS 250u

typedef struct {
    seq_ratchet_hit_t hits[SEQ_MAX_RATCHET];
    uint8_t           count;
} hit_list_t;

typedef struct {
    uint8_t layer;
    uint8_t track;
    uint8_t step;
} step_address_t;

static bool       s_opened              = false;
static uint8_t    s_cursor_col          = 0;
static TickType_t s_refusal_flash_until = 0;

static bool refusal_flash_active(void)
{
    return (int32_t)(s_refusal_flash_until - xTaskGetTickCount()) > 0;
}

static void start_refusal_flash(void)
{
    s_refusal_flash_until = xTaskGetTickCount() + pdMS_TO_TICKS(REFUSAL_FLASH_MS);
}

static step_address_t selected_step(void)
{
    return (step_address_t){ .layer = ui_state.active_layer_idx,
                             .track = ui_state.selected_track,
                             .step  = ui_state.selected_step };
}

static hit_list_t get_hits(step_address_t at)
{
    hit_list_t list;
    list.count = sequencer_core_get_step_ratchet_hits(at.layer, at.track, at.step, list.hits);
    return list;
}

static void set_hits(step_address_t at, const hit_list_t *list)
{
    (void)sequencer_core_set_step_ratchet_hits(at.layer, at.track, at.step,
                                               list->hits, list->count);
}

#define HIT_NOT_FOUND (-1)

static int find_hit_at(const hit_list_t *list, uint8_t col)
{
    for (uint8_t i = 0; i < list->count; i++) {
        if (SEQ_RATCHET_HIT_TICK(list->hits[i]) == col) return i;
    }
    return HIT_NOT_FOUND;
}

static void insert_hit(hit_list_t *list, uint8_t col)
{
    uint8_t index = 0;
    while (index < list->count && SEQ_RATCHET_HIT_TICK(list->hits[index]) < col) index++;
    memmove(&list->hits[index + 1], &list->hits[index], (size_t)(list->count - index));
    list->hits[index] = SEQ_RATCHET_HIT_MAKE(col, 0);
    list->count++;
}

static bool can_add_hit(const hit_list_t *list, uint8_t col)
{
    if (list->count >= SEQ_MAX_RATCHET) return false;
    hit_list_t with_hit = *list;
    insert_hit(&with_hit, col);
    return sequencer_core_ratchet_hits_valid(with_hit.hits, with_hit.count);
}

static void remove_hit(hit_list_t *list, uint8_t index)
{
    list->count--;
    memmove(&list->hits[index], &list->hits[index + 1], (size_t)(list->count - index));
}

bool synth_ui_ratchet_is_active(void)
{
    return s_opened && synth_ui_stepedit_is_active();
}

void synth_ui_ratchet_open(void)
{
    if (!synth_ui_stepedit_is_active()) return;
    hit_list_t list = get_hits(selected_step());
    s_cursor_col          = SEQ_RATCHET_HIT_TICK(list.hits[0]);
    s_refusal_flash_until = 0;
    s_opened              = true;
    ui_force_redraw       = true;
}

void synth_ui_ratchet_close(void)
{
    s_opened        = false;
    ui_force_redraw = true;
}

static void move_cursor(int cols)
{
    s_cursor_col = (uint8_t)SEQ_CLAMP_INT((int)s_cursor_col + cols, 0, SEQ_TICKS_PER_STEP - 1);
}

static void transpose_hit_at_cursor(int semitones)
{
    step_address_t step = selected_step();
    hit_list_t list = get_hits(step);
    int index = find_hit_at(&list, s_cursor_col);
    if (index == HIT_NOT_FOUND) {
        start_refusal_flash();
        return;
    }
    int pitch = (int)SEQ_RATCHET_HIT_PITCH(list.hits[index]) + semitones;
    pitch = SEQ_CLAMP_INT(pitch, -SEQ_RATCHET_HIT_PITCH_MAX, SEQ_RATCHET_HIT_PITCH_MAX);
    list.hits[index] = SEQ_RATCHET_HIT_MAKE(s_cursor_col, pitch);
    set_hits(step, &list);
}

bool synth_ui_ratchet_handle_encoder(long steps, bool shift)
{
    if (!synth_ui_ratchet_is_active()) return false;
    if (shift) transpose_hit_at_cursor((int)steps);
    else       move_cursor((int)steps);
    ui_force_redraw = true;
    return true;
}

static void toggle_hit_at_cursor(void)
{
    step_address_t step = selected_step();
    hit_list_t list = get_hits(step);
    int index = find_hit_at(&list, s_cursor_col);
    if (index == HIT_NOT_FOUND) {
        if (!can_add_hit(&list, s_cursor_col)) {
            start_refusal_flash();
            return;
        }
        insert_hit(&list, s_cursor_col);
    } else {
        bool is_only_hit = list.count <= 1;
        if (is_only_hit) {
            start_refusal_flash();
            return;
        }
        remove_hit(&list, (uint8_t)index);
    }
    set_hits(step, &list);
}

bool synth_ui_ratchet_handle_button(void)
{
    if (!synth_ui_ratchet_is_active()) return false;
    toggle_hit_at_cursor();
    ui_force_redraw = true;
    return true;
}

static bool is_empty_and_refuses_a_hit(const hit_list_t *list, uint8_t col)
{
    return find_hit_at(list, col) == HIT_NOT_FOUND && !can_add_hit(list, col);
}

void ratchet_build_view(ratchet_view_t *out)
{
    step_address_t shown = selected_step();
    hit_list_t list = get_hits(shown);
    uint8_t playable_hits =
        sequencer_core_get_step_ratchet_playable(shown.layer, shown.track, shown.step);

    memset(out, 0, sizeof(*out));
    out->layer_idx = shown.layer;
    out->track_idx = shown.track;
    out->step_idx  = shown.step;

    ticklane_view_t *lane = &out->lane;
    lane->cols      = SEQ_TICKS_PER_STEP;
    lane->value_min = -SEQ_RATCHET_HIT_PITCH_MAX;
    lane->value_max = SEQ_RATCHET_HIT_PITCH_MAX;
    lane->n_marks   = list.count;
    for (uint8_t i = 0; i < list.count; i++) {
        lane->marks[i].col   = SEQ_RATCHET_HIT_TICK(list.hits[i]);
        lane->marks[i].value = SEQ_RATCHET_HIT_PITCH(list.hits[i]);
        lane->marks[i].dim   = i >= playable_hits;
    }
    for (uint8_t col = 0; col < SEQ_TICKS_PER_STEP; col++) {
        lane->column_blocked[col] = is_empty_and_refuses_a_hit(&list, col);
    }
    lane->cursor_col   = s_cursor_col;
    lane->cursor_flash = refusal_flash_active();

    int index = find_hit_at(&list, s_cursor_col);
    out->cursor_hit_pitch = index == HIT_NOT_FOUND ? (int8_t)RATCHET_NO_HIT
                                               : SEQ_RATCHET_HIT_PITCH(list.hits[index]);
}

uint32_t ratchet_view_build_and_hash(ratchet_view_t *out)
{
    ratchet_build_view(out);
    return FNV1A_VALUE(FNV1A_OFFSET, *out);
}

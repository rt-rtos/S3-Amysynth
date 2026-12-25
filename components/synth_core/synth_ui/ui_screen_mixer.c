#include "synth_ui/synth_ui_internal.h"
#include "synth_ui/ui_mixer_quick.h"
#include "synth_ui.h"
#include "mixer.h"
#include "sequencer_core.h"
#include "arp_core.h"
#include "custompatches/clip_player.h"
#include "synth_slots.h"
#include "seq_clamp.h"
#include "transport_stop.h"
#include "sdkconfig.h"
#if CONFIG_SYNTH_WIRELESS
#include "live_play.h"
#endif
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define LEVEL_STEP      5
#define VISIBLE_CELLS   2
#define NO_DIVE         UINT8_MAX
#define NO_MIXER_SOURCE UINT8_MAX

#define OVERVIEW_ROW_MASTER 1

enum {
    TRANSPORT_FADE_LINK_ROWS   = 3,
    MASTER_ARP_DRONE_LIVE_ROWS = 4,
    MAX_ROWS                   = TRANSPORT_FADE_LINK_ROWS + MASTER_ARP_DRONE_LIVE_ROWS
                                 + SEQ_MAX_LAYERS + CLIP_SLOT_COUNT,
};
_Static_assert(MAX_ROWS >= SEQ_MAX_TRACKS, "a dive's track rows fit the row list");

typedef enum {
    ROW_SOURCE = 0,
    ROW_TRANSPORT,
    ROW_FADE_LENGTH,
    ROW_LINK_GROUP,
} mix_row_kind_t;

typedef struct {
    mix_row_kind_t kind;
    mix_src_t      src;
    char           name[5];
    uint8_t        name_from_drum_track;
} mix_row_t;

typedef struct {
    mix_row_t rows[MAX_ROWS];
    uint8_t   count;
} mix_row_list_t;

typedef struct {
    uint8_t cursor;
    uint8_t first_visible;
} row_window_t;

typedef struct {
    uint8_t slots[MIXER_QUICK_SLOT_COUNT];
    uint8_t count;
} quick_cells_t;

typedef enum {
    TURN_SCROLLS_ROWS = 0,
    TURN_SELECTS_CELL,
    TURN_EDITS_CELL,
} turn_mode_t;

static uint8_t     s_cursor            = OVERVIEW_ROW_MASTER;
static uint8_t     s_first_visible_row = 0;
static uint8_t     s_dive_layer        = NO_DIVE;
static uint8_t     s_overview_cursor   = 0;
static turn_mode_t s_turn_mode         = TURN_SCROLLS_ROWS;
static uint8_t     s_selected_cell     = 0;
static uint8_t     s_link_group        = 1;
static bool        s_shift_held        = false;

bool synth_ui_mixer_is_active(void)
{
    return ui_state.ui_mode == UI_MODE_MIXER && !ui_state.menu_open;
}

static void add_row(mix_row_list_t *list, mix_row_t row)
{
    if (list->count < MAX_ROWS) list->rows[list->count++] = row;
}

static void add_setting_row(mix_row_list_t *list, mix_row_kind_t kind, const char *name)
{
    mix_row_t row = { .kind = kind, .src.kind = NO_MIXER_SOURCE, .name_from_drum_track = MIXER_NO_DRUM };
    snprintf(row.name, sizeof row.name, "%s", name);
    add_row(list, row);
}

[[gnu::format(printf, 3, 4)]]
static void add_source_row(mix_row_list_t *list, mix_src_t src, const char *name_format, ...)
{
    mix_row_t row = { .kind = ROW_SOURCE, .src = src, .name_from_drum_track = MIXER_NO_DRUM };
    va_list args;
    va_start(args, name_format);
    vsnprintf(row.name, sizeof row.name, name_format, args);
    va_end(args);
    add_row(list, row);
}

static void add_drum_track_row(mix_row_list_t *list, mix_src_t src)
{
    add_row(list, (mix_row_t){ .kind = ROW_SOURCE, .src = src, .name_from_drum_track = src.track });
}

static void add_track_rows(mix_row_list_t *list, uint8_t layer)
{
    bool is_drum = sequencer_core_get_layer_type(layer) == SEQ_LAYER_DRUM;
    uint8_t tracks = sequencer_core_get_layer_tracks(layer);
    for (uint8_t track = 0; track < tracks && track < SEQ_MAX_TRACKS; track++) {
        mix_src_t src = { .kind = MIX_SRC_TRACK, .layer = layer, .track = track };
        if (is_drum) add_drum_track_row(list, src);
        else         add_source_row(list, src, "T%d", track + 1);
    }
}

static void add_overview_rows(mix_row_list_t *list)
{
    add_setting_row(list, ROW_TRANSPORT, ui_state.playing ? "STOP" : "PLAY");
    add_source_row(list, (mix_src_t){ .kind = MIX_SRC_MASTER }, "MAST");
    add_source_row(list, (mix_src_t){ .kind = MIX_SRC_LAYER, .layer = 0 }, "DRUM");
    uint8_t layers = sequencer_core_get_num_layers();
    for (uint8_t layer = 1; layer < layers && layer < SEQ_MAX_LAYERS; layer++)
        add_source_row(list, (mix_src_t){ .kind = MIX_SRC_LAYER, .layer = layer }, "L%d", layer + 1);
    add_source_row(list, (mix_src_t){ .kind = MIX_SRC_ARP }, "ARP");
    add_source_row(list, (mix_src_t){ .kind = MIX_SRC_DRONE }, "DRON");
#if CONFIG_SYNTH_WIRELESS
    if (live_play_is_ready()) add_source_row(list, (mix_src_t){ .kind = MIX_SRC_LIVE }, "LIVE");
#endif
    for (uint8_t clip = 0; clip < CLIP_SLOT_COUNT; clip++) {
        if (clip_player_slot_state(clip) == CLIP_SLOT_ALLOCATED)
            add_source_row(list, (mix_src_t){ .kind = MIX_SRC_CLIP, .clip_slot = clip }, "CLP%d", clip + 1);
    }
    add_setting_row(list, ROW_FADE_LENGTH, "FADE");
    add_setting_row(list, ROW_LINK_GROUP, "LINK");
}

static uint8_t existing_dive_layer(void)
{
    return (s_dive_layer < sequencer_core_get_num_layers()) ? s_dive_layer : NO_DIVE;
}

static void build_row_list(mix_row_list_t *list)
{
    uint8_t dive_layer = existing_dive_layer();
    list->count = 0;
    if (dive_layer == NO_DIVE) add_overview_rows(list);
    else                       add_track_rows(list, dive_layer);
}

static row_window_t clamped_window(uint8_t row_count)
{
    if (row_count == 0) return (row_window_t){ MIXER_NO_CURSOR, 0 };
    int cursor = SEQ_CLAMP_INT(s_cursor, 0, row_count - 1);
    int first_keeping_cursor_visible = SEQ_CLAMP_INT(s_first_visible_row, cursor - (MIXER_VIS_ROWS - 1), cursor);
    int last_full_window = (row_count > MIXER_VIS_ROWS) ? row_count - MIXER_VIS_ROWS : 0;
    int first_visible = SEQ_CLAMP_INT(first_keeping_cursor_visible, 0, last_full_window);
    return (row_window_t){ (uint8_t)cursor, (uint8_t)first_visible };
}

static quick_cells_t quick_cells(const mix_row_t *row)
{
    quick_cells_t cells = { 0 };
    if (row->kind != ROW_SOURCE) return cells;
    for (uint8_t slot = 0; slot < MIXER_QUICK_SLOT_COUNT; slot++) {
        if (mixer_quick_has(row->src, slot)) cells.slots[cells.count++] = slot;
    }
    return cells;
}

static uint8_t first_visible_cell(uint8_t cell_count, uint8_t selected_cell)
{
    int last_full_window = (cell_count > VISIBLE_CELLS) ? cell_count - VISIBLE_CELLS : 0;
    return (uint8_t)SEQ_CLAMP_INT(selected_cell - 1, 0, last_full_window);
}

static void set_turn_mode(turn_mode_t mode)
{
    s_turn_mode = mode;
    ui_force_redraw = true;
}

static void leave_cells(void)
{
    s_turn_mode = TURN_SCROLLS_ROWS;
    s_selected_cell = 0;
}

static void return_to_overview(void)
{
    s_dive_layer = NO_DIVE;
    s_cursor     = s_overview_cursor;
}

static const mix_row_t *sync_to_live_rows(mix_row_list_t *list)
{
    if (s_dive_layer != NO_DIVE && existing_dive_layer() == NO_DIVE) return_to_overview();
    build_row_list(list);
    if (list->count == 0) {
        leave_cells();
        return NULL;
    }
    row_window_t window = clamped_window(list->count);
    s_cursor            = window.cursor;
    s_first_visible_row = window.first_visible;

    const mix_row_t *cursor_row = &list->rows[s_cursor];
    if (s_turn_mode != TURN_SCROLLS_ROWS && s_selected_cell >= quick_cells(cursor_row).count) leave_cells();
    return cursor_row;
}

bool mixer_page_in_dive(void)
{
    return existing_dive_layer() != NO_DIVE;
}

bool mixer_page_encoder_on_cells(void)
{
    return s_turn_mode != TURN_SCROLLS_ROWS;
}

bool synth_ui_mixer_cursor_row(mix_src_t *src, char name_out[MIXER_ROW_NAME_SIZE])
{
    if (!synth_ui_mixer_is_active()) return false;
    mix_row_list_t list;
    const mix_row_t *row = sync_to_live_rows(&list);
    if (!row || row->kind != ROW_SOURCE) return false;
    *src = row->src;
    snprintf(name_out, MIXER_ROW_NAME_SIZE, "%s", row->name);
    return true;
}

static void format_list_title(char *out, size_t out_size)
{
    uint8_t dive_layer = existing_dive_layer();
    if (dive_layer == NO_DIVE)
        snprintf(out, out_size, "MIXER");
    else if (sequencer_core_get_layer_type(dive_layer) == SEQ_LAYER_DRUM)
        snprintf(out, out_size, "MIXER DRUM");
    else
        snprintf(out, out_size, "MIXER L%u", (unsigned)(dive_layer + 1u));
}

static bool is_muted_outside_mixer(mix_src_t src)
{
    if (src.kind == MIX_SRC_TRACK) return sequencer_core_get_track_mute(src.layer, src.track);
    return src.kind == MIX_SRC_ARP && arp_get_muted();
}

static void fill_setting_text(char *out, size_t out_size, mix_row_kind_t kind)
{
    if (kind == ROW_TRANSPORT && ui_state.playing && transport_stop_is_armed())
        snprintf(out, out_size, "..");
    else if (kind == ROW_FADE_LENGTH)
        snprintf(out, out_size, "%u bar", (unsigned)mixer_fade_bars(mixer_get_fade_bars_idx()));
    else if (kind == ROW_LINK_GROUP)
        snprintf(out, out_size, "%c", 'A' + s_link_group - 1);
}

static void fill_source_row(mixer_view_row_t *out, const mix_row_t *row, uint8_t first_cell)
{
    mix_src_t src = row->src;
    uint8_t fade_target;
    if (mixer_fade_active(src, &fade_target)) out->fade_to_pct = fade_target;
    out->level_pct           = mixer_get_pos(src);
    out->has_level           = true;
    out->has_mute            = mixer_has_mute(src);
    out->muted_in_mixer      = out->has_mute && mixer_get_mute(src);
    out->muted_outside_mixer = is_muted_outside_mixer(src);
    out->link_group          = mixer_get_link(src);

    quick_cells_t cells = quick_cells(row);
    if (first_cell < cells.count) mixer_quick_text(src, cells.slots[first_cell], out->quick1_text);
    if (first_cell + 1 < cells.count) mixer_quick_text(src, cells.slots[first_cell + 1], out->quick2_text);
}

static void fill_row(mixer_view_row_t *out, const mix_row_t *row, uint8_t first_cell)
{
    memcpy(out->name, row->name, sizeof out->name);
    out->drum_track  = row->name_from_drum_track;
    out->fade_to_pct = MIXER_NO_FADE;
    if (row->kind == ROW_SOURCE) fill_source_row(out, row, first_cell);
    else                         fill_setting_text(out->setting_text, sizeof out->setting_text, row->kind);
}

void mixer_build_view(mixer_view_t *out)
{
    memset(out, 0, sizeof *out);
    out->cursor = MIXER_NO_CURSOR;

    mix_row_list_t list;
    build_row_list(&list);
    row_window_t window = clamped_window(list.count);
    bool has_rows = list.count > 0;

    quick_cells_t cursor_cells = { 0 };
    if (has_rows && s_turn_mode != TURN_SCROLLS_ROWS) cursor_cells = quick_cells(&list.rows[window.cursor]);
    bool cell_selected = s_selected_cell < cursor_cells.count;
    uint8_t first_cell = cell_selected ? first_visible_cell(cursor_cells.count, s_selected_cell) : 0u;

    if (cell_selected)
        snprintf(out->title, sizeof out->title, "MIXER  %s",
                 mixer_quick_label(list.rows[window.cursor].src, cursor_cells.slots[s_selected_cell]));
    else
        format_list_title(out->title, sizeof out->title);
    if (ui_state.playing)
        ui_clock_text(out->clock, sizeof out->clock, sequencer_core_ticks_since_first_bar(),
                      ui_clock_get_phrase_idx());

    if (has_rows && s_shift_held) {
        out->focus = MIXER_FOCUS_LEVEL;
    } else if (cell_selected) {
        out->focus   = (uint8_t)(MIXER_FOCUS_QUICK1 + (s_selected_cell - first_cell));
        out->editing = s_turn_mode == TURN_EDITS_CELL;
    }

    uint8_t rows_from_window = (uint8_t)(list.count - window.first_visible);
    out->row_count  = (rows_from_window > MIXER_VIS_ROWS) ? MIXER_VIS_ROWS : rows_from_window;
    out->more_above = window.first_visible > 0;
    out->more_below = rows_from_window > MIXER_VIS_ROWS;
    if (has_rows) out->cursor = (uint8_t)(window.cursor - window.first_visible);
    for (uint8_t i = 0; i < out->row_count; i++)
        fill_row(&out->rows[i], &list.rows[window.first_visible + i], i == out->cursor ? first_cell : 0u);
}

uint32_t mixer_view_build_and_hash(mixer_view_t *out)
{
    mixer_build_view(out);
    return FNV1A_VALUE(FNV1A_OFFSET, *out);
}

static void turn_row_value(const mix_row_t *row, int steps)
{
    switch (row->kind) {
        case ROW_SOURCE: {
            int level = mixer_get_pos(row->src) + LEVEL_STEP * steps;
            mixer_set_pos(row->src, SEQ_CLAMP_U8(level, 0, MIXER_POS_MAX));
            break;
        }
        case ROW_FADE_LENGTH:
            mixer_set_fade_bars_idx(SEQ_CLAMP_U8(mixer_get_fade_bars_idx() + steps, 0, MIXER_FADE_BARS_COUNT - 1));
            break;
        case ROW_LINK_GROUP:
            s_link_group = SEQ_CLAMP_U8(s_link_group + steps, 1, MIXER_LINK_GROUP_MAX);
            break;
        case ROW_TRANSPORT:
            break;
    }
}

static void turn_page(const mix_row_t *cursor_row, uint8_t row_count, int steps)
{
    switch (s_turn_mode) {
        case TURN_SCROLLS_ROWS:
            s_cursor            = SEQ_CLAMP_U8(s_cursor + steps, 0, row_count - 1);
            s_first_visible_row = clamped_window(row_count).first_visible;
            break;
        case TURN_SELECTS_CELL:
            s_selected_cell = SEQ_CLAMP_U8(s_selected_cell + steps, 0, quick_cells(cursor_row).count - 1);
            break;
        case TURN_EDITS_CELL:
            mixer_quick_step(cursor_row->src, quick_cells(cursor_row).slots[s_selected_cell], steps);
            break;
    }
}

bool synth_ui_mixer_handle_encoder(int steps, bool shift)
{
    if (!synth_ui_mixer_is_active()) return false;
    s_shift_held = shift;
    if (steps == 0) return true;
    mix_row_list_t list;
    const mix_row_t *cursor_row = sync_to_live_rows(&list);
    if (!cursor_row) return true;
    if (shift) turn_row_value(cursor_row, steps);
    else       turn_page(cursor_row, list.count, steps);
    ui_force_redraw = true;
    return true;
}

static void dive_into_layer(uint8_t layer)
{
    s_overview_cursor   = s_cursor;
    s_dive_layer        = layer;
    s_cursor            = 0;
    s_first_visible_row = 0;
    ui_force_redraw     = true;
}

static void click_row(const mix_row_t *row)
{
    switch (row->kind) {
        case ROW_SOURCE:
            if (row->src.kind == MIX_SRC_LAYER) dive_into_layer(row->src.layer);
            break;
        case ROW_LINK_GROUP:
            mixer_clear_links();
            ui_force_redraw = true;
            break;
        case ROW_TRANSPORT:
            synth_ui_toggle_playing();
            ui_force_redraw = true;
            break;
        case ROW_FADE_LENGTH:
            break;
    }
}

bool synth_ui_mixer_handle_button(void)
{
    if (!synth_ui_mixer_is_active()) return false;
    mix_row_list_t list;
    const mix_row_t *cursor_row = sync_to_live_rows(&list);
    if (!cursor_row) return true;
    switch (s_turn_mode) {
        case TURN_SCROLLS_ROWS: click_row(cursor_row); break;
        case TURN_SELECTS_CELL: set_turn_mode(TURN_EDITS_CELL); break;
        case TURN_EDITS_CELL:   set_turn_mode(TURN_SELECTS_CELL); break;
    }
    return true;
}

bool synth_ui_mixer_toggle_mute(void)
{
    if (!synth_ui_mixer_is_active()) return false;
    mix_row_list_t list;
    const mix_row_t *row = sync_to_live_rows(&list);
    if (row && row->kind == ROW_SOURCE && mixer_has_mute(row->src)) {
        mixer_set_mute(row->src, !mixer_get_mute(row->src));
        ui_force_redraw = true;
    }
    return true;
}

bool synth_ui_mixer_toggle_cells(void)
{
    if (!synth_ui_mixer_is_active()) return false;
    mix_row_list_t list;
    const mix_row_t *row = sync_to_live_rows(&list);
    if (!row) return true;
    if (s_turn_mode != TURN_SCROLLS_ROWS) {
        leave_cells();
        ui_force_redraw = true;
    } else if (quick_cells(row).count > 0) {
        s_selected_cell = 0;
        set_turn_mode(TURN_SELECTS_CELL);
    }
    return true;
}

bool synth_ui_mixer_toggle_fade(void)
{
    if (!synth_ui_mixer_is_active()) return false;
    mix_row_list_t list;
    const mix_row_t *row = sync_to_live_rows(&list);
    if (row && row->kind == ROW_SOURCE) {
        mixer_fade_toggle(row->src);
        ui_force_redraw = true;
    }
    return true;
}

bool synth_ui_mixer_toggle_link(void)
{
    if (!synth_ui_mixer_is_active()) return false;
    mix_row_list_t list;
    const mix_row_t *row = sync_to_live_rows(&list);
    if (row && row->kind == ROW_SOURCE) {
        bool already_linked = mixer_get_link(row->src) == s_link_group;
        mixer_set_link(row->src, already_linked ? (uint8_t)MIXER_LINK_NONE : s_link_group);
        ui_force_redraw = true;
    }
    return true;
}

bool synth_ui_mixer_leave_dive(void)
{
    if (!synth_ui_mixer_is_active() || !mixer_page_in_dive()) return false;
    return_to_overview();
    leave_cells();
    mix_row_list_t list;
    sync_to_live_rows(&list);
    ui_force_redraw = true;
    return true;
}

bool synth_ui_mixer_set_shift_held(bool held)
{
    s_shift_held = held;
    if (!synth_ui_mixer_is_active()) return false;
    ui_force_redraw = true;
    return true;
}

bool synth_ui_mixer_open_main_menu(void)
{
    if (!synth_ui_mixer_is_active()) return false;
    synth_ui_menu_toggle();
    synth_ui_menu_go_main();
    return true;
}

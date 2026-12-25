#include "display_seq.h"
#include "patch_names.h"
#include "priv_display_widgets.h"
#include "seq_chords.h"

#define STEPS_PER_BEAT 4
#define BANNER_TOP     26

static const char *const drum_track_labels[] = {
    "LOW", "MID", "TOP", "PERC", "AUX"
};
_Static_assert(sizeof(drum_track_labels) / sizeof(drum_track_labels[0]) == SEQ_MAX_TRACKS,
               "one drum label per row");

const char *display_drum_track_label(uint8_t track)
{
    return (track < SEQ_MAX_TRACKS) ? drum_track_labels[track] : "";
}

typedef struct {
    int num_steps;
    int left;
    int top;
    int col_pitch;
    int row_pitch;
    int cell_w;
    int cell_h;
    int full_height_top;
    int full_height;
} step_grid_t;

static step_grid_t step_grid_layout(uint8_t num_tracks, uint8_t num_steps)
{
    const bool compact_cols = num_steps == SEQ_MAX_STEPS;
    const bool compact_rows = num_tracks > SEQ_TRACKS_DEFAULT;

    step_grid_t grid;
    grid.num_steps = num_steps;
    grid.left      = 26;
    grid.top       = compact_rows ? 16 : 20;
    grid.col_pitch = compact_cols ? 3 : 6;
    grid.row_pitch = compact_rows ? 8 : 10;
    grid.cell_w    = grid.col_pitch - 1;
    grid.cell_h    = 5;
    grid.full_height_top = grid.top - 3;
    grid.full_height     = num_tracks * grid.row_pitch + 2;
    return grid;
}

static void format_track_note(char out[4], uint8_t note)
{
    static const char *const pitch_class_names[] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    if (SEQ_NOTE_IS_CHORD_SLOT(note)) {
        snprintf(out, 4, "CH%u", SEQ_CHORD_SLOT_OF_NOTE(note) + 1u);
        return;
    }
    const int octave = note / 12 - 1;
    snprintf(out, 4, "%s%d", pitch_class_names[note % 12], octave);
}

static uint16_t selected_melodic_patch(const synth_ui_state_t *state, const seq_layer_t *layer)
{
    return layer->patch_scope == SEQ_PATCH_SCOPE_TRACK ? layer->track_patch[state->selected_track]
                                                       : layer->patch;
}

static const char *selected_patch_name(const synth_ui_state_t *state, const seq_layer_t *layer)
{
    if (layer->type == SEQ_LAYER_MELODIC)
        return patch_name_for(selected_melodic_patch(state, layer));
    if (state->drum_pcm)
        return pcm_preset_name_for(layer->track_pcm_preset[state->selected_track]);
    return patch_name_for(layer->track_patch[state->selected_track]);
}

static void draw_patch_number(u8g2_t *u8g2, uint16_t patch, bool framed)
{
    const uint8_t right_x = 102;
    char text[16];
    snprintf(text, sizeof(text), "%u", patch);

    u8g2_SetFont(u8g2, u8g2_font_5x7_tr);
    const uint8_t text_w = text_width(u8g2, text);
    const uint8_t x      = text_w < right_x ? right_x - text_w : 0;
    if (framed) u8g2_DrawRFrame(u8g2, x - TEXT_PAD, 0, text_w + 2 * TEXT_PAD, 10, 1);
    u8g2_DrawStr(u8g2, x, HEADER_BASELINE, text);
}

static void draw_transport_icon(u8g2_t *u8g2, bool playing)
{
    if (playing) {
        u8g2_DrawTriangle(u8g2, 106, 2, 106, 7, 113, 4);
    } else {
        u8g2_DrawBox(u8g2, 106, 2, 2, 6);
        u8g2_DrawBox(u8g2, 111, 2, 2, 6);
    }
}

static void draw_header(u8g2_t *u8g2, const synth_ui_state_t *state, const seq_layer_t *layer,
                        uint16_t bpm)
{
    char text[16];
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);
    snprintf(text, sizeof(text), "BPM %3d", bpm);
    u8g2_DrawStr(u8g2, TEXT_X, HEADER_BASELINE, text);

    snprintf(text, sizeof(text), "L%d %s", state->active_layer_idx + 1,
             layer->type == SEQ_LAYER_DRUM ? "DRM" : "MEL");
    u8g2_DrawStr(u8g2, 52, HEADER_BASELINE, text);

    if (layer->type == SEQ_LAYER_MELODIC)
        draw_patch_number(u8g2, selected_melodic_patch(state, layer), state->patch_select_held);
    draw_transport_icon(u8g2, state->playing);
    u8g2_DrawHLine(u8g2, 0, 10, DISPLAY_WIDTH);
}

static void draw_track_label(u8g2_t *u8g2, const step_grid_t *grid, int track, const char *label,
                             bool highlighted)
{
    const int row_top  = grid->top + track * grid->row_pitch;
    const int baseline = row_top + 6;
    if (highlighted) {
        u8g2_DrawBox(u8g2, 0, row_top, grid->left - 1, grid->row_pitch - 1);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
        u8g2_DrawStr(u8g2, 1, baseline, label);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    } else {
        u8g2_DrawStr(u8g2, 2, baseline, label);
    }
}

static void draw_step_cell(u8g2_t *u8g2, const step_grid_t *grid, int x, int y, bool active)
{
    const bool frame_has_interior = grid->cell_w >= 3;
    if (active)                  u8g2_DrawBox(u8g2, x, y, grid->cell_w, grid->cell_h);
    else if (frame_has_interior) u8g2_DrawFrame(u8g2, x, y, grid->cell_w, grid->cell_h);
    else                         u8g2_DrawHLine(u8g2, x, y + grid->cell_h / 2, grid->cell_w);
}

static void draw_track_row(u8g2_t *u8g2, const step_grid_t *grid, const seq_layer_t *layer,
                           int track, bool highlight_label)
{
    char note_text[4];
    const char *label = drum_track_labels[track];
    if (layer->type != SEQ_LAYER_DRUM) {
        format_track_note(note_text, layer->track_base_note[track]);
        label = note_text;
    }
    draw_track_label(u8g2, grid, track, label, highlight_label);

    for (int step = 0; step < grid->num_steps; step++) {
        draw_step_cell(u8g2, grid, grid->left + step * grid->col_pitch + 1,
                       grid->top + track * grid->row_pitch, layer->grid[track][step]);
    }
}

static void draw_beat_separators(u8g2_t *u8g2, const step_grid_t *grid)
{
    for (int beat = 1; beat < grid->num_steps / STEPS_PER_BEAT; beat++) {
        const int x = grid->left + beat * STEPS_PER_BEAT * grid->col_pitch - 1;
        u8g2_DrawVLine(u8g2, x, grid->full_height_top, grid->full_height);
    }
}

static void draw_playhead(u8g2_t *u8g2, const step_grid_t *grid, uint8_t step)
{
    if (step >= grid->num_steps) return;
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_XOR);
    u8g2_DrawBox(u8g2, grid->left + step * grid->col_pitch - 1, grid->full_height_top,
                 grid->col_pitch + 1, grid->full_height);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

static void draw_step_cursor(u8g2_t *u8g2, const step_grid_t *grid, uint8_t track, uint8_t step)
{
    if (step >= grid->num_steps) return;
    u8g2_DrawRFrame(u8g2, grid->left + step * grid->col_pitch,
                    grid->top + track * grid->row_pitch - 1, grid->cell_w + 2, grid->cell_h + 2, 1);
}

static void draw_timed_banner(u8g2_t *u8g2, uint8_t banner)
{
    char text[12];
    switch (banner) {
        case DISPLAY_BANNER_NOT_FM:       snprintf(text, sizeof(text), "NOT FM");          break;
        case DISPLAY_BANNER_ALGO_CUSTOM:  snprintf(text, sizeof(text), "ALGO CUST");       break;
        case DISPLAY_BANNER_SOLO_ON:      snprintf(text, sizeof(text), "SOLO");            break;
        case DISPLAY_BANNER_SOLO_OFF:     snprintf(text, sizeof(text), "SOLO OFF");        break;
        case DISPLAY_BANNER_SOLO_CLEARED: snprintf(text, sizeof(text), "SOLO CLR");        break;
        default:                          snprintf(text, sizeof(text), "ALGO %u", banner); break;
    }
    draw_banner(u8g2, BANNER_TOP, text);
}

void display_seq_draw_frame(u8g2_t *u8g2, const synth_ui_state_t *state, uint16_t bpm)
{
    u8g2_ClearBuffer(u8g2);
    if (state->num_layers == 0) return;

    const seq_layer_t *layer = &state->layers[state->active_layer_idx];
    const uint8_t num_tracks = layer->num_tracks > SEQ_MAX_TRACKS ? SEQ_MAX_TRACKS : layer->num_tracks;
    const step_grid_t grid   = step_grid_layout(num_tracks, layer->num_steps);

    draw_header(u8g2, state, layer, bpm);

    u8g2_SetFont(u8g2, u8g2_font_5x7_tr);
    for (int track = 0; track < num_tracks; track++) {
        const bool highlight_label = state->pitch_edit_held && track == state->selected_track;
        draw_track_row(u8g2, &grid, layer, track, highlight_label);
    }
    draw_beat_separators(u8g2, &grid);
    draw_playhead(u8g2, &grid, state->current_step);
    draw_step_cursor(u8g2, &grid, state->selected_track, state->selected_step);

    if (state->patch_select_held) {
        const char *patch_name = selected_patch_name(state, layer);
        if (patch_name) draw_banner(u8g2, BANNER_TOP, patch_name);
    }
    if (state->banner_frames_left > 0) draw_timed_banner(u8g2, state->banner_code);
}

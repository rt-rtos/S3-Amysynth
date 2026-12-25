#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "sequencer_core.h"
#include "custompatches/fm_voice.h"
#include "synth_ui/eg_shape.h"
#include "amy.h"
#include "seq_clamp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

_Static_assert(FM_VIEW_EG_STAGES == FM_EG_STAGES, "display_fm.h stage count");

static uint8_t s_fm_page        = FM_PAGE_GRAPH;
static uint8_t s_fm_selected_op = FM_OP1;

static uint8_t s_fm_graph_cursor    = FM_GRAPH_CUR_OP_BASE + FM_OP1;
static bool    s_fm_graph_editing   = false;
static uint8_t s_fm_freq_eg_cursor  = FM_FREQ_EG_CUR_OP;
static bool    s_fm_freq_eg_editing = false;

static struct {
    uint8_t           source_op;
    uint8_t           cursor_op;
    bool              targets_replaced;
    fm_route_result_t last_result;
    uint8_t           refused_ops;
} s_fm_link = { .source_op = FM_OP_NONE };

static uint8_t fm_op_number(uint8_t op)
{
    return (uint8_t)(FM_NUM_OPS - op);
}

static bool fm_graph_cursor_on_op(void)
{
    return s_fm_graph_cursor < FM_GRAPH_CUR_FREQ;
}

static uint8_t fm_feedback_op(void)
{
    fm_graph_view_t graph;
    fm_voice_graph(&fm_custom_voice, &graph);
    return graph.fb_op;
}

static uint8_t fm_op_targets(uint8_t op)
{
    fm_graph_view_t graph;
    fm_voice_graph(&fm_custom_voice, &graph);
    return graph.op_targets[op];
}

static uint8_t fm_first_op_in(uint8_t ops)
{
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
        if (ops & fm_op_bit(op)) return op;
    }
    return FM_OP_NONE;
}

bool synth_ui_fm_is_active(void)
{
    return ui_state.ui_mode == UI_MODE_FM && !ui_state.menu_open;
}

bool synth_ui_fm_on_freq_eg_page(void)
{
    return s_fm_page == FM_PAGE_FREQ_EG;
}

static bool fm_graph_page_active(void)
{
    return synth_ui_fm_is_active() && s_fm_page == FM_PAGE_GRAPH;
}

static void fm_format_targets(char *out, size_t size, uint8_t targets)
{
    const int max_joined_with_plus = 3;
    int num_ops = __builtin_popcount(targets & FM_ALL_OPS);
    if (num_ops == 0) { snprintf(out, size, "TO  OUT"); return; }
    if (num_ops == 1) { snprintf(out, size, "TO  OP%u", fm_op_number(fm_first_op_in(targets))); return; }

    char text[FM_ROW_LEN] = "TO ";
    const size_t prefix_len = strlen(text);
    size_t len = prefix_len;
    for (int op = FM_OP1; op >= FM_OP6; op--) {
        if (!(targets & fm_op_bit((uint8_t)op))) continue;
        if (num_ops <= max_joined_with_plus && len > prefix_len) text[len++] = '+';
        text[len++] = (char)('0' + fm_op_number((uint8_t)op));
    }
    text[len] = '\0';
    snprintf(out, size, "%s", text);
}

static void fm_format_freq_coarse(char *out, size_t size, uint8_t op)
{
    if (fm_voice_op_is_fixed(&fm_custom_voice, op)) {
        snprintf(out, size, "FIX %u", (unsigned)(fm_custom_voice.op_fixed_hz[op] + 0.5f));
    } else {
        snprintf(out, size, "RAT %.2f", (double)fm_custom_voice.op_ratio[op]);
    }
}

static void fm_format_freq_fine(char *out, size_t size, uint8_t op)
{
    bool fixed = fm_voice_op_is_fixed(&fm_custom_voice, op);
    float hz = fixed ? fm_custom_voice.op_fixed_hz[op] : FM_A4_HZ * fm_custom_voice.op_ratio[op];
    const char *prefix = fixed ? "HZ " : "A4:";
    const char *suffix = fixed ? "" : "Hz";
    int decimals = hz < 1000.0f ? 1 : 0;
    snprintf(out, size, "%s%.*f%s", prefix, decimals, (double)hz, suffix);
}

static unsigned fm_rounded_percent(float fraction)
{
    return (unsigned)(fraction * 100.0f + 0.5f);
}

static uint8_t fm_round_eg_level(float level)
{
    return (uint8_t)SEQ_CLAMP_INT((int)floorf(level + 0.5f), 0, FM_EG_LEVEL_MAX);
}

static uint8_t fm_amp_to_eg_level(float amp)
{
    if (amp <= 0.0f) return 0u;
    return fm_round_eg_level((float)FM_EG_LEVEL_MAX + FM_EG_LEVELS_PER_DOUBLING * log2f(amp));
}

#define FM_PLOT_SUSTAIN_W         10
#define FM_PLOT_LOG_TIME_SCALE_MS 10.0f

static void fm_plot_stage_widths(const fm_op_env_t *env, int width_px[FM_EG_STAGES])
{
    const int available_px = FM_PLOT_LAST_COLUMN - FM_PLOT_SUSTAIN_W;
    uint32_t stage_ms[FM_EG_STAGES];
    fm_voice_env_times_ms(env, stage_ms);

    float log_time[FM_EG_STAGES], total_log_time = 0.0f;
    for (uint8_t stage = 0; stage < FM_EG_STAGES; stage++) {
        log_time[stage] = logf(1.0f + (float)stage_ms[stage] / FM_PLOT_LOG_TIME_SCALE_MS);
        total_log_time += log_time[stage];
    }

    int used_px = 0, widest = 0;
    for (uint8_t stage = 0; stage < FM_EG_STAGES; stage++) {
        width_px[stage] = 0;
        if (stage_ms[stage] != 0) {
            int proportional_px = (int)((float)available_px * log_time[stage] / total_log_time + 0.5f);
            width_px[stage] = proportional_px < 1 ? 1 : proportional_px;
        }
        used_px += width_px[stage];
        if (width_px[stage] > width_px[widest]) widest = stage;
    }
    int rounding_error_px = available_px - used_px;
    width_px[widest] += rounding_error_px;
}

static void fm_plot_segment(uint8_t plot_level[FM_PLOT_W], uint8_t first_x, uint8_t last_x,
                            uint8_t from_level, uint8_t to_level)
{
    float from_amp = fm_eg_level_to_amp(from_level);
    float to_amp   = fm_eg_level_to_amp(to_level);
    for (uint8_t x = first_x; x <= last_x; x++) {
        float t = (last_x > first_x) ? (float)(x - first_x) / (float)(last_x - first_x) : 1.0f;
        if (to_level > from_level) {
            plot_level[x] = fm_amp_to_eg_level(eg_shape_eval(ENVELOPE_DX7, from_amp, to_amp, t));
        } else {
            plot_level[x] = fm_round_eg_level((float)from_level + ((float)to_level - (float)from_level) * t);
        }
    }
}

static void fm_build_plot(fm_view_t *out, const fm_op_env_t *env)
{
    int width_px[FM_EG_STAGES];
    fm_plot_stage_widths(env, width_px);

    uint8_t *column = out->plot_breakpoint_column;
    column[FM_PLOT_BP_START]       = 0;
    column[FM_PLOT_BP_R1_END]      = (uint8_t)(column[FM_PLOT_BP_START] + width_px[FM_EG_ATTACK]);
    column[FM_PLOT_BP_R2_END]      = (uint8_t)(column[FM_PLOT_BP_R1_END] + width_px[FM_EG_DECAY_1]);
    column[FM_PLOT_BP_R3_END]      = (uint8_t)(column[FM_PLOT_BP_R2_END] + width_px[FM_EG_DECAY_2]);
    column[FM_PLOT_BP_SUSTAIN_END] = (uint8_t)(column[FM_PLOT_BP_R3_END] + FM_PLOT_SUSTAIN_W);
    column[FM_PLOT_BP_R4_END]      = FM_PLOT_LAST_COLUMN;

    const uint8_t start_level   = env->level[FM_EG_RELEASE];
    const uint8_t sustain_level = env->level[FM_EG_DECAY_2];
    const uint8_t bp_level[FM_PLOT_BPS] = {
        start_level, env->level[FM_EG_ATTACK], env->level[FM_EG_DECAY_1],
        sustain_level, sustain_level, env->level[FM_EG_RELEASE],
    };
    for (uint8_t bp = 0; bp + 1 < FM_PLOT_BPS; bp++) {
        fm_plot_segment(out->plot_level, column[bp], column[bp + 1], bp_level[bp], bp_level[bp + 1]);
    }
    memcpy(out->eg_level, env->level, sizeof(out->eg_level));
}

#define FM_CELLS_PER_EG_STAGE 2
_Static_assert(FM_FREQ_EG_CUR_L1 == FM_FREQ_EG_CUR_R1 + 1
               && FM_FREQ_EG_CUR_R2 == FM_FREQ_EG_CUR_R1 + FM_CELLS_PER_EG_STAGE
               && FM_FREQ_EG_CUR_L4 == FM_FREQ_EG_CUR_L1 + 3 * FM_CELLS_PER_EG_STAGE,
               "rate and level cells alternate, stage by stage");

static void fm_build_freq_eg_page(fm_view_t *out)
{
    uint8_t op = s_fm_selected_op;
    const fm_op_env_t *env = &fm_custom_voice.op_env[op];

    snprintf(out->title, sizeof(out->title), "OP%u FREQ/EG", fm_op_number(op));
    snprintf(out->cells[FM_FREQ_EG_CUR_OP], FM_CELL_LEN, "OP  %u", fm_op_number(op));
    snprintf(out->cells[FM_FREQ_EG_CUR_FREQ_MODE], FM_CELL_LEN, "FRQ %s",
             fm_voice_op_is_fixed(&fm_custom_voice, op) ? "FIX" : "RAT");
    fm_format_freq_coarse(out->cells[FM_FREQ_EG_CUR_COARSE], FM_CELL_LEN, op);
    fm_format_freq_fine(out->cells[FM_FREQ_EG_CUR_FINE], FM_CELL_LEN, op);
    for (uint8_t stage = 0; stage < FM_EG_STAGES; stage++) {
        int first_cell = stage * FM_CELLS_PER_EG_STAGE;
        snprintf(out->cells[FM_FREQ_EG_CUR_R1 + first_cell], FM_CELL_LEN, "R%u %2u",
                 (unsigned)(stage + 1), (unsigned)env->rate[stage]);
        snprintf(out->cells[FM_FREQ_EG_CUR_L1 + first_cell], FM_CELL_LEN, "L%2u",
                 (unsigned)env->level[stage]);
    }
    fm_build_plot(out, env);
}

static void fm_format_graph_title(char *out, size_t size)
{
    if (synth_ui_fm_link_active()) {
        switch (s_fm_link.last_result) {
            case FM_ROUTE_LOOP:   snprintf(out, size, "LINK: LOOP");   break;
            case FM_ROUTE_NO_BUS: snprintf(out, size, "LINK: NO BUS"); break;
            default:              snprintf(out, size, "LINK OP%u", fm_op_number(s_fm_link.source_op)); break;
        }
    } else if (fm_custom_voice.algorithm == FM_ALGO_CUSTOM) {
        snprintf(out, size, "FM CUSTOM");
    } else {
        snprintf(out, size, "FM ALG %u", (unsigned)fm_custom_voice.algorithm);
    }
}

static char *fm_panel_row(fm_view_t *out, int cursor)
{
    return out->rows[cursor - FM_GRAPH_CUR_FREQ];
}

static void fm_build_graph_page(fm_view_t *out)
{
    const fm_voice_t *v = &fm_custom_voice;
    uint8_t op = s_fm_selected_op;

    fm_format_graph_title(out->title, sizeof(out->title));
    fm_format_freq_coarse(fm_panel_row(out, FM_GRAPH_CUR_FREQ), FM_ROW_LEN, op);
    snprintf(fm_panel_row(out, FM_GRAPH_CUR_LEVEL), FM_ROW_LEN, "LVL %3u%%", fm_rounded_percent(v->op_level[op]));
    fm_format_targets(fm_panel_row(out, FM_GRAPH_CUR_TARGETS), FM_ROW_LEN, out->graph.op_targets[op]);
    snprintf(fm_panel_row(out, FM_GRAPH_CUR_FEEDBACK), FM_ROW_LEN, "FB  %3u%%", fm_rounded_percent(v->feedback));
    if (v->algorithm == FM_ALGO_CUSTOM) {
        snprintf(fm_panel_row(out, FM_GRAPH_CUR_ALGO), FM_ROW_LEN, "ALG CUST");
    } else {
        snprintf(fm_panel_row(out, FM_GRAPH_CUR_ALGO), FM_ROW_LEN, "ALG %u", (unsigned)v->algorithm);
    }
}

void fm_build_view(fm_view_t *out)
{
    bool on_graph_page = s_fm_page == FM_PAGE_GRAPH;
    memset(out, 0, sizeof(*out));
    fm_voice_graph(&fm_custom_voice, &out->graph);
    out->page                     = s_fm_page;
    out->selected_op              = s_fm_selected_op;
    out->muted_ops                = fm_custom_voice.op_mute_mask;
    out->cursor                   = on_graph_page ? s_fm_graph_cursor  : s_fm_freq_eg_cursor;
    out->editing                  = on_graph_page ? s_fm_graph_editing : s_fm_freq_eg_editing;
    out->selected_op_has_feedback = (out->graph.fb_op == s_fm_selected_op);
    if (synth_ui_fm_link_active()) {
        out->linking          = true;
        out->link_source_op   = s_fm_link.source_op;
        out->link_cursor_op   = s_fm_link.cursor_op;
        out->link_refused_ops = s_fm_link.refused_ops;
    }

    if (on_graph_page) fm_build_graph_page(out);
    else               fm_build_freq_eg_page(out);
}

uint32_t fm_view_build_and_hash(fm_view_t *out)
{
    fm_build_view(out);
    return FNV1A_VALUE(FNV1A_OFFSET, *out);
}

enum { FM_TARGET_RING_OUT = 0, FM_TARGET_RING_FIRST_OP = 1, FM_TARGET_RING_SIZE = 1 + FM_NUM_OPS };

static int fm_target_ring_position(uint8_t targets)
{
    uint8_t op = fm_first_op_in(targets);
    return op == FM_OP_NONE ? FM_TARGET_RING_OUT : FM_TARGET_RING_FIRST_OP + op;
}

static uint8_t fm_target_ring_mask(int position)
{
    return position == FM_TARGET_RING_OUT ? FM_OUT_BIT
                                          : fm_op_bit((uint8_t)(position - FM_TARGET_RING_FIRST_OP));
}

static void fm_step_to_next_valid_target(uint8_t op, int delta)
{
    int position = fm_target_ring_position(fm_op_targets(op));
    int step = (delta > 0) ? 1 : FM_TARGET_RING_SIZE - 1;
    for (int tries = 0; tries < FM_TARGET_RING_SIZE; tries++) {
        position = (position + step) % FM_TARGET_RING_SIZE;
        if (fm_voice_set_op_targets(&fm_custom_voice, op, fm_target_ring_mask(position)) == FM_ROUTE_OK) {
            sequencer_core_fm_voice_changed(FM_PUSH_ROUTING);
            return;
        }
    }
}

static void fm_step_field_and_push(uint8_t op, fm_field_t field, int delta)
{
    fm_voice_step(&fm_custom_voice, op, field, delta);
    sequencer_core_fm_voice_changed(field == FM_FIELD_FEEDBACK ? FM_PUSH_ROUTING : FM_PUSH_OP(op));
}

static void fm_step_algorithm_and_push(int delta)
{
    fm_voice_step_algorithm(&fm_custom_voice, delta);
    sequencer_core_fm_voice_changed(FM_PUSH_ROUTING);
}

static void fm_toggle_fixed_and_push(uint8_t op)
{
    bool now_fixed = fm_voice_toggle_fixed(&fm_custom_voice, op);
    sequencer_core_fm_voice_changed(now_fixed ? FM_PUSH_OP_UNSETTING_RATIO(op) : FM_PUSH_OP(op));
}

static void fm_edit_graph_page_value(int delta)
{
    uint8_t op = s_fm_selected_op;
    switch (s_fm_graph_cursor) {
        case FM_GRAPH_CUR_FREQ:     fm_step_field_and_push(op, FM_FIELD_FREQ_COARSE, delta); break;
        case FM_GRAPH_CUR_LEVEL:    fm_step_field_and_push(op, FM_FIELD_LEVEL, delta);       break;
        case FM_GRAPH_CUR_TARGETS:  fm_step_to_next_valid_target(op, delta);        break;
        case FM_GRAPH_CUR_FEEDBACK: fm_step_field_and_push(op, FM_FIELD_FEEDBACK, delta);    break;
        case FM_GRAPH_CUR_ALGO:     fm_step_algorithm_and_push(delta);                       break;
        default:                    break;
    }
}

static void fm_edit_freq_eg_page_value(int delta)
{
    uint8_t op = s_fm_selected_op;
    int stage = (s_fm_freq_eg_cursor - FM_FREQ_EG_CUR_R1) / FM_CELLS_PER_EG_STAGE;
    switch (s_fm_freq_eg_cursor) {
        case FM_FREQ_EG_CUR_OP:
            s_fm_selected_op = (uint8_t)SEQ_CLAMP_INT((int)op - delta, FM_OP6, FM_OP1);
            break;
        case FM_FREQ_EG_CUR_COARSE:
            fm_step_field_and_push(op, FM_FIELD_FREQ_COARSE, delta);
            break;
        case FM_FREQ_EG_CUR_FINE:
            fm_step_field_and_push(op, FM_FIELD_FREQ_FINE, delta);
            break;
        case FM_FREQ_EG_CUR_R1: case FM_FREQ_EG_CUR_R2: case FM_FREQ_EG_CUR_R3: case FM_FREQ_EG_CUR_R4:
            fm_step_field_and_push(op, (fm_field_t)(FM_FIELD_EG_R1 + stage), delta);
            break;
        case FM_FREQ_EG_CUR_L1: case FM_FREQ_EG_CUR_L2: case FM_FREQ_EG_CUR_L3: case FM_FREQ_EG_CUR_L4:
            fm_step_field_and_push(op, (fm_field_t)(FM_FIELD_EG_L1 + stage), delta);
            break;
        default:
            break;
    }
}

static uint8_t fm_moved_cursor(uint8_t cursor, int delta, int num_positions)
{
    return (uint8_t)SEQ_CLAMP_INT((int)cursor + delta, 0, num_positions - 1);
}

static void fm_move_graph_cursor(int delta)
{
    s_fm_graph_cursor = fm_moved_cursor(s_fm_graph_cursor, delta, FM_GRAPH_CUR_COUNT);
    if (fm_graph_cursor_on_op()) s_fm_selected_op = (uint8_t)(s_fm_graph_cursor - FM_GRAPH_CUR_OP_BASE);
}

static void fm_move_link_cursor(int delta)
{
    s_fm_link.cursor_op   = fm_moved_cursor(s_fm_link.cursor_op, delta, FM_NUM_OPS);
    s_fm_link.last_result = FM_ROUTE_OK;
}

bool synth_ui_fm_handle_encoder(int delta)
{
    if (!synth_ui_fm_is_active()) return false;
    if (delta == 0) return true;

    if (synth_ui_fm_link_active()) {
        fm_move_link_cursor(delta);
    } else if (s_fm_page == FM_PAGE_GRAPH) {
        if (s_fm_graph_editing) fm_edit_graph_page_value(delta);
        else                    fm_move_graph_cursor(delta);
    } else {
        if (s_fm_freq_eg_editing) fm_edit_freq_eg_page_value(delta);
        else s_fm_freq_eg_cursor = fm_moved_cursor(s_fm_freq_eg_cursor, delta, FM_FREQ_EG_CUR_COUNT);
    }
    ui_force_redraw = true;
    return true;
}

static void fm_click_graph_page(void)
{
    bool feedback_is_elsewhere = fm_feedback_op() != s_fm_selected_op;
    if (fm_graph_cursor_on_op()) {
        s_fm_graph_cursor  = FM_GRAPH_CUR_FREQ;
        s_fm_graph_editing = false;
    } else if (s_fm_graph_cursor == FM_GRAPH_CUR_FEEDBACK && !s_fm_graph_editing && feedback_is_elsewhere) {
        fm_voice_set_fb_op(&fm_custom_voice, s_fm_selected_op);
        sequencer_core_fm_voice_changed(FM_PUSH_ROUTING);
    } else {
        s_fm_graph_editing = !s_fm_graph_editing;
    }
}

static void fm_click_freq_eg_page(void)
{
    if (s_fm_freq_eg_cursor == FM_FREQ_EG_CUR_FREQ_MODE) fm_toggle_fixed_and_push(s_fm_selected_op);
    else                                                 s_fm_freq_eg_editing = !s_fm_freq_eg_editing;
}

bool synth_ui_fm_handle_button(void)
{
    if (!synth_ui_fm_is_active()) return false;
    if (synth_ui_fm_link_active())       synth_ui_fm_link_end();
    else if (s_fm_page == FM_PAGE_GRAPH) fm_click_graph_page();
    else                                 fm_click_freq_eg_page();
    ui_force_redraw = true;
    return true;
}

bool synth_ui_fm_toggle_mute(void)
{
    if (!synth_ui_fm_is_active()) return false;
    fm_custom_voice.op_mute_mask ^= fm_op_bit(s_fm_selected_op);
    sequencer_core_fm_voice_changed(FM_PUSH_OP(s_fm_selected_op));
    ui_force_redraw = true;
    return true;
}

bool synth_ui_fm_toggle_page(void)
{
    if (!synth_ui_fm_is_active()) return false;
    synth_ui_fm_link_end();
    s_fm_page = (s_fm_page == FM_PAGE_GRAPH) ? FM_PAGE_FREQ_EG : FM_PAGE_GRAPH;
    if (s_fm_page == FM_PAGE_GRAPH && fm_graph_cursor_on_op()) {
        s_fm_graph_cursor = (uint8_t)(FM_GRAPH_CUR_OP_BASE + s_fm_selected_op);
    }
    ui_force_redraw = true;
    return true;
}

bool synth_ui_fm_step_algorithm(int delta)
{
    if (!synth_ui_fm_is_active()) return false;
    if (delta == 0 || synth_ui_fm_link_active()) return true;
    fm_step_algorithm_and_push(delta);
    ui_force_redraw = true;
    return true;
}

bool synth_ui_fm_link_active(void)
{
    return s_fm_link.source_op != FM_OP_NONE && fm_graph_page_active();
}

void synth_ui_fm_link_end(void)
{
    s_fm_link.source_op   = FM_OP_NONE;
    s_fm_link.last_result = FM_ROUTE_OK;
    s_fm_link.refused_ops = 0;
    ui_force_redraw = true;
}

static bool fm_link_targets_after_click(uint8_t clicked_op, uint8_t *new_targets)
{
    if (clicked_op == s_fm_link.source_op) return false;
    uint8_t clicked_bit = fm_op_bit(clicked_op);
    uint8_t targets = fm_op_targets(s_fm_link.source_op);
    if (!s_fm_link.targets_replaced) {
        *new_targets = clicked_bit;
        return true;
    }
    if (targets == clicked_bit) return false;
    *new_targets = targets ^ clicked_bit;
    return true;
}

static void fm_link_update_refused_ops(void)
{
    s_fm_link.refused_ops = 0;
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
        uint8_t new_targets;
        if (!fm_link_targets_after_click(op, &new_targets)) continue;
        fm_voice_t trial = fm_custom_voice;
        if (fm_voice_set_op_targets(&trial, s_fm_link.source_op, new_targets) != FM_ROUTE_OK) {
            s_fm_link.refused_ops |= fm_op_bit(op);
        }
    }
}

static void fm_link_start(void)
{
    s_fm_link.source_op        = s_fm_selected_op;
    s_fm_link.cursor_op        = s_fm_selected_op;
    s_fm_link.targets_replaced = false;
    s_fm_link.last_result      = FM_ROUTE_OK;
    s_fm_graph_editing         = false;
    fm_link_update_refused_ops();
}

static void fm_link_click(void)
{
    uint8_t new_targets;
    s_fm_link.last_result = FM_ROUTE_OK;
    if (!fm_link_targets_after_click(s_fm_link.cursor_op, &new_targets)) return;
    s_fm_link.last_result = fm_voice_set_op_targets(&fm_custom_voice, s_fm_link.source_op, new_targets);
    if (s_fm_link.last_result != FM_ROUTE_OK) return;
    s_fm_link.targets_replaced = true;
    sequencer_core_fm_voice_changed(FM_PUSH_ROUTING);
    fm_link_update_refused_ops();
}

bool synth_ui_fm_link_button(void)
{
    if (!fm_graph_page_active()) {
        s_fm_link.source_op = FM_OP_NONE;
        return false;
    }
    if (synth_ui_fm_link_active()) fm_link_click();
    else                           fm_link_start();
    ui_force_redraw = true;
    return true;
}

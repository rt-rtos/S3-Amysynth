#include "display_fm.h"
#include "display_draw.h"
#include "custompatches/fm_voice.h"
#include <stdio.h>
#include <string.h>

#define FM_TITLE_Y       8
#define FM_ROW_ASCENT    6
#define FM_VALUE_INDENT  5

#define FM_BOX_W         9
#define FM_BOX_H         7
#define FM_COL_X0        2
#define FM_COL_PITCH     13
#define FM_BOTTOM_Y      55
#define FM_TOP_Y         11
#define FM_ROW_PITCH_MAX 11
#define FM_CARRIER_BOX_Y (FM_BOTTOM_Y - FM_BOX_H + 1)
#define FM_OUTPUT_BUS_Y  (FM_BOTTOM_Y + 1)

#define FM_PANEL_X       82
#define FM_PANEL_Y0      22
#define FM_PANEL_ROW_H   8

#define FM_FREQ_EG_COL0_X       2
#define FM_FREQ_EG_COL1_X       66
#define FM_FREQ_EG_COL_W        64
#define FM_FREQ_EG_Y0           21
#define FM_FREQ_EG_ROW_H        7
#define FM_FREQ_EG_WIDE_ROWS    2
#define FM_FREQ_EG_RATE_X       0
#define FM_FREQ_EG_RATE_W       35
#define FM_FREQ_EG_LEVEL_X      36
#define FM_FREQ_EG_LEVEL_W      14
#define FM_FREQ_EG_PLOT_X       (DISPLAY_WIDTH - FM_PLOT_W)
#define FM_FREQ_EG_PLOT_TOP     (FM_FREQ_EG_Y0 + FM_FREQ_EG_WIDE_ROWS * FM_FREQ_EG_ROW_H - FM_ROW_ASCENT)
#define FM_FREQ_EG_PLOT_BOT     56

#define FM_NO_PARENT     0xFF

_Static_assert(FM_OUTPUT_BUS_Y < DISPLAY_HINT_STRIP_Y, "graph ends above the hint strip");
_Static_assert(FM_PANEL_Y0 + (FM_PANEL_ROWS - 1) * FM_PANEL_ROW_H < DISPLAY_HINT_STRIP_Y,
               "panel ends above the hint strip");
_Static_assert(FM_FREQ_EG_PLOT_BOT < DISPLAY_HINT_STRIP_Y, "plot ends above the hint strip");
_Static_assert(FM_FREQ_EG_CUR_R1 == 2 * FM_FREQ_EG_WIDE_ROWS, "wide cells come first, two per row");
_Static_assert(FM_FREQ_EG_CUR_COUNT - FM_FREQ_EG_CUR_R1 == 2 * FM_VIEW_EG_STAGES,
               "a rate and a level cell per stage");

typedef struct {
    uint8_t parent[FM_NUM_OPS];
    uint8_t col[FM_NUM_OPS];
    uint8_t row[FM_NUM_OPS];
    uint8_t row_count;
    uint8_t placed_ops;
} fm_layout_t;

static uint8_t operator_number(uint8_t op)
{
    return (uint8_t)(FM_NUM_OPS - op);
}

static uint8_t place_subtree(fm_layout_t *layout, uint8_t op, uint8_t col, uint8_t row)
{
    layout->col[op] = col;
    layout->row[op] = row;
    layout->placed_ops |= fm_op_bit(op);
    if (row >= layout->row_count) layout->row_count = (uint8_t)(row + 1);

    uint8_t next_free_col = col;
    for (uint8_t child = 0; child < FM_NUM_OPS; child++) {
        if (layout->parent[child] != op) continue;
        next_free_col = place_subtree(layout, child, next_free_col, (uint8_t)(row + 1));
    }
    bool has_children = next_free_col > col;
    return has_children ? next_free_col : (uint8_t)(col + 1);
}

static uint8_t first_target(uint8_t targets)
{
    for (uint8_t target = 0; target < FM_NUM_OPS; target++) {
        if (targets & fm_op_bit(target)) return target;
    }
    return FM_NO_PARENT;
}

static void place_ops_of_invalid_graph(fm_layout_t *layout, uint8_t next_free_col)
{
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
        if (!(layout->placed_ops & fm_op_bit(op))) layout->col[op] = next_free_col++;
    }
}

static void layout_build(const fm_graph_view_t *graph, fm_layout_t *layout)
{
    memset(layout, 0, sizeof(*layout));
    layout->row_count = 1;
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
        layout->parent[op] = first_target(graph->op_targets[op]);
    }

    uint8_t next_free_col = 0;
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
        if (layout->parent[op] != FM_NO_PARENT) continue;
        next_free_col = place_subtree(layout, op, next_free_col, 0);
    }
    if (layout->placed_ops != FM_ALL_OPS) place_ops_of_invalid_graph(layout, next_free_col);
}

static uint8_t row_pitch(const fm_layout_t *layout)
{
    if (layout->row_count <= 1) return FM_ROW_PITCH_MAX;
    uint8_t pitch = (uint8_t)((FM_CARRIER_BOX_Y - FM_TOP_Y) / (layout->row_count - 1));
    if (pitch > FM_ROW_PITCH_MAX) return FM_ROW_PITCH_MAX;
    if (pitch < FM_BOX_H) return FM_BOX_H;
    return pitch;
}

static uint8_t box_x(const fm_layout_t *layout, uint8_t op)
{
    return (uint8_t)(FM_COL_X0 + layout->col[op] * FM_COL_PITCH);
}

static uint8_t box_centre_x(const fm_layout_t *layout, uint8_t op)
{
    return (uint8_t)(box_x(layout, op) + FM_BOX_W / 2);
}

static uint8_t box_y(const fm_layout_t *layout, uint8_t op)
{
    return (uint8_t)(FM_CARRIER_BOX_Y - layout->row[op] * row_pitch(layout));
}

static void draw_connector(u8g2_t *u8g2, const fm_layout_t *layout, uint8_t modulator, uint8_t target)
{
    uint8_t from_x   = box_centre_x(layout, modulator);
    uint8_t to_x     = box_centre_x(layout, target);
    uint8_t from_y   = (uint8_t)(box_y(layout, modulator) + FM_BOX_H);
    uint8_t to_y     = box_y(layout, target);
    uint8_t left     = (from_x < to_x) ? from_x : to_x;
    uint8_t distance = (uint8_t)((from_x < to_x) ? to_x - from_x : from_x - to_x);

    bool no_gap_between_rows = (to_y <= from_y);
    if (no_gap_between_rows) {
        if (distance > 0) u8g2_DrawHLine(u8g2, left, to_y, distance);
        return;
    }
    if (distance == 0) {
        u8g2_DrawVLine(u8g2, from_x, from_y, (uint8_t)(to_y - from_y));
        return;
    }
    uint8_t mid_y = (uint8_t)((from_y + to_y) / 2);
    u8g2_DrawVLine(u8g2, from_x, from_y, (uint8_t)(mid_y - from_y + 1));
    u8g2_DrawHLine(u8g2, left, mid_y, (uint8_t)(distance + 1));
    u8g2_DrawVLine(u8g2, to_x, mid_y, (uint8_t)(to_y - mid_y));
}

static void draw_connectors(u8g2_t *u8g2, const fm_layout_t *layout, const fm_graph_view_t *graph)
{
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
        for (uint8_t target = 0; target < FM_NUM_OPS; target++) {
            if (graph->op_targets[op] & fm_op_bit(target)) draw_connector(u8g2, layout, op, target);
        }
    }
}

static void draw_output_bus(u8g2_t *u8g2, const fm_layout_t *layout, const fm_graph_view_t *graph)
{
    uint8_t left = UINT8_MAX, right = 0;
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
        if (!(graph->op_targets[op] & FM_OUT_BIT)) continue;
        uint8_t x = box_centre_x(layout, op);
        if (x < left)  left = x;
        if (x > right) right = x;
        u8g2_DrawPixel(u8g2, x, (uint8_t)(box_y(layout, op) + FM_BOX_H));
    }
    if (left <= right) u8g2_DrawHLine(u8g2, left, FM_OUTPUT_BUS_Y, (uint8_t)(right - left + 1));
}

static void draw_feedback_loop(u8g2_t *u8g2, uint8_t x, uint8_t y)
{
    uint8_t box_end  = (uint8_t)(x + FM_BOX_W);
    uint8_t loop_top = (uint8_t)(y - 2);
    u8g2_DrawHLine(u8g2, box_end, (uint8_t)(y + 3), 3);
    u8g2_DrawVLine(u8g2, (uint8_t)(box_end + 2), loop_top, 6);
    u8g2_DrawHLine(u8g2, (uint8_t)(box_end - 2), loop_top, 5);
    u8g2_DrawVLine(u8g2, (uint8_t)(box_end - 2), loop_top, 2);
}

static bool op_has_outer_frame(const fm_view_t *view, uint8_t op)
{
    if (view->linking) return op == view->link_source_op || op == view->link_cursor_op;
    return view->cursor == FM_GRAPH_CUR_OP_BASE + op;
}

static void draw_operator(u8g2_t *u8g2, const fm_view_t *view, uint8_t op, uint8_t x, uint8_t y)
{
    char digit[2]     = { (char)('0' + operator_number(op)), '\0' };
    bool selected     = (view->selected_op == op);
    bool link_refused = view->linking && (view->link_refused_ops & fm_op_bit(op));

    if (selected) {
        u8g2_DrawBox(u8g2, x, y, FM_BOX_W, FM_BOX_H);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    } else if (link_refused) {
        display_draw_frame_dotted(u8g2, x, y, FM_BOX_W, FM_BOX_H);
    } else {
        u8g2_DrawFrame(u8g2, x, y, FM_BOX_W, FM_BOX_H);
    }
    u8g2_DrawStr(u8g2, (uint8_t)(x + 3), (uint8_t)(y + FM_ROW_ASCENT), digit);
    if (view->muted_ops & fm_op_bit(op)) {
        u8g2_DrawLine(u8g2, x, (uint8_t)(y + FM_BOX_H - 1), (uint8_t)(x + FM_BOX_W - 1), y);
    }
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);

    if (op_has_outer_frame(view, op)) {
        u8g2_DrawFrame(u8g2, (uint8_t)(x - 2), (uint8_t)(y - 2), FM_BOX_W + 4, FM_BOX_H + 4);
    }
    if (view->graph.fb_op == op) draw_feedback_loop(u8g2, x, y);
}

static void draw_panel_row(u8g2_t *u8g2, uint8_t baseline, const char *text,
                           bool selected, bool editing, bool struck)
{
    const uint8_t text_x = FM_PANEL_X + FM_VALUE_INDENT;
    if (selected && editing) {
        u8g2_DrawBox(u8g2, text_x - 1, (uint8_t)(baseline - FM_ROW_ASCENT),
                     DISPLAY_WIDTH - (text_x - 1), FM_PANEL_ROW_H);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    } else if (selected) {
        u8g2_DrawStr(u8g2, FM_PANEL_X, baseline, ">");
    }
    u8g2_DrawStr(u8g2, text_x, baseline, text);
    if (struck) {
        u8g2_DrawHLine(u8g2, text_x, (uint8_t)(baseline - 3), (uint8_t)u8g2_GetStrWidth(u8g2, text));
    }
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

static void draw_page_graph(u8g2_t *u8g2, const fm_view_t *view)
{
    char selected_name[6];
    snprintf(selected_name, sizeof(selected_name), "OP%u", (unsigned)operator_number(view->selected_op));
    u8g2_DrawStr(u8g2, 106, FM_TITLE_Y, selected_name);

    fm_layout_t layout;
    layout_build(&view->graph, &layout);
    draw_connectors(u8g2, &layout, &view->graph);
    draw_output_bus(u8g2, &layout, &view->graph);

    u8g2_SetFont(u8g2, u8g2_font_4x6_tr);
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
        draw_operator(u8g2, view, op, box_x(&layout, op), box_y(&layout, op));
    }
    for (uint8_t i = 0; i < FM_PANEL_ROWS; i++) {
        uint8_t field = (uint8_t)(FM_GRAPH_CUR_FREQ + i);
        draw_panel_row(u8g2, (uint8_t)(FM_PANEL_Y0 + i * FM_PANEL_ROW_H), view->rows[i],
                       !view->linking && view->cursor == field, view->editing,
                       field == FM_GRAPH_CUR_FEEDBACK && !view->selected_op_has_feedback);
    }
}

static uint8_t plot_y(uint8_t level)
{
    const uint16_t height = FM_FREQ_EG_PLOT_BOT - FM_FREQ_EG_PLOT_TOP;
    if (level > FM_EG_LEVEL_MAX) level = FM_EG_LEVEL_MAX;
    return (uint8_t)(FM_FREQ_EG_PLOT_BOT - (level * height + FM_EG_LEVEL_MAX / 2) / FM_EG_LEVEL_MAX);
}

typedef struct {
    bool    dotted;
    bool    thick;
    uint8_t dot_phase;
} plot_pen_t;

static void pen_dot(u8g2_t *u8g2, plot_pen_t *pen, int x, int y)
{
    bool is_gap = pen->dotted && (pen->dot_phase++ & 1u);
    if (is_gap) return;
    u8g2_DrawPixel(u8g2, (uint8_t)x, (uint8_t)y);
    if (pen->thick) u8g2_DrawPixel(u8g2, (uint8_t)x, (uint8_t)(y - 1));
}

static void pen_line_to_next_column(u8g2_t *u8g2, plot_pen_t *pen, int x, int y, int next_y)
{
    const int next_x = x + 1;
    const int dy     = (next_y > y) ? next_y - y : y - next_y;
    const int step_y = (next_y > y) ? 1 : -1;
    int error = 1 - dy;
    while (x != next_x || y != next_y) {
        int doubled_error = 2 * error;
        if (doubled_error >= -dy) { error -= dy; x++; }
        if (doubled_error <= 1)   { error++; y += step_y; }
        pen_dot(u8g2, pen, x, y);
    }
}

enum { NO_EG_STAGE = -1, LAST_EG_STAGE = FM_VIEW_EG_STAGES - 1 };

static int eg_stage_under_cursor(uint8_t cursor, uint8_t first_stage_cell)
{
    int offset = cursor - first_stage_cell;
    if (offset < 0 || offset >= 2 * FM_VIEW_EG_STAGES || offset % 2 != 0) return NO_EG_STAGE;
    return offset / 2;
}

static void draw_instant_jump(u8g2_t *u8g2, uint8_t x, uint8_t from_level, uint8_t to_level)
{
    uint8_t from_y = plot_y(from_level), to_y = plot_y(to_level);
    uint8_t top    = (from_y < to_y) ? from_y : to_y;
    uint8_t bottom = (from_y < to_y) ? to_y : from_y;
    u8g2_DrawBox(u8g2, x, top, 2, (uint8_t)(bottom - top + 1u));
}

static void draw_level_mark(u8g2_t *u8g2, uint8_t plot_column, uint8_t level)
{
    u8g2_DrawBox(u8g2, (uint8_t)(FM_FREQ_EG_PLOT_X + plot_column - 1u), (uint8_t)(plot_y(level) - 1u), 3, 3);
}

static void draw_eg_plot(u8g2_t *u8g2, const fm_view_t *view, bool dotted)
{
    static const uint8_t stage_start[FM_VIEW_EG_STAGES] = {
        FM_PLOT_BP_START, FM_PLOT_BP_R1_END, FM_PLOT_BP_R2_END, FM_PLOT_BP_SUSTAIN_END,
    };
    static const uint8_t stage_end[FM_VIEW_EG_STAGES] = {
        FM_PLOT_BP_R1_END, FM_PLOT_BP_R2_END, FM_PLOT_BP_R3_END, FM_PLOT_BP_R4_END,
    };
    const uint8_t *bp_column   = view->plot_breakpoint_column;
    const uint8_t *trace_level = view->plot_level;
    const int rate_stage  = eg_stage_under_cursor(view->cursor, FM_FREQ_EG_CUR_R1);
    const int level_stage = eg_stage_under_cursor(view->cursor, FM_FREQ_EG_CUR_L1);

    plot_pen_t pen = { .dotted = dotted };
    for (uint8_t bp = FM_PLOT_BP_START; bp < FM_PLOT_BP_R4_END; bp++) {
        pen.thick = (rate_stage != NO_EG_STAGE && stage_start[rate_stage] == bp);
        for (uint8_t col = bp_column[bp]; col < bp_column[bp + 1u]; col++) {
            uint8_t y = plot_y(trace_level[col]);
            if (col == 0) pen_dot(u8g2, &pen, FM_FREQ_EG_PLOT_X, y);
            pen_line_to_next_column(u8g2, &pen, FM_FREQ_EG_PLOT_X + col, y, plot_y(trace_level[col + 1u]));
        }
        if (pen.thick && bp_column[bp] == bp_column[bp + 1u]) {
            int previous_stage = (rate_stage == 0) ? LAST_EG_STAGE : rate_stage - 1;
            draw_instant_jump(u8g2, (uint8_t)(FM_FREQ_EG_PLOT_X + bp_column[bp]),
                              view->eg_level[previous_stage], view->eg_level[rate_stage]);
        }
    }

    if (level_stage != NO_EG_STAGE) {
        draw_level_mark(u8g2, bp_column[stage_end[level_stage]], view->eg_level[level_stage]);
    }
    if (level_stage == LAST_EG_STAGE) {
        draw_level_mark(u8g2, bp_column[FM_PLOT_BP_START], view->eg_level[LAST_EG_STAGE]);
    }
}

static void draw_wide_cell(u8g2_t *u8g2, uint8_t x, uint8_t baseline, const char *text,
                           bool selected, bool editing)
{
    uint8_t text_x = (uint8_t)(x + FM_VALUE_INDENT);
    if (selected && editing) {
        u8g2_DrawBox(u8g2, (uint8_t)(text_x - 1), (uint8_t)(baseline - FM_ROW_ASCENT),
                     FM_FREQ_EG_COL_W - 6, FM_FREQ_EG_ROW_H);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    } else if (selected) {
        u8g2_DrawStr(u8g2, x, baseline, ">");
    }
    u8g2_DrawStr(u8g2, text_x, baseline, text);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

static void draw_eg_cell(u8g2_t *u8g2, uint8_t x, uint8_t w, uint8_t baseline, const char *text,
                         bool selected, bool editing)
{
    uint8_t top = (uint8_t)(baseline - FM_ROW_ASCENT);
    if (selected && editing) {
        u8g2_DrawBox(u8g2, x, top, w, FM_FREQ_EG_ROW_H);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    } else if (selected) {
        u8g2_DrawFrame(u8g2, x, top, w, FM_FREQ_EG_ROW_H);
    }
    u8g2_DrawStr(u8g2, (uint8_t)(x + 2), baseline, text);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

static void draw_page_freq_eg(u8g2_t *u8g2, const fm_view_t *view)
{
    bool muted = (view->muted_ops & fm_op_bit(view->selected_op)) != 0u;
    if (muted) u8g2_DrawStr(u8g2, 104, FM_TITLE_Y, "MUTE");

    u8g2_SetFont(u8g2, u8g2_font_4x6_tr);
    for (uint8_t c = 0; c < FM_FREQ_EG_CUR_COUNT; c++) {
        uint8_t baseline = (uint8_t)(FM_FREQ_EG_Y0 + (c / 2u) * FM_FREQ_EG_ROW_H);
        bool    in_right_column = (c % 2u) != 0u;
        bool    selected = (view->cursor == c);
        if (c < FM_FREQ_EG_CUR_R1) {
            draw_wide_cell(u8g2, in_right_column ? FM_FREQ_EG_COL1_X : FM_FREQ_EG_COL0_X, baseline,
                           view->cells[c], selected, view->editing);
        } else if (in_right_column) {
            draw_eg_cell(u8g2, FM_FREQ_EG_LEVEL_X, FM_FREQ_EG_LEVEL_W, baseline,
                         view->cells[c], selected, view->editing);
        } else {
            draw_eg_cell(u8g2, FM_FREQ_EG_RATE_X, FM_FREQ_EG_RATE_W, baseline,
                         view->cells[c], selected, view->editing);
        }
    }
    draw_eg_plot(u8g2, view, muted);
}

void display_fm_draw_frame(u8g2_t *u8g2, const fm_view_t *view)
{
    u8g2_ClearBuffer(u8g2);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);
    u8g2_DrawStr(u8g2, 2, FM_TITLE_Y, view ? view->title : "FM");
    if (view == NULL) return;

    if (view->page == FM_PAGE_FREQ_EG) draw_page_freq_eg(u8g2, view);
    else                               draw_page_graph(u8g2, view);
}

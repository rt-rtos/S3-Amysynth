#include "display_drop.h"
#include "drop_core.h"
#include "priv_display_widgets.h"
#include <stdlib.h>

#define HEADER_ROW_H     8
#define FIRST_ROW_TOP    0
#define SECOND_ROW_TOP   HEADER_ROW_H
#define HEADER_FIELD_GAP 6
#define BALL_SIZE        2
#define BANNER_TOP       32
#define Q8_ONE           256u

typedef struct {
    int8_t dx;
    int8_t dy;
} pixel_offset_t;

static const pixel_offset_t segment_half_extents[] = {
    { 4, 0 }, { 4, 2 }, { 3, 3 }, { 2, 4 }, { 0, 4 }, { -2, 4 }, { -3, 3 }, { -4, 2 },
};
_Static_assert(sizeof(segment_half_extents) / sizeof(segment_half_extents[0]) == DROP_SEG_ANGLES,
               "one half extent per segment angle");

static int max_int(int a, int b) { return a > b ? a : b; }
static int min_int(int a, int b) { return a < b ? a : b; }
static int sign_of(int value)    { return (value > 0) - (value < 0); }

static int cell_left(uint8_t col)     { return DROP_VIEW_X0 + col * DROP_VIEW_CELL_W; }
static int cell_top(uint8_t row)      { return DROP_VIEW_Y0 + row * DROP_VIEW_CELL_H; }
static int cell_center_x(uint8_t col) { return cell_left(col) + DROP_VIEW_CELL_W / 2; }
static int cell_center_y(uint8_t row) { return cell_top(row) + DROP_VIEW_CELL_H / 2; }

static int rounded_percent_of(int span, int percent)
{
    const int scaled = span * percent;
    return scaled >= 0 ? (scaled + 50) / 100 : -((-scaled + 50) / 100);
}

static void draw_dotted_line(u8g2_t *u8g2, int x0, int y0, int x1, int y1)
{
    const int length  = max_int(abs(x1 - x0), abs(y1 - y0));
    const int divisor = max_int(length, 1);
    for (int i = 0; i <= length; i += 2) {
        u8g2_DrawPixel(u8g2, x0 + ((x1 - x0) * i + length / 2) / divisor,
                       y0 + ((y1 - y0) * i + length / 2) / divisor);
    }
}

static void draw_split_mark(u8g2_t *u8g2, const drop_view_seg_t *segment, pixel_offset_t half)
{
    const int to_right = half.dx < 0 ? -1 : 1;
    const int left_x   = cell_center_x(segment->col) - to_right * half.dx;
    const int left_y   = cell_center_y(segment->row) - to_right * half.dy;

    const int percent_left = min_int(segment->split_left_percent, 100);
    const int mark_x = left_x + rounded_percent_of(to_right * 2 * half.dx, percent_left);
    const int mark_y = left_y + rounded_percent_of(to_right * 2 * half.dy, percent_left);

    const int normal_x = sign_of(-half.dy);
    const int normal_y = sign_of(half.dx);
    u8g2_DrawPixel(u8g2, mark_x + normal_x, mark_y + normal_y);
    u8g2_DrawPixel(u8g2, mark_x - normal_x, mark_y - normal_y);
}

static void draw_segment(u8g2_t *u8g2, const drop_view_seg_t *segment)
{
    const uint8_t angle       = segment->angle < DROP_SEG_ANGLES ? segment->angle : 0;
    const pixel_offset_t half = segment_half_extents[angle];
    const int center_x = cell_center_x(segment->col);
    const int center_y = cell_center_y(segment->row);
    const int x0 = center_x - half.dx;
    const int y0 = center_y - half.dy;
    const int x1 = center_x + half.dx;
    const int y1 = center_y + half.dy;

    if (segment->type == DROP_SEG_DAMP) draw_dotted_line(u8g2, x0, y0, x1, y1);
    else                                u8g2_DrawLine(u8g2, x0, y0, x1, y1);
    if (segment->type == DROP_SEG_SPLIT) draw_split_mark(u8g2, segment, half);
}

static uint8_t draw_header_text(u8g2_t *u8g2, uint8_t x, uint8_t row_top, const char *text,
                                bool selected, bool editing)
{
    const uint8_t text_w   = text_width(u8g2, text);
    const uint8_t baseline = row_top + 6;
    const int frame_x      = max_int(x - 1, 0);
    const int frame_w      = text_w + 2;

    if (selected && editing) {
        u8g2_DrawBox(u8g2, frame_x, row_top, frame_w, HEADER_ROW_H);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    } else if (selected) {
        u8g2_DrawFrame(u8g2, frame_x, row_top, frame_w, HEADER_ROW_H);
    }
    u8g2_DrawStr(u8g2, x, baseline, text);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);

    const uint8_t next_field_x = x + text_w + HEADER_FIELD_GAP;
    return next_field_x;
}

static uint8_t draw_field(u8g2_t *u8g2, const drop_view_t *view, uint8_t x, uint8_t row_top,
                          const char *text, uint8_t cursor_stop)
{
    return draw_header_text(u8g2, x, row_top, text, view->cursor == cursor_stop, view->editing);
}

static const char *enable_text(const drop_view_t *view)
{
    if (!view->enabled) return "OFF";
    return view->muted ? "MUTE" : "ON";
}

static void draw_voice_header_row(u8g2_t *u8g2, const drop_view_t *view)
{
    char patch[12];
    snprintf(patch, sizeof(patch), "P%u", view->patch);

    uint8_t x = TEXT_X;
    x = draw_field(u8g2, view, x, FIRST_ROW_TOP, enable_text(view), DROP_CUR_ENABLE);
    x = draw_field(u8g2, view, x, FIRST_ROW_TOP, view->focus == DROP_VOICE_MAIN ? "DROP" : "SUB",
                   DROP_CUR_FOCUS);
    x = draw_header_text(u8g2, x, FIRST_ROW_TOP, patch, view->patch_select, false);
    x = draw_field(u8g2, view, x, FIRST_ROW_TOP, view->root_name, DROP_CUR_ROOT);
    draw_field(u8g2, view, x, FIRST_ROW_TOP, view->scale_str ? view->scale_str : "?",
               DROP_CUR_SCALE);
}

static void draw_loop_header_row(u8g2_t *u8g2, const drop_view_t *view)
{
    char text[12];
    uint8_t x = TEXT_X;

    snprintf(text, sizeof(text), "%uBAR", view->loop_bars);
    x = draw_field(u8g2, view, x, SECOND_ROW_TOP, text, DROP_CUR_BARS);

    snprintf(text, sizeof(text), "%04X%s", view->seed16, view->seed_frozen ? "*" : "");
    x = draw_field(u8g2, view, x, SECOND_ROW_TOP, text, DROP_CUR_SEED);

    x = draw_field(u8g2, view, x, SECOND_ROW_TOP, view->rate_str ? view->rate_str : "?",
                   DROP_CUR_RATE);

    snprintf(text, sizeof(text), "R+%u", view->degrees_per_row);
    x = draw_field(u8g2, view, x, SECOND_ROW_TOP, text, DROP_CUR_DEGREES_PER_ROW);

    const unsigned bounce_percent = (view->bounce_q8 * 100u + Q8_ONE / 2) / Q8_ONE;
    snprintf(text, sizeof(text), "B.%02u", bounce_percent);
    draw_field(u8g2, view, x, SECOND_ROW_TOP, text, DROP_CUR_BOUNCE);
}

static void draw_spawner_chevron(u8g2_t *u8g2, uint8_t col)
{
    const int half_w = 3;
    const int tip_x  = cell_center_x(col);
    const int tip_y  = DROP_VIEW_Y0 + 3;
    u8g2_DrawLine(u8g2, tip_x - half_w, DROP_VIEW_Y0, tip_x, tip_y);
    u8g2_DrawLine(u8g2, tip_x + half_w, DROP_VIEW_Y0, tip_x, tip_y);
}

static void draw_hatched_cell(u8g2_t *u8g2, int left, int top)
{
    const int right  = left + DROP_VIEW_CELL_W - 1;
    const int bottom = top + DROP_VIEW_CELL_H - 1;
    u8g2_DrawFrame(u8g2, left, top, DROP_VIEW_CELL_W, DROP_VIEW_CELL_H);
    u8g2_DrawLine(u8g2, left + 2, bottom, right, top + 1);
    u8g2_DrawLine(u8g2, left, top + 3, left + 3, top);
}

static void draw_jackpot_cells(u8g2_t *u8g2, const drop_view_t *view)
{
    for (uint8_t cell = 0; cell < DROP_VIEW_CELLS; cell++) {
        const bool is_jackpot = (view->jackpot[cell / 8] >> (cell % 8)) & 1;
        if (is_jackpot)
            draw_hatched_cell(u8g2, cell_left(cell % DROP_VIEW_COLS),
                              cell_top(cell / DROP_VIEW_COLS));
    }
}

static void draw_balls(u8g2_t *u8g2, const drop_view_t *view)
{
    for (uint8_t i = 0; i < view->ball_count && i < DROP_VIEW_BALLS; i++) {
        const int x = min_int(DROP_VIEW_X0 + view->balls[i].x, DISPLAY_WIDTH - BALL_SIZE);
        const int y = min_int(DROP_VIEW_Y0 + view->balls[i].y, DISPLAY_HEIGHT - BALL_SIZE);
        u8g2_DrawBox(u8g2, x, y, BALL_SIZE, BALL_SIZE);
    }
}

static void draw_cell_cursor(u8g2_t *u8g2, uint8_t cell, bool editing)
{
    const int left   = cell_left(cell % DROP_VIEW_COLS);
    const int top    = cell_top(cell / DROP_VIEW_COLS);
    const int right  = left + DROP_VIEW_CELL_W - 1;
    const int bottom = top + DROP_VIEW_CELL_H - 1;
    if (editing) {
        u8g2_DrawFrame(u8g2, left, top, DROP_VIEW_CELL_W, DROP_VIEW_CELL_H);
    } else {
        draw_dotted_line(u8g2, left, top, right, top);
        draw_dotted_line(u8g2, left, bottom, right, bottom);
        draw_dotted_line(u8g2, left, top, left, bottom);
        draw_dotted_line(u8g2, right, top, right, bottom);
    }
}

static void draw_playfield(u8g2_t *u8g2, const drop_view_t *view)
{
    draw_spawner_chevron(u8g2, view->spawn_col);
    draw_jackpot_cells(u8g2, view);
    for (uint8_t i = 0; i < view->seg_count && i < DROP_VIEW_SEGS; i++)
        draw_segment(u8g2, &view->segs[i]);
    draw_balls(u8g2, view);
    if (view->cursor >= DROP_CUR_CELL0 && view->cursor < DROP_CUR_COUNT)
        draw_cell_cursor(u8g2, view->cursor - DROP_CUR_CELL0, view->editing);
}

void display_drop_draw_frame(u8g2_t *u8g2, const drop_view_t *view)
{
    u8g2_ClearBuffer(u8g2);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    if (view == NULL) return;

    u8g2_SetFont(u8g2, u8g2_font_4x6_tr);
    draw_voice_header_row(u8g2, view);
    draw_loop_header_row(u8g2, view);
    draw_playfield(u8g2, view);

    if (view->patch_select && view->patch_name) draw_banner(u8g2, BANNER_TOP, view->patch_name);
    if (view->banner) draw_banner(u8g2, BANNER_TOP, view->banner);
}

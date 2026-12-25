#include "display_ticklane.h"
#include "display_draw.h"
#include "priv_display_widgets.h"

typedef struct {
    int x;
    int y;
    int col_pitch;
    int row_pitch;
    int cell_w;
    int cell_h;
    int rows;
} lane_geometry_t;

typedef enum { CELL_FREE, CELL_MARK, CELL_DIM_MARK } cell_content_t;

static cell_content_t cell_content(const ticklane_view_t *view, int col, int value)
{
    for (int i = 0; i < view->n_marks && i < TICKLANE_MAX_MARKS; i++) {
        if (view->marks[i].col == col && view->marks[i].value == value)
            return view->marks[i].dim ? CELL_DIM_MARK : CELL_MARK;
    }
    return CELL_FREE;
}

static bool column_is_blocked(const ticklane_view_t *view, int col)
{
    return col < TICKLANE_MAX_COLS && view->column_blocked[col];
}

static void draw_cells(u8g2_t *u8g2, const lane_geometry_t *lane, const ticklane_view_t *view)
{
    for (int col = 0; col < view->cols; col++) {
        const bool hide_free_cells = column_is_blocked(view, col);
        for (int row = 0; row < lane->rows; row++) {
            const int x = lane->x + col * lane->col_pitch;
            const int y = lane->y + row * lane->row_pitch;
            switch (cell_content(view, col, view->value_max - row)) {
                case CELL_MARK:
                    u8g2_DrawBox(u8g2, x, y, lane->cell_w, lane->cell_h);
                    break;
                case CELL_DIM_MARK:
                    display_draw_frame_dotted(u8g2, x, y, lane->cell_w, lane->cell_h);
                    break;
                case CELL_FREE:
                    if (!hide_free_cells) u8g2_DrawFrame(u8g2, x, y, lane->cell_w, lane->cell_h);
                    break;
            }
        }
    }
}

static void invert_column_cells(u8g2_t *u8g2, const lane_geometry_t *lane, int col)
{
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_XOR);
    for (int row = 0; row < lane->rows; row++) {
        u8g2_DrawBox(u8g2, lane->x + col * lane->col_pitch, lane->y + row * lane->row_pitch,
                     lane->cell_w, lane->cell_h);
    }
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
}

static void draw_caret_below(u8g2_t *u8g2, const lane_geometry_t *lane, int col)
{
    const int apex_x = lane->x + col * lane->col_pitch + lane->col_pitch / 2;
    const int apex_y = lane->y + lane->rows * lane->row_pitch;
    for (int line = 0; line < TICKLANE_CARET_H; line++) {
        u8g2_DrawHLine(u8g2, apex_x - line, apex_y + line, 2 * line + 1);
    }
}

void display_ticklane_draw(u8g2_t *u8g2, int x, int y, int col_pitch, int row_pitch,
                           const ticklane_view_t *view)
{
    if (u8g2 == NULL || view == NULL || view->cols == 0 || view->value_max < view->value_min) return;

    const lane_geometry_t lane = {
        .x = x,
        .y = y,
        .col_pitch = col_pitch,
        .row_pitch = row_pitch,
        .cell_w = col_pitch - 1,
        .cell_h = row_pitch - 1,
        .rows = view->value_max - view->value_min + 1,
    };

    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    draw_cells(u8g2, &lane, view);
    if (view->cursor_col < view->cols) {
        if (view->cursor_flash) invert_column_cells(u8g2, &lane, view->cursor_col);
        draw_caret_below(u8g2, &lane, view->cursor_col);
    }
}

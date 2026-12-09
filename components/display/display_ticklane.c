#include "display_ticklane.h"

static void tl_dotted_vline(u8g2_t *u8g2, int x, int y, int h)
{
    for (int i = 0; i < h; i += 2) u8g2_DrawPixel(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)(y + i));
}

static void tl_dotted_hline(u8g2_t *u8g2, int x, int y, int w)
{
    for (int i = 0; i < w; i += 2) u8g2_DrawPixel(u8g2, (u8g2_uint_t)(x + i), (u8g2_uint_t)y);
}

void display_ticklane_draw(u8g2_t *u8g2, int x, int y, int col_w, int row_h,
                           const ticklane_view_t *v)
{
    if (u8g2 == NULL || v == NULL || v->cols == 0 || v->row_max < v->row_min) return;

    int rows = v->row_max - v->row_min + 1;
    int w = v->cols * col_w + 1;
    int h = rows * row_h + 1;

    u8g2_SetDrawColor(u8g2, 1);
    u8g2_DrawFrame(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)y, (u8g2_uint_t)w, (u8g2_uint_t)h);

    /* Interior grid: dotted beat lines (every 3 columns), the solid origin,
     * the dotted zero row through the middle of its cells. */
    for (int c = 3; c < v->cols; c += 3) {
        if (c != v->origin_col) tl_dotted_vline(u8g2, x + c * col_w, y + 2, h - 3);
    }
    if (v->origin_col > 0 && v->origin_col < v->cols) {
        u8g2_DrawVLine(u8g2, (u8g2_uint_t)(x + v->origin_col * col_w), (u8g2_uint_t)y,
                       (u8g2_uint_t)h);
    }
    if (v->row_min <= 0 && v->row_max >= 0) {
        int zy = y + (v->row_max * row_h) + row_h / 2;
        tl_dotted_hline(u8g2, x + 2, zy, w - 3);
    }

    for (uint8_t i = 0; i < v->n_marks && i < TICKLANE_MAX_MARKS; i++) {
        uint8_t col = v->marks[i].col;
        int8_t  row = v->marks[i].row;
        if (col >= v->cols || row < v->row_min || row > v->row_max) continue;
        int mx = x + col * col_w + 1;
        int my = y + (v->row_max - row) * row_h + 1;
        if (v->marks[i].dim) {
            u8g2_DrawFrame(u8g2, (u8g2_uint_t)mx, (u8g2_uint_t)my,
                           (u8g2_uint_t)(col_w - 1), (u8g2_uint_t)(row_h - 1));
        } else {
            u8g2_DrawBox(u8g2, (u8g2_uint_t)mx, (u8g2_uint_t)my,
                         (u8g2_uint_t)(col_w - 1), (u8g2_uint_t)(row_h - 1));
        }
    }

    if (v->cursor_col < v->cols) {
        int cx = x + v->cursor_col * col_w;
        if (v->cursor_flash) {
            /* XOR the column's interior only: frame and separators stay. */
            u8g2_SetDrawColor(u8g2, 2);
            u8g2_DrawBox(u8g2, (u8g2_uint_t)(cx + 1), (u8g2_uint_t)(y + 1),
                         (u8g2_uint_t)(col_w - 1), (u8g2_uint_t)(h - 2));
            u8g2_SetDrawColor(u8g2, 1);
        }
        /* Caret under the lane, apex up, centred on the column. */
        int ax = cx + col_w / 2;
        for (int i = 0; i < TICKLANE_CARET_H; i++) {
            u8g2_DrawHLine(u8g2, (u8g2_uint_t)(ax - i), (u8g2_uint_t)(y + h + i),
                           (u8g2_uint_t)(2 * i + 1));
        }
    }
}

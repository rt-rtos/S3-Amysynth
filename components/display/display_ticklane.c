#include "display_ticklane.h"
#include "display_draw.h"
#include <stdbool.h>

void display_ticklane_draw(u8g2_t *u8g2, int x, int y, int col_w, int row_h,
                           const ticklane_view_t *v)
{
    if (u8g2 == NULL || v == NULL || v->cols == 0 || v->row_max < v->row_min) return;

    int rows = v->row_max - v->row_min + 1;
    int bw = col_w - 1, bh = row_h - 1;
    int lane_h = rows * row_h - 1;          /* box rows, gutter below excluded */
    uint16_t blocked = (uint16_t)(v->blocked_lo | (v->blocked_hi << 8));

    u8g2_SetDrawColor(u8g2, 1);

    if (v->origin_col > 0 && v->origin_col < v->cols) {
        u8g2_DrawVLine(u8g2, (u8g2_uint_t)(x + v->origin_col * col_w - 1), (u8g2_uint_t)y,
                       (u8g2_uint_t)lane_h);
    }

    for (int c = 0; c < v->cols; c++) {
        bool col_blocked = c < 16 && (blocked & (1u << c));
        for (int r = 0; r < rows; r++) {
            int8_t val = (int8_t)(v->row_max - r);
            int bx = x + c * col_w, by = y + r * row_h;
            int state = 0;   /* 0 free, 1 mark, 2 dimmed mark */
            for (uint8_t i = 0; i < v->n_marks && i < TICKLANE_MAX_MARKS; i++) {
                if (v->marks[i].col == c && v->marks[i].row == val) {
                    state = v->marks[i].dim ? 2 : 1;
                    break;
                }
            }
            if (state == 1) {
                u8g2_DrawBox(u8g2, (u8g2_uint_t)bx, (u8g2_uint_t)by, (u8g2_uint_t)bw, (u8g2_uint_t)bh);
            } else if (state == 2) {
                display_draw_frame_dotted(u8g2, (uint8_t)bx, (uint8_t)by, (uint8_t)bw, (uint8_t)bh);
            } else if (!col_blocked) {
                u8g2_DrawFrame(u8g2, (u8g2_uint_t)bx, (u8g2_uint_t)by, (u8g2_uint_t)bw, (u8g2_uint_t)bh);
            }
        }
    }

    if (v->cursor_col < v->cols) {
        int cx = x + v->cursor_col * col_w;
        if (v->cursor_flash) {
            u8g2_SetDrawColor(u8g2, 2);   /* XOR the column's box areas only */
            for (int r = 0; r < rows; r++)
                u8g2_DrawBox(u8g2, (u8g2_uint_t)cx, (u8g2_uint_t)(y + r * row_h),
                             (u8g2_uint_t)bw, (u8g2_uint_t)bh);
            u8g2_SetDrawColor(u8g2, 1);
        }
        /* Caret under the lane, apex up, centred on the column's box. */
        int ax = cx + col_w / 2;
        int ay = y + rows * row_h;
        for (int i = 0; i < TICKLANE_CARET_H; i++) {
            u8g2_DrawHLine(u8g2, (u8g2_uint_t)(ax - i), (u8g2_uint_t)(ay + i),
                           (u8g2_uint_t)(2 * i + 1));
        }
    }
}

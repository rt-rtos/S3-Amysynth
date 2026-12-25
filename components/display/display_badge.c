#include "display_badge.h"
#include "display_draw.h"

#define TILE_ROW_H   8
#define BADGE_H      8
#define BADGE_PLATE_PAD_X  1
#define BADGE_CLEARANCE_X  1

#define BLUETOOTH_RUNE_W   5

#define NO_SLOT (-1)

_Static_assert(BADGE_H <= TILE_ROW_H, "badge_fits_at() probes only the first tile row");

static const unsigned char s_bluetooth_rune_xbm[BADGE_H] = {
    0x04, 0x0C, 0x15, 0x0E, 0x0E, 0x15, 0x0C, 0x04
};

static bool buffer_is_whole_unrotated_screen(u8g2_t *u8g2)
{
    const bool unrotated = u8g2->cb == U8G2_R0;
    const bool whole_screen = u8g2->tile_buf_height == u8g2->u8x8.display_info->tile_height;
    return unrotated && whole_screen && u8g2_GetBufferPtr(u8g2) != NULL;
}

static bool badge_fits_at(u8g2_t *u8g2, int x, int w)
{
    const int screen_w = (int)u8g2_GetDisplayWidth(u8g2);
    if (x < 0 || x + w > screen_w) {
        return false;
    }

    int first_column = x - BADGE_CLEARANCE_X;
    int end_column = x + w + BADGE_CLEARANCE_X;
    if (first_column < 0) {
        first_column = 0;
    }
    if (end_column > screen_w) {
        end_column = screen_w;
    }

    const uint8_t *tile_row_columns = u8g2_GetBufferPtr(u8g2);
    for (int column = first_column; column < end_column; column++) {
        if (tile_row_columns[column] != 0) {
            return false;
        }
    }
    return true;
}

static int find_nearest_slot(u8g2_t *u8g2, int preferred_x, int w)
{
    const int screen_w = (int)u8g2_GetDisplayWidth(u8g2);

    for (int distance = 0; distance < screen_w; distance++) {
        if (badge_fits_at(u8g2, preferred_x - distance, w)) {
            return preferred_x - distance;
        }
        if (badge_fits_at(u8g2, preferred_x + distance, w)) {
            return preferred_x + distance;
        }
    }
    return NO_SLOT;
}

static void draw_plate(u8g2_t *u8g2, int x, int w)
{
    u8g2_DrawBox(u8g2, (u8g2_uint_t)x, 0, (u8g2_uint_t)w, BADGE_H);
}

bool display_badge_draw_bluetooth(u8g2_t *u8g2, uint8_t preferred_x, bool connected)
{
    if (u8g2 == NULL || !buffer_is_whole_unrotated_screen(u8g2)) {
        return false;
    }

    const int w = BLUETOOTH_RUNE_W + 2 * BADGE_PLATE_PAD_X;
    const int x = find_nearest_slot(u8g2, preferred_x, w);
    if (x == NO_SLOT) {
        return false;
    }

    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    if (connected) {
        draw_plate(u8g2, x, w);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    }
    u8g2_DrawXBM(u8g2, (u8g2_uint_t)(x + BADGE_PLATE_PAD_X), 0, BLUETOOTH_RUNE_W, BADGE_H,
                 s_bluetooth_rune_xbm);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    return true;
}

bool display_badge_draw_text(u8g2_t *u8g2, uint8_t preferred_x, const char *text)
{
    if (u8g2 == NULL || text == NULL || !buffer_is_whole_unrotated_screen(u8g2)) {
        return false;
    }

    u8g2_SetFont(u8g2, u8g2_font_4x6_tr);
    const int w = (int)u8g2_GetStrWidth(u8g2, text) + 2 * BADGE_PLATE_PAD_X;
    const int x = find_nearest_slot(u8g2, preferred_x, w);
    if (x == NO_SLOT) {
        return false;
    }

    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    draw_plate(u8g2, x, w);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    u8g2_DrawStr(u8g2, (u8g2_uint_t)(x + BADGE_PLATE_PAD_X), BADGE_H - 1, text);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    return true;
}

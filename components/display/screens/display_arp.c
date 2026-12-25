#include "display_arp.h"
#include "arp_core.h"
#include "priv_display_widgets.h"

#define HEADER_ROW_BASELINE HEADER_BASELINE
#define SECOND_ROW_BASELINE 25
#define FIELDS_RIGHT_X      126
#define SLOT_COLS           4
#define BANNER_TOP          34

static const char *const quant_mode_names[] = {
    [ARP_QUANT_OWN]    = "OWN",
    [ARP_QUANT_GLOBAL] = "GLOB",
    [ARP_QUANT_CHORD]  = "CHRD",
};
_Static_assert(sizeof(quant_mode_names) / sizeof(quant_mode_names[0]) == ARP_QUANT_COUNT,
               "one name per quantize mode");

static void draw_cursor_frame(u8g2_t *u8g2, uint8_t x, uint8_t y, uint8_t w, uint8_t h,
                              bool editing)
{
    u8g2_DrawRFrame(u8g2, x, y, w, h, 1);
    if (editing) {
        const uint8_t outer_x = x - 1;
        const uint8_t outer_y = y - 1;
        u8g2_DrawRFrame(u8g2, outer_x, outer_y, w + 2, h + 2, 1);
    }
}

static void draw_framed_text(u8g2_t *u8g2, uint8_t x, uint8_t baseline, const char *text,
                             bool framed, bool editing)
{
    if (framed) {
        draw_cursor_frame(u8g2, x - TEXT_PAD, baseline - TEXT_ASCENT,
                          text_width(u8g2, text) + 2 * TEXT_PAD, 11, editing);
    }
    u8g2_DrawStr(u8g2, x, baseline, text);
}

static void draw_field(u8g2_t *u8g2, const arp_view_t *view, uint8_t x, uint8_t baseline,
                       const char *text, uint8_t cursor_stop)
{
    draw_framed_text(u8g2, x, baseline, text, view->cursor == cursor_stop, view->editing);
}

static uint8_t draw_field_right_aligned(u8g2_t *u8g2, const arp_view_t *view, int right_x,
                                        uint8_t baseline, const char *text, uint8_t cursor_stop)
{
    const uint8_t text_w = text_width(u8g2, text);
    const uint8_t x      = text_w < right_x ? right_x - text_w : 0;
    draw_field(u8g2, view, x, baseline, text, cursor_stop);
    return x;
}

static void draw_header_row(u8g2_t *u8g2, const arp_view_t *view)
{
    char text[16];
    snprintf(text, sizeof(text), "ARP:%s", view->enabled ? "ON" : "OFF");
    draw_field(u8g2, view, 2, HEADER_ROW_BASELINE, text, ARP_CUR_ENABLE);

    snprintf(text, sizeof(text), "%s", view->mode_str ? view->mode_str : "UP");
    draw_field(u8g2, view, 40, HEADER_ROW_BASELINE, text, ARP_CUR_MODE);

    snprintf(text, sizeof(text), "OCT:%u", view->octaves);
    draw_field(u8g2, view, 62, HEADER_ROW_BASELINE, text, ARP_CUR_OCT);

    snprintf(text, sizeof(text), "R:%s", view->rate_str ? view->rate_str : "?");
    draw_field_right_aligned(u8g2, view, FIELDS_RIGHT_X, HEADER_ROW_BASELINE, text, ARP_CUR_RATE);
}

static void draw_second_row(u8g2_t *u8g2, const arp_view_t *view)
{
    char text[16];
    snprintf(text, sizeof(text), "GT:%u%%", view->gate_pct);
    draw_field(u8g2, view, 2, SECOND_ROW_BASELINE, text, ARP_CUR_GATE);

    snprintf(text, sizeof(text), "P%u", view->patch);
    draw_framed_text(u8g2, 41, SECOND_ROW_BASELINE, text, view->patch_select, false);

    if (view->portamento_ms == 0) snprintf(text, sizeof(text), "GL:off");
    else                          snprintf(text, sizeof(text), "GL:%u", view->portamento_ms);
    const uint8_t glide_x = draw_field_right_aligned(u8g2, view, FIELDS_RIGHT_X,
                                                     SECOND_ROW_BASELINE, text, ARP_CUR_PORTA);

    const uint8_t field_gap = 3;
    snprintf(text, sizeof(text), "Q:%s",
             view->quant_mode < ARP_QUANT_COUNT ? quant_mode_names[view->quant_mode] : "?");
    draw_field_right_aligned(u8g2, view, glide_x - field_gap, SECOND_ROW_BASELINE, text,
                             ARP_CUR_QUANT);
}

static const char *slot_text(const arp_view_t *view, uint8_t slot)
{
    switch (view->slot_kind[slot]) {
        case ARP_VIEW_SLOT_NOTE:  return view->slot_name[slot];
        case ARP_VIEW_SLOT_REST:  return " R ";
        case ARP_VIEW_SLOT_EMPTY: break;
    }
    return "--";
}

static void draw_slots(u8g2_t *u8g2, const arp_view_t *view)
{
    const uint8_t cell_w = 30;
    const uint8_t cell_h = 14;
    const uint8_t col_pitch = cell_w + 1;
    const uint8_t row_pitch = cell_h + 2;
    const uint8_t first_cell_x   = 2;
    const uint8_t first_baseline = 40;

    for (uint8_t slot = 0; slot < ARP_VIEW_SLOTS; slot++) {
        const uint8_t cell_x   = first_cell_x + (slot % SLOT_COLS) * col_pitch;
        const uint8_t baseline = first_baseline + (slot / SLOT_COLS) * row_pitch;
        const char *text       = slot_text(view, slot);
        const uint8_t text_x   = cell_x + (cell_w - text_width(u8g2, text)) / 2;

        if (view->cursor == ARP_CUR_SLOT0 + slot)
            draw_cursor_frame(u8g2, cell_x, baseline - 10, cell_w, cell_h, view->editing);
        u8g2_DrawStr(u8g2, text_x, baseline, text);
    }
}

void display_arp_draw_frame(u8g2_t *u8g2, const arp_view_t *view)
{
    u8g2_ClearBuffer(u8g2);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);

    if (view == NULL) return;

    u8g2_SetFont(u8g2, u8g2_font_5x7_tr);
    draw_header_row(u8g2, view);
    draw_second_row(u8g2, view);
    u8g2_DrawHLine(u8g2, 0, SECOND_ROW_BASELINE + 3, DISPLAY_WIDTH);
    draw_slots(u8g2, view);

    if (view->patch_select && view->patch_name) draw_banner(u8g2, BANNER_TOP, view->patch_name);
    if (view->banner) draw_banner(u8g2, BANNER_TOP, view->banner);
}

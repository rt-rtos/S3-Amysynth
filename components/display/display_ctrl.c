#include "display_ctrl.h"
#include "display_draw.h"
#include <stdio.h>

#define HEADER_Y                10
#define CELL_W                  (DISPLAY_WIDTH / EXT_SLOT_MAX)
#define CELL_TOP                (DISPLAY_HEIGHT / 2)
#define CELL_LABEL_Y            41
#define CELL_VALUE_A_Y          51
#define CELL_VALUE_B_Y          61
#define NO_SLOTS_Y              50
#define ENC_TOTALS_Y            24
#define RECENT_INPUTS_FIRST_Y   38
#define RECENT_INPUTS_LINE_H    12

static void draw_centred(u8g2_t *u8g2, int y, const char *text)
{
    int w = u8g2_GetStrWidth(u8g2, text);
    u8g2_DrawStr(u8g2, (DISPLAY_WIDTH - w) / 2, y, text);
}

static void draw_wiring_check(u8g2_t *u8g2, const ctrl_view_t *view)
{
    char totals[32];
    draw_centred(u8g2, HEADER_Y, view->uart_ok ? "NO LINK" : "NO UART");
    snprintf(totals, sizeof(totals), "A %+ld  B %+ld", (long)view->enc_total[0], (long)view->enc_total[1]);
    draw_centred(u8g2, ENC_TOTALS_Y, totals);
    for (int i = 0; i < CTRL_RECENT_INPUT_LINES; i++)
        if (view->recent_inputs[i] != NULL)
            u8g2_DrawStr(u8g2, 0, RECENT_INPUTS_FIRST_Y + RECENT_INPUTS_LINE_H * i, view->recent_inputs[i]);
}

static void draw_slot(u8g2_t *u8g2, int x, const ext_screen_slot_t *slot, bool selected)
{
    u8g2_SetClipWindow(u8g2, x, CELL_TOP, x + CELL_W, DISPLAY_HEIGHT);
    if (selected) {
        u8g2_DrawBox(u8g2, x, CELL_TOP, CELL_W, DISPLAY_HEIGHT - CELL_TOP);
        u8g2_SetDrawColor(u8g2, DRAW_COLOR_CLEAR);
    }
    if (slot->flags & EXT_SLOT_HAS_ENCODER_A_VALUE) {
        u8g2_DrawStr(u8g2, x + 2, CELL_LABEL_Y, slot->label);
        u8g2_DrawStr(u8g2, x + 2, CELL_VALUE_A_Y, slot->encoder_a_value);
        if (slot->flags & EXT_SLOT_HAS_ENCODER_B_VALUE) u8g2_DrawStr(u8g2, x + 2, CELL_VALUE_B_Y, slot->encoder_b_value);
    }
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);
    u8g2_SetMaxClipWindow(u8g2);
}

void display_ctrl_draw_frame(u8g2_t *u8g2, const ctrl_view_t *view)
{
    const ext_screen_t *screen = view->synth_screen;

    u8g2_ClearBuffer(u8g2);
    u8g2_SetFont(u8g2, u8g2_font_6x10_tf);
    u8g2_SetFontMode(u8g2, FONT_MODE_TRANSPARENT);
    u8g2_SetDrawColor(u8g2, DRAW_COLOR_SET);

    if (!view->link_up || screen == NULL) {
        draw_wiring_check(u8g2, view);
        return;
    }

    char header[24];
    snprintf(header, sizeof(header), "%s %s", screen->view, screen->target);
    u8g2_DrawStr(u8g2, 0, HEADER_Y, header);

    if (screen->slot_count == 0) {
        draw_centred(u8g2, NO_SLOTS_Y, "no slots");
        return;
    }
    for (uint8_t i = 0; i < screen->slot_count && i < EXT_SLOT_MAX; i++) {
        draw_slot(u8g2, i * CELL_W, &screen->slots[i], screen->selected == (int8_t)i);
    }
}

#include "display_ctrl.h"
#include <stdio.h>

#define CELL_W     32
#define CELL_TOP   32
#define LABEL_Y    41   /* three 10 px lines per cell: label, text, text2 */
#define TEXT_Y     51
#define TEXT2_Y    61

static void draw_centred(u8g2_t *u, int y, const char *s)
{
    int w = u8g2_GetStrWidth(u, s);
    u8g2_DrawStr(u, (128 - w) / 2, y, s);
}

static void draw_no_link(u8g2_t *u, const ctrl_view_t *v)
{
    char line[32];   /* two 11-digit totals fit; the panel clips the rest */
    draw_centred(u, 10, v->uart_ok ? "NO LINK" : "NO UART");
    snprintf(line, sizeof(line), "A %+ld  B %+ld", (long)v->enc_total[0], (long)v->enc_total[1]);
    draw_centred(u, 24, line);
    for (int i = 0; i < CTRL_ECHO_LINES; i++)
        if (v->echo[i] != NULL) u8g2_DrawStr(u, 0, 38 + 12 * i, v->echo[i]);
}

void display_ctrl_draw_frame(u8g2_t *u, const ctrl_view_t *v)
{
    u8g2_ClearBuffer(u);
    u8g2_SetFont(u, u8g2_font_6x10_tf);
    u8g2_SetFontMode(u, 1);
    u8g2_SetDrawColor(u, 1);

    if (!v->link_up || v->ctx == NULL) {
        draw_no_link(u, v);
        return;
    }
    const ext_ctx_t *ctx = v->ctx;

    char head[24];
    snprintf(head, sizeof(head), "%s %s", ctx->view, ctx->target);
    u8g2_DrawStr(u, 0, 10, head);

    if (ctx->n_slots == 0) {
        draw_centred(u, 50, "no slots");
        return;
    }

    for (uint8_t s = 0; s < ctx->n_slots && s < EXT_SLOT_MAX; s++) {
        const ext_ctx_slot_t *sl = &ctx->slots[s];
        int x = s * CELL_W;
        bool sel = (ctx->selected == (int8_t)s);
        u8g2_SetClipWindow(u, x, CELL_TOP, x + CELL_W, 64);
        if (sel) {
            u8g2_DrawBox(u, x, CELL_TOP, CELL_W, 64 - CELL_TOP);
            u8g2_SetDrawColor(u, 0);
        }
        if (sl->flags & EXT_SLOT_HAS) {
            u8g2_DrawStr(u, x + 2, LABEL_Y, sl->label);
            u8g2_DrawStr(u, x + 2, TEXT_Y, sl->text);
            if (sl->flags & EXT_SLOT_HAS2) u8g2_DrawStr(u, x + 2, TEXT2_Y, sl->text2);
        }
        u8g2_SetDrawColor(u, 1);
        u8g2_SetMaxClipWindow(u);
    }
}

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "u8g2.h"
#include "ext_ctrl_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ── Control module screen ───────────────────────────────────────────────
 * The 128x64 panel on the external control module, drawn from the CTX the
 * synth sends and the module's own link state. Pure u8g2 over plain data:
 * the module firmware and the hostsim compile this file, the synth does not.
 *
 * Link up: row 1 is the view name and target; four 32 px cells across the
 * bottom half carry label, text and (when EXT_SLOT_HAS2) text2 on three
 * lines, the selected cell inverted; no slots prints "no slots" instead.
 * Link down: "NO LINK" (or "NO UART" when the link never came up), the
 * detent totals of both encoders, then the last CTRL_ECHO_LINES input
 * events, newest first, so the wiring can be checked without the synth.
 * The caller formats the echo strings and sends the buffer. */

#define CTRL_ECHO_LINES 3
#define CTRL_ECHO_LEN   22   /* 21 glyphs of 6 px across 128 px, plus NUL */

typedef struct {
    bool             link_up;
    bool             uart_ok;
    const ext_ctx_t *ctx;                    /* read while link_up */
    int32_t          enc_total[2];           /* detents since boot */
    const char      *echo[CTRL_ECHO_LINES];  /* newest first; NULL = blank */
} ctrl_view_t;

/* Clears the buffer and draws the whole frame; the caller sends it. */
void display_ctrl_draw_frame(u8g2_t *u8g2, const ctrl_view_t *view);

#ifdef __cplusplus
}
#endif

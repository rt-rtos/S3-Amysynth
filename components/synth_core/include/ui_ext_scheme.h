#pragma once

/* ── External control scheme ─────────────────────────────────────────────
 * Turns the module's raw control events into selections and steps on the
 * active view's quick slots, and reports the state back for its screen. This
 * is the only place that knows what a module button or encoder means; the
 * module and the link (ext_ctrl) never do. The mapping below is the proposed
 * default, not a decision:
 *   buttons 0-3   press selects quick slot 0-3, pressing the selected one
 *                 again deselects; releases and buttons 4/5 do nothing
 *   encoder 0/1   steps axis 0/1 of the selected slot, the frame's detents
 *                 summed into one step per axis
 * A selection lapses when the view changes or its slot goes away.
 *
 * Contract: all three from the ext_ctrl task (Core 0) only, which follows
 * the UI/input task rule of ui_mixer_quick.h. Not ISR-safe, not
 * render-path-safe. */

#include "ext_ctrl_proto.h"

/* Apply one INPUT frame. */
void ui_ext_scheme_input(const ext_input_t *in);
/* The module went absent: drop the selection. */
void ui_ext_scheme_reset(void);
/* Current state for a CTX frame; every byte of *out is written. */
void ui_ext_scheme_ctx(ext_ctx_t *out);

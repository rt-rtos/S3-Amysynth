#pragma once

/* ── External control scheme ─────────────────────────────────────────────
 * Turns the module's raw control events into selections and steps on the
 * active view's quick slots (ui_quick_slots.h), and reports the state back
 * for its screen. This is the only place that knows what a module button or
 * encoder means; the module and the link (ext_ctrl) never do. Buttons 0-3
 * are the panel buttons, 4 and 5 the A and B encoder pushes; a frame's
 * items apply in arrival order, detents with nothing held summed per
 * encoder. The module edits stored values only; the device screen is never
 * changed.
 * Mixer view (pages inactive):
 *   buttons 0-3   press selects quick slot 0-3, pressing the selected one
 *                 again deselects; releases and buttons 4/5 do nothing
 *   encoder A/B   steps axis 0/1 of the selected slot
 *   A selection lapses when the view changes or its slot goes away.
 * Views with a target (quick_target), pages HOME, EG and FILT:
 *   hold 0-3      held slot; A steps its axis 0, B its axis 1 (HOME: hold 0
 *                 = attack / release, hold 1 = cutoff / Q; EG: A coarse, B
 *                 fine; FILT: A the held slot, B Q). A button that turned
 *                 something is no tap on release.
 *                 Detents apply in arrival order against the button held at
 *                 that moment; a release of a button not held is ignored.
 *   tap 0-3       HOME: 0 enters EG (target has EG0), 1 enters FILT (target
 *                 has a filter). EG: latches the slot, the latched one
 *                 again unlatches. FILT: 1 steps the filter type, 2/3 latch
 *                 as on EG.
 *   encoder A/B   nothing held: HOME nothing; EG the latched slot, A coarse,
 *                 B fine; FILT A cutoff (the latched slot instead when one
 *                 is), B Q.
 *   A push        EG: switches EG0/EG1. FILT: filter on/off.
 *   B push        EG, FILT: release before 600 ms returns to HOME keeping
 *                 the values; held 600 ms restores the values the page was
 *                 entered with and returns to HOME.
 *   A page lapses to HOME, values kept, when the target changes or goes
 *   away; with no target every input is a no-op.
 *
 * Contract: all three from the ext_ctrl task (Core 0) only, which follows
 * the UI/input task rule of ui_mixer_quick.h. Not ISR-safe, not
 * render-path-safe. */

#include "ext_ctrl_proto.h"

/* Apply one INPUT frame. */
void ui_ext_scheme_input(const ext_input_t *in);
/* The module went absent: drop the selection and return to HOME, no restore. */
void ui_ext_scheme_reset(void);
/* Current state for a CTX frame; every byte of *out is written. Also runs
 * the B push long-press and target checks. */
void ui_ext_scheme_ctx(ext_ctx_t *out);

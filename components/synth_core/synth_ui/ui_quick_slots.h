#pragma once

/* ── Quick slots of the active view ──────────────────────────────────────
 * Up to QUICK_SLOT_MAX parameters of whatever view is showing, each with up
 * to two axes, for an external control surface. On the mixer view the slots
 * are the cursor row's quick cells (ui_mixer_quick.h) on axis 0, the target
 * is the row name; every other view has no slots yet and no target.
 *
 * Contract: UI/input task (Core 0) only, like the cells it reaches; nothing
 * is stored here. A slot or axis the view does not have reads as absent and
 * steps as a no-op. */

#include <stdbool.h>
#include <stdint.h>

#define QUICK_SLOT_MAX 4

/* Short view name, at most seven characters. */
const char *quick_slots_view_name(void);
/* What the slots act on (the mixer row name), "" when the view has none. */
void        quick_slots_target(char out[12]);
/* Slots of the active view, 0..QUICK_SLOT_MAX. */
uint8_t     quick_slots_count(void);
bool        quick_slot_has(uint8_t slot, uint8_t axis);
/* Label of at most three characters, "" when absent. */
const char *quick_slot_label(uint8_t slot, uint8_t axis);
/* The value in at most four characters, "" when absent. */
void        quick_slot_text(uint8_t slot, uint8_t axis, char out[5]);
/* Move the value by `detents` steps of its own unit, clamped. */
void        quick_slot_step(uint8_t slot, uint8_t axis, int detents);

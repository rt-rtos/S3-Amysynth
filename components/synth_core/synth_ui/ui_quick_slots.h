#pragma once

/* ── Quick slots of the active view ──────────────────────────────────────
 * Up to QUICK_SLOT_MAX parameters of whatever view is showing, each with up
 * to two axes, for an external control surface. On the mixer view the slots
 * are the cursor row's quick cells (ui_mixer_quick.h) on axis 0, the target
 * is the row name, and the page is ignored. A view with a module target
 * (quick_target) serves the page the scheme layer set, over ctl_param.h:
 *   HOME  view name*  EG0 (A / R)  FLT (CUT / Q)  -          -
 *   EG    EG0 or EG1  A            D              S          R
 *   FILT  FILT        CUT (/ Q)    TYP (/ ON)     DEP        KEY
 * where "x / y" is axis 0 / axis 1 and on EG axis 1 is the same parameter
 * stepped fine; *"LIVE" for the live target. Every other view has no slots
 * and no target.
 *
 * Contract: UI/input task (Core 0) only, like the cells and parameters it
 * reaches; the page and the EG choice are the only state stored here. A slot
 * or axis the view, or the target, does not have reads as absent and steps
 * as a no-op. */

#include <stdbool.h>
#include <stdint.h>
#include "mixer.h"   /* mix_src_t */

#define QUICK_SLOT_MAX 4

typedef enum { QUICK_PAGE_HOME, QUICK_PAGE_EG, QUICK_PAGE_FILT } quick_page_t;

/* The module's target on the active view: LIVE while the Wireless page is
 * open and the live slot is ready, else ARP on the arp view, DRONE on the
 * drone view, the selected row (TRACK) on the sequencer view when its layer
 * is melodic; false on every other view. */
bool        quick_target(mix_src_t *out);
/* "L1 T1" (1-based), "ARP", "DRONE", "MIDI" (LIVE); "" for anything else. */
void        quick_target_name(mix_src_t t, char out[12]);

/* The page served on views with a target; eg picks EG0 or EG1 on QUICK_PAGE_EG. */
void        quick_slots_set_page(quick_page_t page, uint8_t eg);

/* Short view name, at most seven characters. */
const char *quick_slots_view_name(void);
/* What the slots act on (mixer row or target name), "" when the view has none. */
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

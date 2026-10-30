#pragma once

/* ── Mixer quick cells ───────────────────────────────────────────────────
 * Up to MIXER_QUICK_MAX fixed parameters per mixer row kind, each an
 * existing setter reached through its own getter, so nothing is stored here:
 *   melodic layer  CUT (every row's filter cutoff) / GAT (layer gate)
 *   drum layer     SWG (layer swing)               / -
 *   track          RPT (repeat rate)               / -
 *   arp            OCT (octaves)                   / GLD (glide ms) / RPT (repeat rate)
 *   stutter drone  PAT (gate pattern)              / RT (root note)
 *   normal drone   RT (root note)                  / CUT (filter cutoff)
 *   live voice     GLD (glide ms)                  / CUT (filter cutoff)
 * Master and clips have none. CUT moves the stored cutoff by a semitone per
 * detent (a ratio, so rows at different cutoffs move by the same interval),
 * clamped to PARAM_RANGE_CUTOFF_HZ; it edits the stored value also while the
 * filter is off. RPT steps through 1, 2, 4, 8 loops, one value per detent.
 *
 * Contract: UI/input task (Core 0) only, like the setters it calls; pushes
 * go through those setters (amy_helpers), never amy_queue_lock. Slot order =
 * cell order; a slot the row does not have reads as absent and steps as a
 * no-op. */

#include <stdbool.h>
#include <stdint.h>
#include "mixer.h"   /* mix_src_t */
#include "param_range.h"

#define MIXER_QUICK_MAX 3

/* The CUT cell's cutoff span, and the absolute sources' cutoff range. The
 * filter editor's 20..16000 Hz display axis is a separate thing and stays in
 * ui_editors.c. */
static const param_range_t PARAM_RANGE_CUTOFF_HZ = { 65.0f, 16000.0f, PARAM_LOG };

/* Filter resonance; the same numbers as FGRAPH_RES_MIN/FGRAPH_RES_MAX in
 * filter_graph.h, which synth_core does not include for this. */
static const param_range_t PARAM_RANGE_Q = { 0.51f, 8.0f, PARAM_LIN };

bool        mixer_quick_has(mix_src_t s, uint8_t slot);
/* Three-character label ("CUT"), "" when absent. */
const char *mixer_quick_label(mix_src_t s, uint8_t slot);
/* The value in at most four characters, "" when absent. */
void        mixer_quick_text(mix_src_t s, uint8_t slot, char out[5]);
/* Move the value by `detents` steps of its own unit, clamped. */
void        mixer_quick_step(mix_src_t s, uint8_t slot, int detents);

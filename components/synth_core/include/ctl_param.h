#pragma once

/* ── Control parameters: a target's filter and envelopes by id ───────────
 * One layer over the owners' getters and setters, keyed by mix_src_t target
 * and parameter id, for every control source that edits these values (the
 * external control module, MIDI CCs). Targets:
 *   TRACK (a = layer, b = track) on a melodic layer: that row; the setter
 *     fans out per patch_scope itself
 *   LAYER, melodic: reads the first row that has the block, writes every
 *     row (all rows read before any is written)
 *   ARP, DRONE, LIVE (CONFIG_SYNTH_WIRELESS, once live_play_is_ready())
 *   MASTER, CLIP and drum layers and their rows carry nothing.
 * A write is get, replace one field, clamp, set. Steps per detent: cutoff
 * one semitone (fine a quarter tone); Q 0.02 of its norm (fine 0.005);
 * type one place in CTL_FILTER_TYPE_ORDER, wrapping (fine the same); ON
 * toggles on any nonzero count; EG1 cutoff depth 0.25 octave (fine 0.05);
 * key track 0.05 (fine 0.01); envelope times the ADSR editor's geometric
 * stride (A 1.04, D 1.08, R 1.10 per detent, at least 1 ms, 2 ms for R;
 * fine 1 ms); sustain 5 pct (fine 1). Clamps: attack
 * VOICE_ENV_ATTACK_MIN_MS..VOICE_ENV_TIME_MAX_MS, decay
 * 0..VOICE_ENV_TIME_MAX_MS, release
 * VOICE_ENV_RELEASE_MIN_MS..VOICE_ENV_TIME_MAX_MS, the rest their
 * ctl_param_range(). eg_type is not a parameter.
 *
 * Contract: UI/input task (Core 0) only, the rule of ui_mixer_quick.h. Every
 * write goes through the owner's setter (sequencer_core_set_melodic_*,
 * arp_set_*, drone_set_*, live_play_set_*), never amy_queue_lock; nothing is
 * stored here. A target that lacks a parameter reads absent: has false, get
 * false, set / set_norm / step false and no-op, text "". */

#include <stdbool.h>
#include <stdint.h>
#include "mixer.h"         /* mix_src_t */
#include "seq_model.h"     /* seq_filter_t, seq_env_t */
#include "param_range.h"

typedef enum {
    CTL_CUTOFF = 0,   /* Hz, PARAM_RANGE_CUTOFF_HZ */
    CTL_Q,            /* PARAM_RANGE_Q */
    CTL_FILT_TYPE,    /* index into CTL_FILTER_TYPE_ORDER */
    CTL_FILT_ON,      /* 0/1 */
    CTL_EG_DEPTH_CUT, /* eg_depth[1][SEQ_EGT_CUTOFF], octaves, +-seq_eg_depth_max */
    CTL_KEY_TRACK,    /* key_track 0..1 */
    CTL_EG0_A, CTL_EG0_D, CTL_EG0_S, CTL_EG0_R,   /* ms, ms, pct, ms */
    CTL_EG1_A, CTL_EG1_D, CTL_EG1_S, CTL_EG1_R,
    CTL_COUNT
} ctl_param_id_t;

/* The filter types in the order an encoder steps through them: LPF24, LPF,
 * PHASER, NOTCH, HPF, BPF. The SEQ_FILTER_* values are ABI and stay as they
 * are; this only orders the steps: most-used first, kindred types adjacent,
 * and no hazardous neighbours (stepping LPF24<->LPF never passes through
 * HPF/NOTCH, which would dump full-level highs mid-turn). NONE is not a
 * member: the enable toggle reaches it. */
extern const uint8_t CTL_FILTER_TYPE_ORDER[];
#define CTL_FILTER_TYPE_ORDER_COUNT 6

bool        ctl_param_has(mix_src_t t, ctl_param_id_t p);
/* The value in its unit. */
bool        ctl_param_get(mix_src_t t, ctl_param_id_t p, float *out);
/* Absolute, clamped. */
bool        ctl_param_set(mix_src_t t, ctl_param_id_t p, float v);
/* norm 0..1 over ctl_param_range(p), for absolute sources (MIDI); false for
 * the parameters without a range. */
bool        ctl_param_set_norm(mix_src_t t, ctl_param_id_t p, float norm);
bool        ctl_param_step(mix_src_t t, ctl_param_id_t p, int detents, bool fine);
/* The value in at most four characters. */
void        ctl_param_text(mix_src_t t, ctl_param_id_t p, char out[5]);
/* At most three characters: CUT Q TYP ON DEP KEY A D S R. */
const char *ctl_param_label(ctl_param_id_t p);
/* NULL for CTL_FILT_TYPE and CTL_FILT_ON. */
const param_range_t *ctl_param_range(ctl_param_id_t p);

/* Everything the layer can touch on one target, for cancel. */
typedef struct { seq_filter_t f; seq_env_t e0, e1; bool has_f, has_e0, has_e1; } ctl_snapshot_t;
void ctl_param_snapshot(mix_src_t t, ctl_snapshot_t *s);
/* Write the blocks the snapshot has back through the setters. */
void ctl_param_restore(mix_src_t t, const ctl_snapshot_t *s);

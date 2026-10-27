#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "amy.h"        /* SAMPLE */
#include "fx_bus.h"     /* FX_BUS_COUNT */
#include "seq_model.h"  /* SEQ_TRACKS */
#include "note_div.h"   /* rel_div */

#ifdef __cplusplus
extern "C" {
#endif

/* ── Bus dynamics: gain stages on the bus blocks after their FX ───────────
 * One app hook is AMY's amy_external_bus_postprocess_hook. AMY calls it once
 * per bus per block, bus 0 first, after that bus's FX and before the
 * mixdown; the hook keeps each bus's block pointer and, at the block's last
 * bus (amy_global.highest_bus), runs every stage with all of them in view:
 *   1. detectors: each stage reads its key from the post-FX blocks, before
 *      any dynamics gain is applied;
 *   2. per-bus stages, in place: the note-keyed duck, then the compressor;
 *   3. the loop bounce's capture (clip_bounce_bus_hook) for every bus, so a
 *      bounce records the buses as heard after the per-bus stages;
 *   4. master stages: the limiter.
 * The mixdown that follows is linear up to its soft clip, so a gain on a bus
 * block is that gain on the bus in the mix. With every stage off the blocks
 * are not touched.
 *
 * Envelope (duck_env and each comp[b].env, bus_dyn_env_t): once per 32-frame
 * sub-block a reduction r (dB, <= 0) moves toward its stage's target t by a
 * one-pole step, with the attack's coefficient while t <= r and the
 * release's otherwise; the gain is r, ramped per sample. Attack and release
 * are the time to cover 90 % of the way to a constant target (time constant
 * = that time / ln 10); an attack of 0.3 ms or less reaches the target in one
 * sub-block. Hold delays the release until hold_ms after the last sub-block
 * whose target was below 0 dB and at or under r. The release in force is
 * release_ms (rel_sync 0, Free) or rel_div at the sequencer BPM clamped into
 * BUS_DYN_ENV_RELEASE_MIN_MS..BUS_DYN_ENV_RELEASE_MAX_MS (rel_sync 1, Sync).
 *
 * Duck: every note-on of one drum track (duck_src) ducks the buses in
 * duck_bus_mask by duck_depth_db. A hit opens a gate of the attack time in
 * whole sub-blocks (at least one) with target -depth / 0.9, and while r
 * moves toward it the step stops at -depth: r reaches Depth in the attack
 * time and stays there, and a softer hit during a deeper release does not
 * raise r. The gate closing starts the hold, then the release. The trigger
 * is AMY's note output: the source synth (SEQ_DRUM_SYNTH_BASE + duck_src)
 * gets a CV/gate note output with its velocity on control output 0, pitch
 * and gate parked on output 3, while the duck is on; bus_dyn_cv_hook
 * receives it. The Drums bus (1) is never ducked, and the duck does nothing
 * while the Drums group is not split (the kick would be on bus 0, ducking
 * itself).
 *
 * Gate (duck_mode 1): the same stage, envelope and trigger, with the gain
 * inverted against a floor: the buses in duck_bus_mask sit at -depth
 * between hits, and the envelope's reduction r opens them toward 0 dB
 * (gain -depth - r, at most 0 dB). A hit opens them in the attack time,
 * holds them open, and closes them back to the floor over the release;
 * with duck_vel a softer hit opens them less. The floor applies only while
 * the stage takes hits (duck_on and the Drums group split); otherwise every
 * bus returns to unity.
 *
 * Compressor (comp[b], one per bus, after the duck on the same bus): a
 * feedforward peak compressor keyed by its own bus or another (sc_src),
 * the key read before any dynamics gain and scaled by the key bus's mixdown
 * gain, so thr_db is re the mixdown's full scale. sc_filt filters the key's
 * (L+R)/2 first: low-pass 20 kHz (-1) down to 60 Hz (-100), high-pass 20 Hz
 * (1) up to 2 kHz (100). The static curve's reduction per sub-block is the
 * envelope's target; mix_pct blends the gain with unity (parallel
 * compression).
 *
 * Limiter: keeps the mixdown's weighted bus sum at or under lim_ceiling
 * (dB re the soft clip's knee, FIRST_NONLIN = 0.90 FS). Detector: the sum's peak
 * per 32-frame sub-block, both channels. Gains at the sub-block boundaries:
 * the first is the last block's end gain, each next one the lowest of the
 * release's rise from the one before and what the two sub-blocks either
 * side need (ceiling / peak, at most 1); a linear ramp between boundaries,
 * the same on every bus the mixdown hears. Release, a time constant unlike
 * the envelope's 90 % times: per sub-block the reduction in dB shrinks by
 * exp(-0.667 ms / lim_release_ms). Lookahead
 * delays every bus 32 frames (0.67 ms) so the solve sees the sub-block
 * after the block; without it a block's first sub-block can pass the
 * ceiling (its ramp starts at the last block's gain).
 *
 * Parameters (persisted in the project's DYNA section in this order; a
 * setter or bus_dyn_apply_params clamps into the range):
 *   duck_on 0..1 (0)               duck_src 0..SEQ_TRACKS-1 (0)
 *   duck_depth_db 0..30 (9)        duck_env (5.0 ms, 20 ms, 200 ms, Free, 1/8)
 *   duck_bus_mask bits 0..FX_BUS_COUNT-1, bit 1 cleared (0x05)
 *   duck_vel 0..1 (0): depth scaled by the key velocity / 127
 *   duck_mode 0 Duck, 1 Gate (0); stored after lim_lookahead
 *   comp[b], b = 0..FX_BUS_COUNT-1:
 *     on 0..1 (0)  thr_db -48..0 (-18)  ratio_x10 10..201, 201 = inf (40)
 *     knee_db 0..12 (6)  env (5.0 ms, 0 ms, 120 ms, Free, 1/8)
 *     makeup_db 0..24 (0)  mix_pct 0..100 (100)
 *     sc_src 0 self, k = 1..FX_BUS_COUNT keyed by bus k-1 (0)
 *     sc_filt -100..100: < 0 low-pass, > 0 high-pass, 0 none (0)
 *   lim_on 0..1 (0)  lim_ceiling_x10db -120..0, dB x10 re the clip knee (-5)
 *   lim_release_ms 10..1000 (80)  lim_lookahead 0..1 (1)
 *   each env, bus_dyn_env_t, in this order: attack_x10ms 0..500 (0.1 ms
 *     units)  hold_ms 0..500  release_ms 10..2000  rel_sync 0..1
 *     rel_div NOTE_DIV_1_2..NOTE_DIV_1_32D
 *
 * Threads:
 * - The UI task owns the parameters: every setter, getter, apply and
 *   bus_dyn_service() runs there (or single-threaded at init). Each value
 *   the render task reads crosses as its own atomic word, valid alone.
 * - bus_dyn_bus_hook: the render task (Core 1) inside amy_fill_buffer(),
 *   under amy_render_lock, amy_queue_lock not held. Alloc-free, log-free,
 *   no AMY calls beyond clip_bounce_bus_hook's, no reads of synth[] or
 *   msynth[].
 * - bus_dyn_cv_hook: whichever task adds a note event for the source synth
 *   (the render task for a sequencer step, amy_ingest on Core 0 for a
 *   one-shot played late). One atomic store.
 * - bus_dyn_on_tempo_change: the task calling sequencer_core_set_bpm (the UI
 *   task, or the test harness). One relaxed store per synced stage. */

typedef struct {
    uint16_t attack_x10ms;
    uint16_t hold_ms;
    uint16_t release_ms;
    uint8_t  rel_sync;
    uint8_t  rel_div;
} bus_dyn_env_t;

typedef struct {
    uint8_t  on;
    int8_t   thr_db;
    uint8_t  ratio_x10;
    uint8_t  knee_db;
    bus_dyn_env_t env;
    uint8_t  makeup_db;
    uint8_t  mix_pct;
    uint8_t  sc_src;
    int8_t   sc_filt;
} bus_dyn_comp_t;

/* Field for field the DYNA section's layout. */
typedef struct {
    uint8_t  duck_on;
    uint8_t  duck_src;
    uint8_t  duck_depth_db;
    bus_dyn_env_t duck_env;
    uint8_t  duck_bus_mask;
    uint8_t  duck_vel;
    uint8_t  duck_mode;
    bus_dyn_comp_t comp[FX_BUS_COUNT];
    uint8_t  lim_on;
    int8_t   lim_ceiling_x10db;
    uint16_t lim_release_ms;
    uint8_t  lim_lookahead;
} bus_dyn_params_t;

/* Fallback defaults (the project format's, and the boot values). */
#define BUS_DYN_DEF_DUCK_DEPTH_DB     9
#define BUS_DYN_DEF_DUCK_ATTACK_X10MS 50
#define BUS_DYN_DEF_DUCK_HOLD_MS      20
#define BUS_DYN_DEF_DUCK_RELEASE_MS   200
#define BUS_DYN_DEF_DUCK_BUS_MASK     0x05
#define BUS_DYN_DEF_COMP_THR_DB       (-18)
#define BUS_DYN_DEF_COMP_RATIO_X10    40
#define BUS_DYN_DEF_COMP_KNEE_DB      6
#define BUS_DYN_DEF_COMP_ATTACK_X10MS 50
#define BUS_DYN_DEF_COMP_HOLD_MS      0
#define BUS_DYN_DEF_COMP_RELEASE_MS   120
#define BUS_DYN_DEF_COMP_MIX_PCT      100
#define BUS_DYN_DEF_ENV_REL_DIV       NOTE_DIV_1_8   /* both stages; rel_sync 0 */
#define BUS_DYN_DEF_LIM_CEILING_X10DB (-5)
#define BUS_DYN_DEF_LIM_RELEASE_MS    80
#define BUS_DYN_DEF_LIM_LOOKAHEAD     1

#define BUS_DYN_COMP_RATIO_INF        201   /* ratio_x10 value meaning inf:1 */
#define BUS_DYN_DUCK_NEVER_MASK       0x02  /* the Drums bus: never ducked */
#define BUS_DYN_ENV_RELEASE_MIN_MS    10    /* release_ms range, and the synced clamp */
#define BUS_DYN_ENV_RELEASE_MAX_MS    2000

/* Envelope stages: the duck, then each bus's compressor. */
#define BUS_DYN_ENV_DUCK              0
#define BUS_DYN_ENV_COMP(b)           (1 + (b))
#define BUS_DYN_ENV_STAGES            (1 + FX_BUS_COUNT)

typedef enum {
    BUS_DYN_ENV_ATTACK = 0, BUS_DYN_ENV_HOLD, BUS_DYN_ENV_RELEASE, BUS_DYN_ENV_REL_SYNC,
    BUS_DYN_ENV_REL_DIV,
    BUS_DYN_ENV_FIELD_COUNT
} bus_dyn_env_field_t;

typedef enum {
    BUS_DYN_DUCK_ON = 0, BUS_DYN_DUCK_SRC, BUS_DYN_DUCK_DEPTH, BUS_DYN_DUCK_MASK,
    BUS_DYN_DUCK_VEL, BUS_DYN_DUCK_MODE,
    BUS_DYN_DUCK_FIELD_COUNT
} bus_dyn_duck_field_t;

typedef enum {
    BUS_DYN_COMP_ON = 0, BUS_DYN_COMP_THR, BUS_DYN_COMP_RATIO, BUS_DYN_COMP_KNEE,
    BUS_DYN_COMP_MAKEUP, BUS_DYN_COMP_MIX, BUS_DYN_COMP_SC_SRC, BUS_DYN_COMP_SC_FILT,
    BUS_DYN_COMP_FIELD_COUNT
} bus_dyn_comp_field_t;

typedef enum {
    BUS_DYN_LIM_ON = 0, BUS_DYN_LIM_CEILING, BUS_DYN_LIM_RELEASE, BUS_DYN_LIM_LOOKAHEAD,
    BUS_DYN_LIM_FIELD_COUNT
} bus_dyn_lim_field_t;

/* The fallback defaults above, every field. Pure; any task. */
void bus_dyn_defaults(bus_dyn_params_t *out);

/* Clamp every field of *p into its range (the setters' clamp). Pure. */
void bus_dyn_clamp_params(bus_dyn_params_t *p);

/* Boot values (bus_dyn_defaults) and the source synths' note outputs, all
 * off. Once, single-threaded, before any task applies AMY events (ahead of
 * the first amy_helpers send and of the render task): it creates AMY's
 * note-output records for the drum synths, which the render task and the
 * ingest pump read unlocked once they run. */
void bus_dyn_init(void);

/* One getter and setter per field family. A setter clamps the value into
 * its field's range, stores it and returns true when the stored value
 * changed (false, nothing done, for an unknown field or bus). A change of
 * duck_on or duck_src moves the source synth's note output (the old synth's
 * goes off first). UI task. */
int32_t bus_dyn_get_duck(bus_dyn_duck_field_t f);
bool    bus_dyn_set_duck(bus_dyn_duck_field_t f, int32_t v);
int32_t bus_dyn_get_comp(uint8_t bus, bus_dyn_comp_field_t f);
bool    bus_dyn_set_comp(uint8_t bus, bus_dyn_comp_field_t f, int32_t v);
/* Gain reduction of bus's compressor, 0.1 dB units, >= 0: the smoothed gain
 * computer output, before makeup and mix; 0 while off. The render task
 * writes it once per block; any task reads it (one atomic word). */
int32_t bus_dyn_get_comp_gr_x10(uint8_t bus);
int32_t bus_dyn_get_lim(bus_dyn_lim_field_t f);
bool    bus_dyn_set_lim(bus_dyn_lim_field_t f, int32_t v);
/* The same family for one envelope stage (BUS_DYN_ENV_DUCK or
 * BUS_DYN_ENV_COMP(b)); false for an unknown stage or field. A change of
 * release_ms, rel_sync or rel_div re-publishes the stage's release in
 * force. UI task. */
int32_t bus_dyn_get_env(uint8_t stage, bus_dyn_env_field_t f);
bool    bus_dyn_set_env(uint8_t stage, bus_dyn_env_field_t f, int32_t v);
/* The stage's release in force in ms: release_ms in Free, the synced and
 * clamped length in Sync; 0 for an unknown stage. One atomic load; any
 * task. */
int32_t bus_dyn_env_release_ms(uint8_t stage);
/* Re-derives the release in force of every stage in Sync at the sequencer's
 * current BPM. sequencer_core_set_bpm calls it (thread note above). */
void    bus_dyn_on_tempo_change(void);

/* Snapshot: every field as stored, and every field replaced (clamped), with
 * every stage's release in force published and the source synth's note
 * output re-sent whether or not it changed (a project load). UI task. */
void bus_dyn_get_params(bus_dyn_params_t *out);
void bus_dyn_apply_params(const bus_dyn_params_t *p);

/* True while the duck is on and the Drums group is not split: the duck is
 * then doing nothing. UI task. */
bool bus_dyn_duck_needs_split(void);

/* False if the note-output records could not be allocated at init, so the duck
 * has no trigger. UI task. */
bool bus_dyn_duck_available(void);

/* Periodic UI-task service (the 50 ms frame): publishes the Drums split
 * state to the render task. Two compares while it is unchanged. */
void bus_dyn_service(void);

/* False when the limiter's scratch could not be allocated at init: lim_on
 * is then stored and saved, and the stage does nothing. UI task. */
bool bus_dyn_lim_available(void);

/* The limiter's gain reduction over the last rendered block, dB x 10, 0
 * while it is off or not reducing. One atomic load; any task. */
int32_t bus_dyn_lim_gr_x10db(void);

/* ── Render-side entry points ── */

/* AMY's amy_external_bus_postprocess_hook (contract in the block comment
 * above). buf is AMY_NCHANS sequential channel blocks of len SAMPLEs. */
void bus_dyn_bus_hook(uint16_t bus, SAMPLE *buf, uint16_t len);

/* AMY's amy_external_cv_output_hook: on channel 0 with volts > 0 (a note-on
 * of the source synth), stores the hit and its velocity (volts / 5 as
 * 0..127) for the next dispatch; any other call does nothing. */
void bus_dyn_cv_hook(uint8_t channel, float volts);

#ifdef __cplusplus
}
#endif

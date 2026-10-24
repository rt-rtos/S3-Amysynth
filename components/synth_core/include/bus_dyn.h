#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "amy.h"        /* SAMPLE */
#include "fx_bus.h"     /* FX_BUS_COUNT */
#include "seq_model.h"  /* SEQ_TRACKS */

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
 * Duck: every note-on of one drum track (duck_src) ducks the buses in
 * duck_bus_mask by duck_depth_db, with attack, hold and release linear in
 * dB, evaluated per 32-frame sub-block and ramped per sample. The trigger is
 * AMY's note output: the source synth (SEQ_DRUM_SYNTH_BASE + duck_src) gets
 * a CV/gate note output with its velocity on control output 0, pitch and
 * gate parked on output 3, while the duck is on; bus_dyn_cv_hook receives
 * it. The Drums bus (1) is never ducked, and the duck does nothing while the
 * Drums group is not split (the kick would be on bus 0, ducking itself).
 *
 * Compressor (comp[b], one per bus, after the duck on the same bus): a
 * feedforward peak compressor keyed by its own bus or another (sc_src),
 * the key read before any dynamics gain and scaled by the key bus's mixdown
 * gain, so thr_db is re the mixdown's full scale. sc_filt filters the key's
 * (L+R)/2 first: low-pass 20 kHz (-1) down to 60 Hz (-100), high-pass 20 Hz
 * (1) up to 2 kHz (100). Gain per 32-frame sub-block, ramped per sample;
 * mix_pct blends the gain with unity (parallel compression).
 *
 * Limiter: keeps the mixdown's weighted bus sum at or under lim_ceiling
 * (dB re the soft clip's knee, FIRST_NONLIN = 0.90 FS; on the ESP output,
 * which AMY halves after the clip, 6.02 dB lower). Detector: the sum's peak
 * per 32-frame sub-block, both channels. Gains at the sub-block boundaries:
 * the first is the last block's end gain, each next one the lowest of the
 * release's rise from the one before and what the two sub-blocks either
 * side need (ceiling / peak, at most 1); a linear ramp between boundaries,
 * the same on every bus the mixdown hears. Release: per sub-block the
 * reduction in dB shrinks by exp(-0.667 ms / lim_release_ms). Lookahead
 * delays every bus 32 frames (0.67 ms) so the solve sees the sub-block
 * after the block; without it a block's first sub-block can pass the
 * ceiling (its ramp starts at the last block's gain).
 *
 * Parameters (persisted in the project's DYNA section in this order; a
 * setter or bus_dyn_apply_params clamps into the range):
 *   duck_on 0..1 (0)               duck_src 0..SEQ_TRACKS-1 (0)
 *   duck_depth_db 0..30 (9)        duck_attack_ms 0..50 (5)
 *   duck_hold_ms 0..500 (20)       duck_release_ms 10..2000 (200)
 *   duck_bus_mask bits 0..FX_BUS_COUNT-1, bit 1 cleared (0x05)
 *   duck_vel 0..1 (0): depth scaled by the key velocity / 127
 *   comp[b], b = 0..FX_BUS_COUNT-1:
 *     on 0..1 (0)  thr_db -48..0 (-18)  ratio_x10 10..201, 201 = inf (40)
 *     knee_db 0..12 (6)  attack_x10ms 7..500 (50)  release_ms 20..2000 (120)
 *     makeup_db 0..24 (0)  mix_pct 0..100 (100)
 *     sc_src 0 self, k = 1..FX_BUS_COUNT keyed by bus k-1 (0)
 *     sc_filt -100..100: < 0 low-pass, > 0 high-pass, 0 none (0)
 *   lim_on 0..1 (0)  lim_ceiling_x10db -120..0, dB x10 re the clip knee (-5)
 *   lim_release_ms 10..1000 (80)  lim_lookahead 0..1 (1)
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
 *   one-shot played late). One atomic store. */

typedef struct {
    uint8_t  on;
    int8_t   thr_db;
    uint8_t  ratio_x10;
    uint8_t  knee_db;
    uint16_t attack_x10ms;
    uint16_t release_ms;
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
    uint8_t  duck_attack_ms;
    uint16_t duck_hold_ms;
    uint16_t duck_release_ms;
    uint8_t  duck_bus_mask;
    uint8_t  duck_vel;
    bus_dyn_comp_t comp[FX_BUS_COUNT];
    uint8_t  lim_on;
    int8_t   lim_ceiling_x10db;
    uint16_t lim_release_ms;
    uint8_t  lim_lookahead;
} bus_dyn_params_t;

/* Fallback defaults (the project format's, and the boot values). */
#define BUS_DYN_DEF_DUCK_DEPTH_DB     9
#define BUS_DYN_DEF_DUCK_ATTACK_MS    5
#define BUS_DYN_DEF_DUCK_HOLD_MS      20
#define BUS_DYN_DEF_DUCK_RELEASE_MS   200
#define BUS_DYN_DEF_DUCK_BUS_MASK     0x05
#define BUS_DYN_DEF_COMP_THR_DB       (-18)
#define BUS_DYN_DEF_COMP_RATIO_X10    40
#define BUS_DYN_DEF_COMP_KNEE_DB      6
#define BUS_DYN_DEF_COMP_ATTACK_X10MS 50
#define BUS_DYN_DEF_COMP_RELEASE_MS   120
#define BUS_DYN_DEF_COMP_MIX_PCT      100
#define BUS_DYN_DEF_LIM_CEILING_X10DB (-5)
#define BUS_DYN_DEF_LIM_RELEASE_MS    80
#define BUS_DYN_DEF_LIM_LOOKAHEAD     1

#define BUS_DYN_COMP_RATIO_INF        201   /* ratio_x10 value meaning inf:1 */
#define BUS_DYN_DUCK_NEVER_MASK       0x02  /* the Drums bus: never ducked */

typedef enum {
    BUS_DYN_DUCK_ON = 0, BUS_DYN_DUCK_SRC, BUS_DYN_DUCK_DEPTH, BUS_DYN_DUCK_ATTACK,
    BUS_DYN_DUCK_HOLD, BUS_DYN_DUCK_RELEASE, BUS_DYN_DUCK_MASK, BUS_DYN_DUCK_VEL,
    BUS_DYN_DUCK_FIELD_COUNT
} bus_dyn_duck_field_t;

typedef enum {
    BUS_DYN_COMP_ON = 0, BUS_DYN_COMP_THR, BUS_DYN_COMP_RATIO, BUS_DYN_COMP_KNEE,
    BUS_DYN_COMP_ATTACK, BUS_DYN_COMP_RELEASE, BUS_DYN_COMP_MAKEUP, BUS_DYN_COMP_MIX,
    BUS_DYN_COMP_SC_SRC, BUS_DYN_COMP_SC_FILT,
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

/* Snapshot: every field as stored, and every field replaced (clamped), with
 * the source synth's note output re-sent whether or not it changed (a
 * project load). UI task. */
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

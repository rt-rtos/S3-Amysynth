#pragma once

#include <stdatomic.h>
#include <stdint.h>
#include "bus_dyn.h"

#ifndef AMY_USE_FIXEDPOINT
#error "bus_dyn works on AMY's s8.23 fixed-point SAMPLE"
#endif

typedef int32_t s823_t;
typedef int32_t log2_s823_t;
typedef int32_t q30_t;

#define S823_FRAC_BITS   23
#define S823_ONE         ((s823_t)1 << S823_FRAC_BITS)
#define Q30_ONE          ((int64_t)1 << 30)
#define Q30_TO_S823_BITS (30 - S823_FRAC_BITS)

#define LOG2_10          3.321928094887362
#define DB_TO_LOG2_S823  ((log2_s823_t)(LOG2_10 / 20 * S823_ONE + 0.5))

static inline int32_t mul_s823(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * b) >> S823_FRAC_BITS);
}

static inline s823_t s823_from_q30(q30_t v)
{
    return (v + (1 << (Q30_TO_S823_BITS - 1))) >> Q30_TO_S823_BITS;
}

static inline int32_t shift_right_rounded(int64_t v, int bits)
{
    return (int32_t)((v + ((int64_t)1 << (bits - 1))) >> bits);
}

#define DYN_UNITY_GAIN              S823_ONE
#define DYN_SUBBLOCK_FRAMES         32
#define DYN_SUBBLOCKS               (AMY_BLOCK_SIZE / DYN_SUBBLOCK_FRAMES)
#define DYN_STEREO_BLOCK_SAMPLES    (AMY_NCHANS * AMY_BLOCK_SIZE)
#define DYN_STEREO_SUBBLOCK_SAMPLES (AMY_NCHANS * DYN_SUBBLOCK_FRAMES)
#define DYN_DRUMS_BUS_MASK          (1 << FX_BUS_DRUMS)

#define DYN_RATIO_ONE_X10             10
#define DYN_COMP_SIDECHAIN_FILTER_MAX 100

typedef SAMPLE dyn_mono_subblock_t[DYN_SUBBLOCK_FRAMES];
typedef SAMPLE dyn_stereo_subblock_t[DYN_STEREO_SUBBLOCK_SAMPLES];
typedef SAMPLE dyn_stereo_block_t[DYN_STEREO_BLOCK_SAMPLES];

_Static_assert(AMY_BLOCK_SIZE % DYN_SUBBLOCK_FRAMES == 0, "sub-blocks must tile the block");
_Static_assert(AMY_NCHANS == 2, "the kernels are stereo");

enum { DYN_ENV_RELEASE_IN_FORCE_MS = BUS_DYN_ENV_FIELD_COUNT, DYN_ENV_SHARED_COUNT };

/* Stored and loaded one field at a time. A reader can meet a half-changed set; it compares every field again
 * each block, so the mix lasts one block. */
typedef struct {
    _Atomic int32_t duck[BUS_DYN_DUCK_FIELD_COUNT];
    _Atomic int32_t comp[FX_BUS_COUNT][BUS_DYN_COMP_FIELD_COUNT];
    _Atomic int32_t env[BUS_DYN_ENV_OWNER_COUNT][DYN_ENV_SHARED_COUNT];
    _Atomic int32_t lim[BUS_DYN_LIM_FIELD_COUNT];
    _Atomic int32_t drums_split;
} dyn_ui_to_render_t;

extern dyn_ui_to_render_t g_dyn_ui_to_render;

static inline int32_t dyn_load(_Atomic int32_t *shared)
{
    return atomic_load_explicit(shared, memory_order_relaxed);
}

static inline bool dyn_reload_if_changed(int32_t *copy, _Atomic int32_t *shared)
{
    int32_t v = dyn_load(shared);
    if (v == *copy) return false;
    *copy = v;
    return true;
}

typedef struct {
    SAMPLE *bus[FX_BUS_COUNT];
    uint8_t bus_count;
} dyn_block_t;

static inline SAMPLE *dyn_subblock_left(SAMPLE *bus, int subblock)
{
    return bus + subblock * DYN_SUBBLOCK_FRAMES;
}

static inline SAMPLE *dyn_right_of(SAMPLE *left)
{
    return left + AMY_BLOCK_SIZE;
}

#define DYN_HIT_NONE          0u
#define DYN_HIT_FLAG          0x100u
#define DYN_HIT_VELOCITY_MASK 0x7Fu
#define DYN_VELOCITY_MAX      127

void dyn_comp_measure_keys_before_gains(const dyn_block_t *block);
void dyn_duck_apply(dyn_block_t *block, uint32_t hit);
void dyn_comp_apply(dyn_block_t *block);
void dyn_limiter_apply(dyn_block_t *block);

void dyn_limiter_alloc(void);

#define DYN_ENV_TENTHS_COVERED_IN_SET_TIME 9

typedef struct {
    int32_t attack_x10ms;
    int32_t hold_ms;
    int32_t release_ms;
    bool    loaded;
    s823_t  attack_coef;
    s823_t  release_coef;
    int32_t hold_subblocks;
    log2_s823_t gain_log2;
    int32_t hold_subblocks_left;
} dyn_env_t;

bool dyn_env_reload_settings(dyn_env_t *env, uint8_t env_owner);

q30_t dyn_one_minus_exp_neg_q30(int64_t x_q30);

static inline log2_s823_t dyn_env_target_reaching_in_set_time(log2_s823_t gain_log2)
{
    return (log2_s823_t)((int64_t)gain_log2 * 10 / DYN_ENV_TENTHS_COVERED_IN_SET_TIME);
}

static inline bool dyn_env_step_toward(dyn_env_t *env, log2_s823_t target)
{
    s823_t coef;
    bool attacking = target <= env->gain_log2;
    if (attacking) {
        if (target < 0) env->hold_subblocks_left = env->hold_subblocks;
        coef = env->attack_coef;
    } else if (env->hold_subblocks_left > 0) {
        env->hold_subblocks_left--;
        return false;
    } else {
        coef = env->release_coef;
    }
    log2_s823_t step = mul_s823(target - env->gain_log2, coef);
    env->gain_log2 = step ? env->gain_log2 + step : target;
    return attacking;
}

void dyn_gain_ramp_saturating(dyn_mono_subblock_t left, dyn_mono_subblock_t right, s823_t start_gain,
                              s823_t end_gain);
void dyn_gain_ramp_attenuating(dyn_mono_subblock_t left, dyn_mono_subblock_t right, s823_t start_gain,
                               s823_t end_gain);

void dyn_mix_set(dyn_stereo_block_t mix, const dyn_stereo_block_t bus, s823_t gain);
void dyn_mix_add(dyn_stereo_block_t mix, const dyn_stereo_block_t bus, s823_t gain);
void dyn_mix_set_ramped(dyn_stereo_block_t mix, const dyn_stereo_block_t bus, s823_t gain_before_block,
                        s823_t gain_step);
void dyn_mix_add_ramped(dyn_stereo_block_t mix, const dyn_stereo_block_t bus, s823_t gain_before_block,
                        s823_t gain_step);

void dyn_delay_one_subblock(dyn_stereo_block_t bus, dyn_stereo_subblock_t carry);

s823_t dyn_peak(const dyn_mono_subblock_t left, const dyn_mono_subblock_t right);
s823_t dyn_mono_peak_lowpassed(const dyn_mono_subblock_t left, const dyn_mono_subblock_t right, q30_t coef,
                               SAMPLE *lowpass_state);
s823_t dyn_mono_peak_highpassed(const dyn_mono_subblock_t left, const dyn_mono_subblock_t right, q30_t coef,
                                SAMPLE *lowpass_state);

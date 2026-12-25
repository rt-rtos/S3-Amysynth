#include "bus_dyn_internal.h"

#include <assert.h>

_Static_assert(DYN_ENV_TENTHS_COVERED_IN_SET_TIME == 9, "covering 9 tenths of a step takes ln(10) time constants");
#define LN_10              2.302585092994046
#define X10MS_PER_SECOND   10000
#define X10MS_PER_MS       10
#define INSTANT_MAX_X10MS  3
_Static_assert(INSTANT_MAX_X10MS >= 0, "a time of 0 would divide by zero in coef_covering_nine_tenths_in");

#define X_WHERE_THE_FIFTH_POWER_OVERFLOWS_INT64 48

static inline int64_t mul_q30(int64_t a, int64_t b)
{
    return (a * b) >> 30;
}

/* exp(-x) = exp(-x/32)^32. For x below 4, all that callers pass, the result is within 6e-8, half an LSB of s8.23. */
q30_t dyn_one_minus_exp_neg_q30(int64_t x_q30)
{
    assert(x_q30 >= 0 && x_q30 < X_WHERE_THE_FIFTH_POWER_OVERFLOWS_INT64 * Q30_ONE);
    enum { HALVINGS = 5 };
    int64_t x = x_q30 >> HALVINGS;
    int64_t x2 = mul_q30(x, x), x3 = mul_q30(x2, x), x4 = mul_q30(x3, x), x5 = mul_q30(x4, x);
    int64_t exp_neg = Q30_ONE - x + x2 / 2 - x3 / 6 + x4 / 24 - x5 / 120;
    for (int i = 0; i < HALVINGS; i++) exp_neg = mul_q30(exp_neg, exp_neg);
    return (q30_t)(Q30_ONE - exp_neg);
}

static s823_t coef_covering_nine_tenths_in(int32_t x10ms)
{
    if (x10ms <= INSTANT_MAX_X10MS) return S823_ONE;
    const int32_t ln_10_x10ms_per_second = (int32_t)(LN_10 * X10MS_PER_SECOND + 0.5);
    int64_t subblock_over_time_constant_q30 =
        ((int64_t)DYN_SUBBLOCK_FRAMES * ln_10_x10ms_per_second << 30) / ((int64_t)AMY_SAMPLE_RATE * x10ms);
    return s823_from_q30(dyn_one_minus_exp_neg_q30(subblock_over_time_constant_q30));
}

static int32_t subblocks_nearest(int32_t ms)
{
    int64_t frames = (int64_t)ms * AMY_SAMPLE_RATE / 1000;
    return (int32_t)((frames + DYN_SUBBLOCK_FRAMES / 2) / DYN_SUBBLOCK_FRAMES);
}

bool dyn_env_reload_settings(dyn_env_t *env, uint8_t env_owner)
{
    _Atomic int32_t *shared = g_dyn_ui_to_render.env[env_owner];
    int32_t attack_x10ms = dyn_load(&shared[BUS_DYN_ENV_ATTACK_X10MS]);
    int32_t hold_ms      = dyn_load(&shared[BUS_DYN_ENV_HOLD_MS]);
    int32_t release_ms   = dyn_load(&shared[DYN_ENV_RELEASE_IN_FORCE_MS]);
    if (env->loaded && attack_x10ms == env->attack_x10ms && hold_ms == env->hold_ms &&
        release_ms == env->release_ms)
        return false;
    env->loaded = true;
    env->attack_x10ms = attack_x10ms;
    env->hold_ms = hold_ms;
    env->release_ms = release_ms;
    env->attack_coef = coef_covering_nine_tenths_in(attack_x10ms);
    env->release_coef = coef_covering_nine_tenths_in(release_ms * X10MS_PER_MS);
    env->hold_subblocks = subblocks_nearest(hold_ms);
    return true;
}

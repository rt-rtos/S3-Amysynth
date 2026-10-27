/* bus_dyn_env.c - the envelope shared by the duck and the compressors (model
 * in bus_dyn.h): a stage's coefficients from its rt words. The per-sub-block
 * step is dyn_env_step (bus_dyn_internal.h). Render task only. */

#include "bus_dyn_internal.h"

#define ENV_Q30 ((int64_t)1 << 30)

/* e^-(u/32) by five Taylor terms, squared five times. */
int32_t dyn_one_minus_exp_neg(int64_t u)
{
    int64_t v = u >> 5;
    int64_t v2 = (v * v) >> 30, v3 = (v2 * v) >> 30, v4 = (v3 * v) >> 30, v5 = (v4 * v) >> 30;
    int64_t e = ENV_Q30 - v + v2 / 2 - v3 / 6 + v4 / 24 - v5 / 120;
    for (int i = 0; i < 5; i++) e = (e * e) >> 30;
    return (int32_t)(ENV_Q30 - e);
}

/* One-pole coefficient (s8.23) that covers 90 % of a step in t90_x10ms
 * tenths of a ms at the sub-block rate (32 / 48 kHz): u = T ln 10 / t90.
 * At 0.3 ms and below u leaves the series' domain: the whole step, as for
 * the all-zero words before bus_dyn_init. */
static int32_t env_coef(int32_t t90_x10ms)
{
    if (t90_x10ms <= 3) return BUS_DYN_UNITY;
    int64_t u = ((int64_t)BUS_DYN_SUB * 23026 << 30) / ((int64_t)AMY_SAMPLE_RATE * t90_x10ms);
    return (dyn_one_minus_exp_neg(u) + 64) >> 7;
}

bool dyn_env_sync(dyn_env_t *e, uint8_t stage)
{
    _Atomic int32_t *w = g_bus_dyn_rt.env[stage];
    int32_t att  = bus_dyn_rt_load(&w[BUS_DYN_ENV_ATTACK]);
    int32_t hold = bus_dyn_rt_load(&w[BUS_DYN_ENV_HOLD]);
    int32_t rel  = bus_dyn_rt_load(&w[BUS_DYN_ENV_REL_IN_FORCE]);
    if (e->derived && att == e->seen[0] && hold == e->seen[1] && rel == e->seen[2]) return false;
    e->derived = true;
    e->seen[0] = att;
    e->seen[1] = hold;
    e->seen[2] = rel;
    e->att = env_coef(att);
    e->rel = env_coef(rel * 10);
    e->hold_subs = (int32_t)(((int64_t)hold * AMY_SAMPLE_RATE / 1000 + BUS_DYN_SUB / 2) / BUS_DYN_SUB);
    return true;
}

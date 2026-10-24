/* bus_dyn_comp.c - the per-bus compressor stage (bus_dyn.h). Feedforward, in
 * the log2 domain, once per 32-frame sub-block:
 *   detector  the key block's stereo-linked peak, or the peak of (L+R)/2
 *             through the one-pole sidechain filter, times the key bus's
 *             mixdown gain, so the threshold is re the mixdown's full scale;
 *   computer  over = level - thr; soft knee quadratic over knee_db; gain
 *             reduction over * (1/ratio - 1), -over at inf;
 *   smoothing one pole on the reduction, the attack pole while it deepens,
 *             the release pole while it recovers;
 *   gain      exp2 of reduction + makeup, blended with unity by the mix, and
 *             ramped per sample from the previous sub-block's gain.
 * Render task only, except bus_dyn_get_comp_gr_x10. */

#include "bus_dyn_internal.h"

#define COMP_DB_TO_LOG2      1393318   /* log2(10) / 20, s8.23 */
#define COMP_LOG2_TO_DBX10   3945660   /* 200 / log2(10), Q16: log2 to 0.1 dB */
#define COMP_Q30             ((int64_t)1 << 30)

/* Sidechain filter cutoff, as log2 of 2 pi fc / fs (s8.23) at step 1 plus
 * the span to step 100, over 99 steps: low-pass 20 kHz -> 60 Hz, high-pass
 * 20 Hz -> 2 kHz. */
#define COMP_LP_L2W_1        11647261
#define COMP_LP_L2W_SPAN     (-70303429)
#define COMP_HP_L2W_1        (-71951797)
#define COMP_HP_L2W_SPAN     55732705

typedef struct {
    int32_t seen[BUS_DYN_COMP_FIELD_COUNT];   /* raw fields as last seen */
    bool    derived;
    /* Derived from seen[]. Levels and gains in log2 units, s8.23. */
    bool    on;
    uint8_t key;          /* key bus */
    int8_t  filt;         /* -1 low-pass, 1 high-pass, 0 none */
    int32_t filt_a;       /* filter coefficient, Q30 */
    int32_t thr;
    int32_t half_knee;    /* knee / 2; 0 = hard knee */
    int32_t inv_2knee;    /* 1 / (2 knee), s8.23 */
    int32_t slope;        /* 1/ratio - 1, s8.23 */
    int32_t att, rel;     /* smoothing coefficients, s8.23 */
    int32_t makeup;
    int32_t mix;          /* 0..BUS_DYN_UNITY */
    /* State. */
    int32_t fst;          /* filter state */
    int32_t pk[BUS_DYN_NSUB];   /* this block's key level per sub-block, s8.23 */
    int32_t gr;           /* smoothed gain reduction, <= 0 */
    int32_t gain;         /* gain at the end of the last sub-block, s8.23 */
} comp_t;

static comp_t s_comp[FX_BUS_COUNT] = { [0 ... FX_BUS_COUNT - 1] = { .gain = BUS_DYN_UNITY } };

/* Gain reduction per bus, 0.1 dB units: render writes, any task reads. */
static _Atomic int32_t s_gr_x10[FX_BUS_COUNT];

static inline int32_t mul_s823(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * b) >> 23);
}

/* 1 - e^-u for u (Q30) in 0..4, Q30: e^-(u/32) by five Taylor terms, squared
 * five times. Parameter changes only. */
static int32_t one_minus_exp_neg(int64_t u)
{
    int64_t v = u >> 5;
    int64_t v2 = (v * v) >> 30, v3 = (v2 * v) >> 30, v4 = (v3 * v) >> 30, v5 = (v4 * v) >> 30;
    int64_t e = COMP_Q30 - v + v2 / 2 - v3 / 6 + v4 / 24 - v5 / 120;
    for (int i = 0; i < 5; i++) e = (e * e) >> 30;
    return (int32_t)(COMP_Q30 - e);
}

/* One-pole coefficient for a time constant of tau_x10ms tenths of a ms at
 * the sub-block rate (32 / 48 kHz): u = T / tau. Floored at the attack
 * range's 0.7 ms, which also covers the all-zero words before
 * bus_dyn_init. */
static int32_t smooth_coef(int32_t tau_x10ms)
{
    if (tau_x10ms < 7) tau_x10ms = 7;
    int64_t u = ((int64_t)BUS_DYN_SUB * 10000 << 30) / ((int64_t)AMY_SAMPLE_RATE * tau_x10ms);
    return one_minus_exp_neg(u) >> 7;
}

/* Re-derive compressor b from the raw fields when one of them changed. */
static void comp_sync(uint8_t b)
{
    comp_t *c = &s_comp[b];
    bool changed = !c->derived;
    for (int f = 0; f < BUS_DYN_COMP_FIELD_COUNT; f++) {
        int32_t v = bus_dyn_rt_load(&g_bus_dyn_rt.comp[b][f]);
        if (v != c->seen[f]) { c->seen[f] = v; changed = true; }
    }
    if (!changed) return;
    c->derived = true;
    const int32_t *s = c->seen;

    bool on = s[BUS_DYN_COMP_ON] != 0;
    int8_t filt = s[BUS_DYN_COMP_SC_FILT] < 0 ? -1 : (s[BUS_DYN_COMP_SC_FILT] > 0 ? 1 : 0);
    if (on != c->on || filt != c->filt) c->fst = 0;
    if (on != c->on) {
        c->gr = 0;
        atomic_store_explicit(&s_gr_x10[b], 0, memory_order_relaxed);
    }
    c->on = on;
    c->filt = filt;
    c->key = s[BUS_DYN_COMP_SC_SRC] ? (uint8_t)(s[BUS_DYN_COMP_SC_SRC] - 1) : b;
    if (filt) {
        int32_t n = (filt < 0 ? -s[BUS_DYN_COMP_SC_FILT] : s[BUS_DYN_COMP_SC_FILT]) - 1;
        int32_t l2w = filt < 0 ? COMP_LP_L2W_1 + (int32_t)((int64_t)COMP_LP_L2W_SPAN * n / 99)
                               : COMP_HP_L2W_1 + (int32_t)((int64_t)COMP_HP_L2W_SPAN * n / 99);
        c->filt_a = one_minus_exp_neg((int64_t)exp2_lut(l2w) << 7);
    }
    c->thr = s[BUS_DYN_COMP_THR] * COMP_DB_TO_LOG2;
    int32_t knee = s[BUS_DYN_COMP_KNEE] * COMP_DB_TO_LOG2;
    c->half_knee = knee / 2;
    c->inv_2knee = knee > 0 ? (int32_t)(((int64_t)1 << 46) / (2 * (int64_t)knee)) : 0;
    int32_t ratio = s[BUS_DYN_COMP_RATIO] < 10 ? 10 : s[BUS_DYN_COMP_RATIO];
    c->slope = ratio >= BUS_DYN_COMP_RATIO_INF ? -BUS_DYN_UNITY
             : (int32_t)(((int64_t)10 << 23) / ratio) - BUS_DYN_UNITY;
    c->att = smooth_coef(s[BUS_DYN_COMP_ATTACK]);
    c->rel = smooth_coef(s[BUS_DYN_COMP_RELEASE] * 10);
    c->makeup = s[BUS_DYN_COMP_MAKEUP] * COMP_DB_TO_LOG2;
    c->mix = (int32_t)(((int64_t)s[BUS_DYN_COMP_MIX] * BUS_DYN_UNITY) / 100);
}

/* Static curve: gain reduction (<= 0) for a level, both log2 s8.23. */
static int32_t gain_computer(const comp_t *c, int32_t level)
{
    int32_t over = level - c->thr;
    if (c->half_knee > 0) {
        int32_t t = over + c->half_knee;
        if (t <= 0) return 0;
        if (over < c->half_knee)
            return mul_s823(mul_s823(mul_s823(t, t), c->inv_2knee), c->slope);
    } else if (over <= 0) {
        return 0;
    }
    return mul_s823(over, c->slope);
}

void bus_dyn_comp_detect(const bus_dyn_block_t *blk)
{
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++) {
        comp_sync(b);
        comp_t *c = &s_comp[b];
        if (!c->on || b >= blk->nb) continue;
        if (c->key >= blk->nb) {
            /* The key bus has not rendered yet: silence. */
            for (int k = 0; k < BUS_DYN_NSUB; k++) c->pk[k] = 0;
            continue;
        }
        const int32_t *l = blk->buf[c->key];
        /* The mixdown's gain for the key bus, as amy_fill_buffer computes
         * it after the hooks. */
        SAMPLE scale = MUL4_SS(F2S(0.1f), F2S(amy_global.volume[c->key]));
        for (int k = 0; k < BUS_DYN_NSUB; k++) {
            const int32_t *lk = l + k * BUS_DYN_SUB, *rk = lk + BUS_DYN_BS;
            int32_t p = c->filt == 0 ? dyn_peak2(lk, rk)
                      : c->filt < 0 ? dyn_peak_lp(lk, rk, c->filt_a, &c->fst)
                                    : dyn_peak_hp(lk, rk, c->filt_a, &c->fst);
            int64_t v = ((int64_t)p * scale) >> 23;
            c->pk[k] = v > INT32_MAX ? INT32_MAX : (int32_t)v;
        }
    }
}

void bus_dyn_comp_apply(bus_dyn_block_t *blk)
{
    for (uint8_t b = 0; b < FX_BUS_COUNT && b < blk->nb; b++) {
        comp_t *c = &s_comp[b];
        int32_t *l = blk->buf[b];
        if (!c->on) {
            /* Turned off: back to unity over the first sub-block. */
            if (c->gain != BUS_DYN_UNITY) {
                dyn_ramp2(l, l + BUS_DYN_BS, c->gain, BUS_DYN_UNITY);
                c->gain = BUS_DYN_UNITY;
            }
            continue;
        }
        for (int k = 0; k < BUS_DYN_NSUB; k++) {
            int32_t want = gain_computer(c, log2_lut(c->pk[k]));
            int32_t d = want - c->gr;
            int32_t step = mul_s823(d, d < 0 ? c->att : c->rel);
            c->gr = step ? c->gr + step : want;
            int32_t x = c->gr + c->makeup;
            int32_t g = x ? exp2_lut(x) : BUS_DYN_UNITY;
            g = BUS_DYN_UNITY + mul_s823(c->mix, g - BUS_DYN_UNITY);
            if (g == BUS_DYN_UNITY && c->gain == BUS_DYN_UNITY) continue;
            int32_t *lk = l + k * BUS_DYN_SUB;
            if (c->gain <= BUS_DYN_UNITY && g <= BUS_DYN_UNITY)
                dyn_ramp2_cut(lk, lk + BUS_DYN_BS, c->gain, g);
            else
                dyn_ramp2(lk, lk + BUS_DYN_BS, c->gain, g);
            c->gain = g;
        }
        int32_t x10 = (int32_t)(((int64_t)-c->gr * COMP_LOG2_TO_DBX10 + ((int64_t)1 << 38)) >> 39);
        atomic_store_explicit(&s_gr_x10[b], x10, memory_order_relaxed);
    }
}

int32_t bus_dyn_get_comp_gr_x10(uint8_t bus)
{
    if (bus >= FX_BUS_COUNT) return 0;
    return atomic_load_explicit(&s_gr_x10[bus], memory_order_relaxed);
}

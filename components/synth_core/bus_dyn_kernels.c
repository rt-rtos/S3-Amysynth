/* bus_dyn_kernels.c - per-sample loops of the bus dynamics stages (contract
 * in bus_dyn_internal.h). No calls inside a loop, so each compiles to an
 * Xtensa zero-overhead loop. noinline keeps them in IRAM: LTO would
 * otherwise inline them into their flash-resident callers. */

#include "bus_dyn_internal.h"

/* Saturate to int32 so a gain above unity (compressor makeup up to +24 dB)
 * on a hot bus cannot wrap the product into the wrong sign; the soft clip
 * downstream then handles the over-scale sample. v fits iff its high word is
 * the sign extension of its low word. Written as one select so it compiles
 * to a conditional move (movnez); the two-compare form compiles to a branch
 * chain on the high word. */
static inline int32_t sat32(int64_t v)
{
    int32_t lo = (int32_t)v, hi = (int32_t)(v >> 32);
    int32_t rail = (hi >> 31) ^ INT32_MAX;
    return (hi ^ (lo >> 31)) ? rail : lo;
}

__attribute__((noinline)) AMY_IRAM_ATTR void dyn_ramp2(int32_t *l, int32_t *r, int32_t g0, int32_t g1)
{
    int32_t step = (g1 - g0) / BUS_DYN_SUB;
    int32_t g = g0;
    for (int i = 0; i < BUS_DYN_SUB; i++) {
        l[i] = sat32(((int64_t)l[i] * g) >> 23);
        r[i] = sat32(((int64_t)r[i] * g) >> 23);
        g += step;
    }
}

__attribute__((noinline)) AMY_IRAM_ATTR void dyn_ramp2_cut(int32_t *l, int32_t *r, int32_t g0, int32_t g1)
{
    int32_t step = (g1 - g0) / BUS_DYN_SUB;
    int32_t g = g0;
    for (int i = 0; i < BUS_DYN_SUB; i++) {
        l[i] = (int32_t)(((int64_t)l[i] * g) >> 23);
        r[i] = (int32_t)(((int64_t)r[i] * g) >> 23);
        g += step;
    }
}

/* |x| as unsigned, so the most negative sample does not overflow. */
static inline uint32_t dyn_abs(int32_t x)
{
    return x < 0 ? 0u - (uint32_t)x : (uint32_t)x;
}

__attribute__((noinline)) AMY_IRAM_ATTR int32_t dyn_peak2(const int32_t *l, const int32_t *r)
{
    uint32_t m = 0;
    for (int i = 0; i < BUS_DYN_SUB; i++) {
        uint32_t a = dyn_abs(l[i]), b = dyn_abs(r[i]);
        a = a > b ? a : b;
        m = a > m ? a : m;
    }
    return m > (uint32_t)INT32_MAX ? INT32_MAX : (int32_t)m;
}

/* The filters run on (L+R)/4, which keeps x - y inside int32 for any input;
 * the peak is doubled back to (L+R)/2 on the way out. */
static inline int32_t dyn_peak_x2(uint32_t m)
{
    return m >= 0x40000000u ? INT32_MAX : (int32_t)(m << 1);
}

__attribute__((noinline)) AMY_IRAM_ATTR int32_t dyn_peak_lp(const int32_t *l, const int32_t *r,
                                                           int32_t a, int32_t *st)
{
    int32_t y = *st;
    uint32_t m = 0;
    for (int i = 0; i < BUS_DYN_SUB; i++) {
        int32_t x = (l[i] >> 2) + (r[i] >> 2);
        y += (int32_t)(((int64_t)a * (x - y)) >> 30);
        uint32_t v = dyn_abs(y);
        m = v > m ? v : m;
    }
    *st = y;
    return dyn_peak_x2(m);
}

__attribute__((noinline)) AMY_IRAM_ATTR int32_t dyn_peak_hp(const int32_t *l, const int32_t *r,
                                                           int32_t a, int32_t *st)
{
    int32_t y = *st;
    uint32_t m = 0;
    for (int i = 0; i < BUS_DYN_SUB; i++) {
        int32_t x = (l[i] >> 2) + (r[i] >> 2);
        y += (int32_t)(((int64_t)a * (x - y)) >> 30);
        uint32_t v = dyn_abs(x - y);
        m = v > m ? v : m;
    }
    *st = y;
    return dyn_peak_x2(m);
}

/* The mixdown's term for one bus, both channels: MUL8_SS as amy_fill_buffer
 * applies it, so the sum is the value the soft clip will see. */
__attribute__((noinline)) AMY_IRAM_ATTR void dyn_sum_set(int32_t *s, const int32_t *x, int32_t vs)
{
    for (int i = 0; i < AMY_NCHANS * BUS_DYN_BS; i++) s[i] = MUL8_SS(vs, x[i]);
}

__attribute__((noinline)) AMY_IRAM_ATTR void dyn_sum_add(int32_t *s, const int32_t *x, int32_t vs)
{
    for (int i = 0; i < AMY_NCHANS * BUS_DYN_BS; i++) s[i] += MUL8_SS(vs, x[i]);
}

__attribute__((noinline)) AMY_IRAM_ATTR void dyn_sum_set_ramp(int32_t *s, const int32_t *x, int32_t g0, int32_t step)
{
    int32_t g = g0;
    for (int i = 0; i < BUS_DYN_BS; i++) {
        g += step;
        s[i] = MUL8_SS(g, x[i]);
        s[i + BUS_DYN_BS] = MUL8_SS(g, x[i + BUS_DYN_BS]);
    }
}

__attribute__((noinline)) AMY_IRAM_ATTR void dyn_sum_add_ramp(int32_t *s, const int32_t *x, int32_t g0, int32_t step)
{
    int32_t g = g0;
    for (int i = 0; i < BUS_DYN_BS; i++) {
        g += step;
        s[i] += MUL8_SS(g, x[i]);
        s[i + BUS_DYN_BS] += MUL8_SS(g, x[i + BUS_DYN_BS]);
    }
}

/* Sub-block j of the delayed channel is sub-block j - 1 of the input, the
 * carry standing in for sub-block -1; one pass per frame offset walks the
 * eight sub-blocks, so no loop is a block move the compiler would turn into
 * a memmove call. */
__attribute__((noinline)) AMY_IRAM_ATTR void dyn_delay2(int32_t *buf, int32_t *carry)
{
    for (int c = 0; c < AMY_NCHANS; c++) {
        int32_t *x = buf + c * BUS_DYN_BS, *d = carry + c * BUS_DYN_SUB;
        for (int i = 0; i < BUS_DYN_SUB; i++) {
            int32_t v = d[i];
#pragma GCC unroll 8
            for (int j = 0; j < BUS_DYN_NSUB; j++) {
                int32_t w = x[j * BUS_DYN_SUB + i];
                x[j * BUS_DYN_SUB + i] = v;
                v = w;
            }
            d[i] = v;
        }
    }
}

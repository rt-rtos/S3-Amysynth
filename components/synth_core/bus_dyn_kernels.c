/* bus_dyn_kernels.c - per-sample loops of the bus dynamics stages (contract
 * in bus_dyn_internal.h). No calls inside a loop, so each compiles to an
 * Xtensa zero-overhead loop. noinline keeps them in IRAM: LTO would
 * otherwise inline them into their flash-resident callers. */

#include "bus_dyn_internal.h"

__attribute__((noinline)) AMY_IRAM_ATTR void dyn_ramp2(int32_t *l, int32_t *r, int32_t g0, int32_t g1)
{
    int32_t step = (g1 - g0) / BUS_DYN_SUB;
    int32_t g = g0;
    for (int i = 0; i < BUS_DYN_SUB; i++) {
        l[i] = (int32_t)(((int64_t)l[i] * g) >> 23);
        r[i] = (int32_t)(((int64_t)r[i] * g) >> 23);
        g += step;
    }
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

__attribute__((noinline)) AMY_IRAM_ATTR int32_t dyn_peak2(const int32_t *l, const int32_t *r)
{
    int32_t m = 0;
    for (int i = 0; i < BUS_DYN_SUB; i++) {
        int32_t a = l[i] < 0 ? -l[i] : l[i];
        int32_t b = r[i] < 0 ? -r[i] : r[i];
        a = a > b ? a : b;
        m = a > m ? a : m;
    }
    return m;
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

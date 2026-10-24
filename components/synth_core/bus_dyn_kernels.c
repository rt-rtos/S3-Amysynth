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

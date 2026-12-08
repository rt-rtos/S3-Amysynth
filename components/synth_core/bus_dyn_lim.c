/* bus_dyn_lim.c - the master limiter stage (bus_dyn.h). The detector is the
 * mixdown's own weighted bus sum, peak per 32-frame sub-block; the solve
 * picks one gain per sub-block boundary so no sub-block's linear ramp lets
 * its peak past the ceiling, and that gain ramp goes on every bus the
 * mixdown hears (the mixdown is linear up to its soft clip). With lookahead
 * every bus runs 32 frames late through a per-bus carry, so the solve also
 * sees the sub-block after the block's last one. Render task only, except
 * the init and the two UI-task getters at the bottom. */

#include "bus_dyn_internal.h"
#include "amy_fx.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

static const char *TAG = "bus_dyn";

/* FIRST_NONLIN of AMY's clipping_lookup_table.h (0.90 FS), as a mixdown sum
 * in s8.23: a sample whose |sum| >> 8 reaches it enters the soft clip. */
#define LIM_KNEE_S         ((int32_t)29491 << 8)
/* log2(10) / 200 in s8.23: dB x10 to the log2 domain exp2_lut takes. */
#define LIM_X10DB_TO_LOG2  139332
/* 200 / log2(10) x 1000: log2 to dB x10, scaled for integer math. */
#define LIM_LOG2_TO_X10DB_K 60206
/* Sub-block length in ms over ln 2, s8.23: divided by the release in ms it
 * is the log2 of the per-sub-block factor on the reduction in dB. */
#define LIM_REL_K          ((int32_t)(BUS_DYN_UNITY * (1000.0f * BUS_DYN_SUB / \
                                     ((float)AMY_SAMPLE_RATE * 0.69314718f)) + 0.5f))

/* Scratch: the weighted bus sum of one block, planar stereo; then
 * FX_BUS_COUNT lookahead carries of BUS_DYN_SUB frames per channel. One
 * allocation at init; NULL leaves the limiter unavailable. */
static int32_t *s_mem;
#define LIM_SUM_WORDS   (AMY_NCHANS * BUS_DYN_BS)
#define LIM_CARRY_WORDS (AMY_NCHANS * BUS_DYN_SUB)

/* Gain reduction of the last block, dB x10 (0 while off). */
static _Atomic int32_t s_gr_x10db;

/* The raw fields as last seen and what is derived from them. */
static int32_t s_seen[BUS_DYN_LIM_FIELD_COUNT];
static bool    s_derived;
static int32_t s_ceil;            /* largest |sum| let through, s8.23 */
static int32_t s_rel_a;           /* per-sub-block factor on log2(gain), s8.23 */

/* Gain and lookahead state. */
static bool    s_running;         /* last block ran the stage */
static bool    s_la_running;      /* last block ran with lookahead */
static int32_t s_g = BUS_DYN_UNITY;       /* gain at this block's start */
static int32_t s_r_next = BUS_DYN_UNITY;  /* required gain of the carried sub-block */
static uint32_t s_carry_ok;       /* buses whose carry holds their last 32 frames */

static inline int32_t mul_s823(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * b) >> 23);
}

void bus_dyn_lim_init(void)
{
    if (s_mem) return;
    s_mem = heap_caps_malloc((LIM_SUM_WORDS + FX_BUS_COUNT * LIM_CARRY_WORDS) * sizeof(int32_t),
                             MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_mem) ESP_LOGW(TAG, "limiter scratch alloc failed: limiter unavailable");
}

static void lim_sync(void)
{
    bool changed = !s_derived;
    for (int f = 0; f < BUS_DYN_LIM_FIELD_COUNT; f++) {
        int32_t v = bus_dyn_rt_load(&g_bus_dyn_rt.lim[f]);
        if (v != s_seen[f]) { s_seen[f] = v; changed = true; }
    }
    if (!changed) return;
    s_derived = true;
    int32_t c = mul_s823(LIM_KNEE_S, exp2_lut(s_seen[BUS_DYN_LIM_CEILING] * LIM_X10DB_TO_LOG2));
    s_ceil = c < LIM_KNEE_S ? c : LIM_KNEE_S - 1;
    int32_t ms = s_seen[BUS_DYN_LIM_RELEASE] > 0 ? s_seen[BUS_DYN_LIM_RELEASE] : 1;
    s_rel_a = exp2_lut(-(LIM_REL_K / ms));
}

/* Required gain of a sub-block whose summed peak is pk. */
static int32_t required(int32_t pk)
{
    if (pk <= s_ceil) return BUS_DYN_UNITY;
    return (int32_t)(((int64_t)s_ceil << 23) / pk);
}

/* One sub-block of release from g: the reduction in dB shrinks by s_rel_a. */
static int32_t rise(int32_t g)
{
    if (g >= BUS_DYN_UNITY) return BUS_DYN_UNITY;
    int32_t up = exp2_lut(mul_s823(log2_lut(g), s_rel_a));
    /* Within the tables' rounding of unity the rise stalls: finish it. */
    return (up <= g || up > BUS_DYN_UNITY) ? BUS_DYN_UNITY : up;
}

static inline int32_t min3(int32_t a, int32_t b, int32_t c)
{
    int32_t m = a < b ? a : b;
    return m < c ? m : c;
}

void bus_dyn_lim_apply(bus_dyn_block_t *blk)
{
    lim_sync();
    if (!s_seen[BUS_DYN_LIM_ON] || !s_mem) {
        if (s_running) {
            s_running = false;
            atomic_store_explicit(&s_gr_x10db, 0, memory_order_relaxed);
        }
        return;
    }
    bool la = s_seen[BUS_DYN_LIM_LOOKAHEAD] != 0;
    if (!s_running) {
        s_running = true;
        s_la_running = false;
        s_g = BUS_DYN_UNITY;
    }

    /* This block's mixdown gain per bus, ramped as the mixdown will ramp it. */
    int32_t *sum = s_mem;
    bool any = false;
    uint32_t heard = 0;   /* buses with a nonzero mixdown gain this block */
    for (uint8_t b = 0; b < blk->nb; b++) {
        int32_t g0, step;
        amy_fx_mix_gain(b, &g0, &step);
        if (step == 0) {
            if (g0 == 0) continue;
            if (!any) dyn_sum_set(sum, blk->buf[b], g0);
            else      dyn_sum_add(sum, blk->buf[b], g0);
        } else {
            if (!any) dyn_sum_set_ramp(sum, blk->buf[b], g0, step);
            else      dyn_sum_add_ramp(sum, blk->buf[b], g0, step);
        }
        heard |= 1u << b;
        any = true;
    }

    int32_t rin[BUS_DYN_NSUB], req[BUS_DYN_NSUB + 1];
    for (int k = 0; k < BUS_DYN_NSUB; k++)
        rin[k] = any ? required(dyn_peak2(sum + k * BUS_DYN_SUB, sum + BUS_DYN_BS + k * BUS_DYN_SUB))
                     : BUS_DYN_UNITY;

    if (la) {
        /* Output sub-block k is input sub-block k-1; the carried one
         * opens the block and input sub-block 7 is next block's first.
         * A carry that does not hold its bus's last 32 frames is filled
         * with this block's first 32 when lookahead starts (the stream
         * repeats them once rather than jump to silence) and with silence
         * for a bus that was not rendered last block. */
        if (!s_la_running) { s_carry_ok = 0; s_r_next = rin[0]; }
        for (uint8_t b = 0; b < blk->nb; b++) {
            int32_t *carry = s_mem + LIM_SUM_WORDS + b * LIM_CARRY_WORDS;
            if (!(s_carry_ok & (1u << b))) {
                for (int c = 0; c < AMY_NCHANS; c++)
                    for (int i = 0; i < BUS_DYN_SUB; i++)
                        carry[c * BUS_DYN_SUB + i] = s_la_running ? 0 : blk->buf[b][c * BUS_DYN_BS + i];
            }
            dyn_delay2(blk->buf[b], carry);
        }
        s_carry_ok = (1u << blk->nb) - 1u;
        req[0] = s_r_next;
        for (int k = 0; k < BUS_DYN_NSUB; k++) req[k + 1] = rin[k];
        s_r_next = rin[BUS_DYN_NSUB - 1];
    } else {
        for (int k = 0; k < BUS_DYN_NSUB; k++) req[k] = rin[k];
        req[BUS_DYN_NSUB] = BUS_DYN_UNITY;
    }
    s_la_running = la;

    /* Boundary gains: g[0] is where the last block ended; each later one
     * is as high as the release allows but no higher than either
     * neighbouring sub-block needs, so every ramp stays under both of its
     * sub-block's ends' requirement. Without lookahead g[0] cannot follow
     * req[0]: that sub-block may pass the ceiling. */
    int32_t g[BUS_DYN_NSUB + 1];
    g[0] = s_g;
    int32_t gmin = g[0];
    for (int k = 0; k < BUS_DYN_NSUB; k++) {
        g[k + 1] = min3(rise(g[k]), req[k], req[k + 1]);
        if (g[k + 1] < gmin) gmin = g[k + 1];
    }
    s_g = g[BUS_DYN_NSUB];

    if (gmin < BUS_DYN_UNITY) {
        for (int k = 0; k < BUS_DYN_NSUB; k++) {
            if (g[k] == BUS_DYN_UNITY && g[k + 1] == BUS_DYN_UNITY) continue;
            for (uint8_t b = 0; b < blk->nb; b++) {
                if (!(heard & (1u << b))) continue;
                int32_t *l = blk->buf[b] + k * BUS_DYN_SUB;
                dyn_ramp2_cut(l, l + BUS_DYN_BS, g[k], g[k + 1]);
            }
        }
    }

    int32_t gr = 0;
    if (gmin < BUS_DYN_UNITY)
        gr = (int32_t)(((int64_t)-log2_lut(gmin) * LIM_LOG2_TO_X10DB_K / 1000 + (1 << 22)) >> 23);
    atomic_store_explicit(&s_gr_x10db, gr, memory_order_relaxed);
}

/* ── UI task ─────────────────────────────────────────────────────────────── */

bool bus_dyn_lim_available(void)
{
    return s_mem != NULL;
}

int32_t bus_dyn_lim_gr_x10db(void)
{
    return atomic_load_explicit(&s_gr_x10db, memory_order_relaxed);
}

#pragma once

/* bus_dyn's render side, shared by the dispatcher (bus_dyn.c), its stages
 * (bus_dyn_duck.c, bus_dyn_comp.c, bus_dyn_lim.c), their shared envelope
 * (bus_dyn_env.c) and the kernels (bus_dyn_kernels.c). Render task only,
 * except where marked. */

#include <stdatomic.h>
#include <stdint.h>
#include "bus_dyn.h"

#ifndef AMY_USE_FIXEDPOINT
#error "bus_dyn works on AMY's s8.23 fixed-point SAMPLE"
#endif

#define BUS_DYN_BS     AMY_BLOCK_SIZE
#define BUS_DYN_SUB    32                            /* frames per control sub-block */
#define BUS_DYN_NSUB   (BUS_DYN_BS / BUS_DYN_SUB)    /* gain updates per block */
#define BUS_DYN_UNITY  ((int32_t)1 << 23)            /* gain 1.0 in s8.23 */

_Static_assert(BUS_DYN_BS % BUS_DYN_SUB == 0, "sub-blocks must tile the block");
_Static_assert(AMY_NCHANS == 2, "the kernels are stereo");

/* env[stage][BUS_DYN_ENV_REL_IN_FORCE]: the release in force in ms, the only
 * release word the stages read (bus_dyn_env_release_ms). */
#define BUS_DYN_ENV_REL_IN_FORCE BUS_DYN_ENV_FIELD_COUNT

/* The parameters as the render task sees them: one atomic word per field,
 * written (relaxed) by the UI task's setters, each valid alone. split_ok is
 * the Drums group's split flag (bus_dyn_service). */
typedef struct {
    _Atomic int32_t duck[BUS_DYN_DUCK_FIELD_COUNT];
    _Atomic int32_t comp[FX_BUS_COUNT][BUS_DYN_COMP_FIELD_COUNT];
    _Atomic int32_t env[BUS_DYN_ENV_STAGES][BUS_DYN_ENV_FIELD_COUNT + 1];
    _Atomic int32_t lim[BUS_DYN_LIM_FIELD_COUNT];
    _Atomic int32_t split_ok;
} bus_dyn_rt_t;

extern bus_dyn_rt_t g_bus_dyn_rt;

static inline int32_t bus_dyn_rt_load(_Atomic int32_t *w)
{
    return atomic_load_explicit(w, memory_order_relaxed);
}

/* One block in view at the dispatch: the post-FX block of buses 0..nb-1. */
typedef struct {
    SAMPLE *buf[FX_BUS_COUNT];
    uint8_t nb;
} bus_dyn_block_t;

/* Stage entry points, called by the dispatcher in this order once per
 * block. A stage that is off returns at once and leaves the blocks as they
 * are. `key` is the duck's trigger consumed this block: 0 for none, else
 * 0x100 | velocity (0..127). */
void bus_dyn_comp_detect(const bus_dyn_block_t *blk);
void bus_dyn_duck_apply(bus_dyn_block_t *blk, uint32_t key);
void bus_dyn_comp_apply(bus_dyn_block_t *blk);
void bus_dyn_lim_apply(bus_dyn_block_t *blk);

/* The limiter's scratch and carries, one internal-RAM allocation; on
 * failure the limiter stays unavailable. bus_dyn_init, single-threaded. */
void bus_dyn_lim_init(void);

/* ── Envelope (bus_dyn_env.c; the model is in bus_dyn.h's block comment) ── */

/* One stage's envelope: coefficients derived from its rt words, and state. */
typedef struct {
    int32_t seen[3];      /* attack_x10ms, hold_ms, release in force, as last seen */
    bool    derived;
    int32_t att, rel;     /* one-pole coefficients, s8.23 */
    int32_t hold_subs;    /* hold in sub-blocks */
    int32_t r;            /* reduction, log2 units s8.23, <= 0 */
    int32_t hold_left;    /* sub-blocks of hold before the release resumes */
} dyn_env_t;

/* Re-derive e from stage's rt words when one of them changed; true if so.
 * State (r, hold_left) is kept. */
bool dyn_env_sync(dyn_env_t *e, uint8_t stage);

/* 1 - e^-u for u (Q30) in 0..4, Q30. Parameter changes only. */
int32_t dyn_one_minus_exp_neg(int64_t u);

/* One sub-block toward target t (log2 s8.23, <= 0). Returns true when it
 * took the attack branch (t <= r), where a target below 0 also restarts the
 * hold; a step that rounds to 0 lands r on t. */
static inline bool dyn_env_step(dyn_env_t *e, int32_t t)
{
    int32_t a;
    bool attack = t <= e->r;
    if (attack) {
        if (t < 0) e->hold_left = e->hold_subs;
        a = e->att;
    } else if (e->hold_left > 0) {
        e->hold_left--;
        return false;
    } else {
        a = e->rel;
    }
    int32_t step = (int32_t)(((int64_t)(t - e->r) * a) >> 23);
    e->r = step ? e->r + step : t;
    return attack;
}

/* ── Kernels (bus_dyn_kernels.c): planar stereo s8.23, channel c of a bus
 * block at buf + c * BUS_DYN_BS. Gains are s8.23 (BUS_DYN_UNITY = 1.0). */

/* In place over one sub-block of both channels: x *= g, g ramping linearly
 * from g0 toward g1 (g0 at the first frame, g1 - step at the last, so the
 * next sub-block starting at g1 continues the line). */
void dyn_ramp2(int32_t *l, int32_t *r, int32_t g0, int32_t g1);

/* dyn_ramp2 for 0 <= g0, g1 <= BUS_DYN_UNITY, without its saturation: at
 * such a gain |x * g| >> 23 <= |x|, so the result is the same, in about
 * two thirds of the cycles. Every gain between the two ends is in that
 * range too. */
void dyn_ramp2_cut(int32_t *l, int32_t *r, int32_t g0, int32_t g1);

/* s = the mixdown's term for one bus, MUL8_SS(vs, x), over both channels
 * of a block (AMY_NCHANS * BUS_DYN_BS words); dyn_sum_add adds it to s. */
void dyn_sum_set(int32_t *s, const int32_t *x, int32_t vs);
void dyn_sum_add(int32_t *s, const int32_t *x, int32_t vs);
/* The same with the mixdown's ramped gain (amy_fx_mix_gain): frame i of
 * both channels scaled by g0 + (i + 1) * step. */
void dyn_sum_set_ramp(int32_t *s, const int32_t *x, int32_t g0, int32_t step);
void dyn_sum_add_ramp(int32_t *s, const int32_t *x, int32_t g0, int32_t step);

/* In place: both channels of a bus block delayed by BUS_DYN_SUB frames,
 * through carry (AMY_NCHANS * BUS_DYN_SUB words: in, the frames that open
 * the block; out, the block's last BUS_DYN_SUB frames). */
void dyn_delay2(int32_t *buf, int32_t *carry);

/* Peak over one sub-block of both channels, linked: max(|l|, |r|). */
int32_t dyn_peak2(const int32_t *l, const int32_t *r);

/* Peak over one sub-block of (L+R)/2 through a one-pole low-pass
 * (y += a (x - y)) or its complementary high-pass (x - y); a is Q30,
 * 1 - e^-w for w = 2 pi fc / fs. *st carries the low-pass state from one
 * call to the next. */
int32_t dyn_peak_lp(const int32_t *l, const int32_t *r, int32_t a, int32_t *st);
int32_t dyn_peak_hp(const int32_t *l, const int32_t *r, int32_t a, int32_t *st);

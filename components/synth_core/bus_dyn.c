/* bus_dyn.c - bus dynamics: parameters, the trigger note output and the
 * dispatcher (contract in bus_dyn.h; render-side shapes in
 * bus_dyn_internal.h). The stages live in bus_dyn_duck.c, bus_dyn_comp.c and
 * bus_dyn_lim.c. */

#include "bus_dyn_internal.h"
#include "synth_slots.h"
#include "custompatches/clip_bounce.h"
#include "sequencer_core.h"   /* sequencer_core_get_bpm: synced release */

bus_dyn_rt_t g_bus_dyn_rt;

/* Trigger word from bus_dyn_cv_hook to the next dispatch: 0, or
 * 0x100 | velocity. */
static _Atomic uint32_t s_key;

/* ── Field ranges ────────────────────────────────────────────────────────── */

typedef struct { int16_t lo, hi; } dyn_range_t;

static const dyn_range_t k_duck_range[BUS_DYN_DUCK_FIELD_COUNT] = {
    [BUS_DYN_DUCK_ON]      = { 0, 1 },
    [BUS_DYN_DUCK_SRC]     = { 0, SEQ_TRACKS - 1 },
    [BUS_DYN_DUCK_DEPTH]   = { 0, 30 },
    [BUS_DYN_DUCK_MASK]    = { 0, (1 << FX_BUS_COUNT) - 1 },
    [BUS_DYN_DUCK_VEL]     = { 0, 1 },
    [BUS_DYN_DUCK_MODE]    = { 0, 1 },
};

static const dyn_range_t k_comp_range[BUS_DYN_COMP_FIELD_COUNT] = {
    [BUS_DYN_COMP_ON]      = { 0, 1 },
    [BUS_DYN_COMP_THR]     = { -48, 0 },
    [BUS_DYN_COMP_RATIO]   = { 10, BUS_DYN_COMP_RATIO_INF },
    [BUS_DYN_COMP_KNEE]    = { 0, 12 },
    [BUS_DYN_COMP_MAKEUP]  = { 0, 24 },
    [BUS_DYN_COMP_MIX]     = { 0, 100 },
    [BUS_DYN_COMP_SC_SRC]  = { 0, FX_BUS_COUNT },
    [BUS_DYN_COMP_SC_FILT] = { -100, 100 },
};

/* rel_div: NOTE_DIV_1_2..NOTE_DIV_1_32D are contiguous ids. */
static const dyn_range_t k_env_range[BUS_DYN_ENV_FIELD_COUNT] = {
    [BUS_DYN_ENV_ATTACK]   = { 0, 500 },
    [BUS_DYN_ENV_HOLD]     = { 0, 500 },
    [BUS_DYN_ENV_RELEASE]  = { BUS_DYN_ENV_RELEASE_MIN_MS, BUS_DYN_ENV_RELEASE_MAX_MS },
    [BUS_DYN_ENV_REL_SYNC] = { 0, 1 },
    [BUS_DYN_ENV_REL_DIV]  = { NOTE_DIV_1_2, NOTE_DIV_1_32D },
};

static const dyn_range_t k_lim_range[BUS_DYN_LIM_FIELD_COUNT] = {
    [BUS_DYN_LIM_ON]        = { 0, 1 },
    [BUS_DYN_LIM_CEILING]   = { -120, 0 },
    [BUS_DYN_LIM_RELEASE]   = { 10, 1000 },
    [BUS_DYN_LIM_LOOKAHEAD] = { 0, 1 },
};

static int32_t clamp_range(const dyn_range_t *r, int32_t v)
{
    return v < r->lo ? r->lo : (v > r->hi ? r->hi : v);
}

static int32_t clamp_duck(bus_dyn_duck_field_t f, int32_t v)
{
    v = clamp_range(&k_duck_range[f], v);
    if (f == BUS_DYN_DUCK_MASK) v &= ~BUS_DYN_DUCK_NEVER_MASK;
    return v;
}

/* ── Snapshot <-> fields ─────────────────────────────────────────────────── */

void bus_dyn_defaults(bus_dyn_params_t *out)
{
    *out = (bus_dyn_params_t){
        .duck_on = 0,
        .duck_src = 0,
        .duck_depth_db = BUS_DYN_DEF_DUCK_DEPTH_DB,
        .duck_env = {
            .attack_x10ms = BUS_DYN_DEF_DUCK_ATTACK_X10MS,
            .hold_ms = BUS_DYN_DEF_DUCK_HOLD_MS,
            .release_ms = BUS_DYN_DEF_DUCK_RELEASE_MS,
            .rel_sync = 0,
            .rel_div = BUS_DYN_DEF_ENV_REL_DIV,
        },
        .duck_bus_mask = BUS_DYN_DEF_DUCK_BUS_MASK,
        .duck_vel = 0,
        .duck_mode = 0,
        .lim_on = 0,
        .lim_ceiling_x10db = BUS_DYN_DEF_LIM_CEILING_X10DB,
        .lim_release_ms = BUS_DYN_DEF_LIM_RELEASE_MS,
        .lim_lookahead = BUS_DYN_DEF_LIM_LOOKAHEAD,
    };
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++) {
        out->comp[b] = (bus_dyn_comp_t){
            .on = 0,
            .thr_db = BUS_DYN_DEF_COMP_THR_DB,
            .ratio_x10 = BUS_DYN_DEF_COMP_RATIO_X10,
            .knee_db = BUS_DYN_DEF_COMP_KNEE_DB,
            .env = {
                .attack_x10ms = BUS_DYN_DEF_COMP_ATTACK_X10MS,
                .hold_ms = BUS_DYN_DEF_COMP_HOLD_MS,
                .release_ms = BUS_DYN_DEF_COMP_RELEASE_MS,
                .rel_sync = 0,
                .rel_div = BUS_DYN_DEF_ENV_REL_DIV,
            },
            .makeup_db = 0,
            .mix_pct = BUS_DYN_DEF_COMP_MIX_PCT,
            .sc_src = 0,
            .sc_filt = 0,
        };
    }
}

/* The field arrays of every family, in field-enum order. */
typedef struct {
    int32_t duck[BUS_DYN_DUCK_FIELD_COUNT];
    int32_t comp[FX_BUS_COUNT][BUS_DYN_COMP_FIELD_COUNT];
    int32_t env[BUS_DYN_ENV_STAGES][BUS_DYN_ENV_FIELD_COUNT];
    int32_t lim[BUS_DYN_LIM_FIELD_COUNT];
} dyn_fields_t;

static void env_to_fields(const bus_dyn_env_t *e, int32_t f[BUS_DYN_ENV_FIELD_COUNT])
{
    f[BUS_DYN_ENV_ATTACK]   = e->attack_x10ms;
    f[BUS_DYN_ENV_HOLD]     = e->hold_ms;
    f[BUS_DYN_ENV_RELEASE]  = e->release_ms;
    f[BUS_DYN_ENV_REL_SYNC] = e->rel_sync;
    f[BUS_DYN_ENV_REL_DIV]  = e->rel_div;
}

static void fields_to_env(const int32_t f[BUS_DYN_ENV_FIELD_COUNT], bus_dyn_env_t *e)
{
    e->attack_x10ms = (uint16_t)f[BUS_DYN_ENV_ATTACK];
    e->hold_ms      = (uint16_t)f[BUS_DYN_ENV_HOLD];
    e->release_ms   = (uint16_t)f[BUS_DYN_ENV_RELEASE];
    e->rel_sync     = (uint8_t)f[BUS_DYN_ENV_REL_SYNC];
    e->rel_div      = (uint8_t)f[BUS_DYN_ENV_REL_DIV];
}

static void params_to_fields(const bus_dyn_params_t *p, dyn_fields_t *fl)
{
    int32_t *duck = fl->duck;
    duck[BUS_DYN_DUCK_ON]      = p->duck_on;
    duck[BUS_DYN_DUCK_SRC]     = p->duck_src;
    duck[BUS_DYN_DUCK_DEPTH]   = p->duck_depth_db;
    duck[BUS_DYN_DUCK_MASK]    = p->duck_bus_mask;
    duck[BUS_DYN_DUCK_VEL]     = p->duck_vel;
    duck[BUS_DYN_DUCK_MODE]    = p->duck_mode;
    env_to_fields(&p->duck_env, fl->env[BUS_DYN_ENV_DUCK]);
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++) {
        const bus_dyn_comp_t *c = &p->comp[b];
        int32_t *comp = fl->comp[b];
        comp[BUS_DYN_COMP_ON]      = c->on;
        comp[BUS_DYN_COMP_THR]     = c->thr_db;
        comp[BUS_DYN_COMP_RATIO]   = c->ratio_x10;
        comp[BUS_DYN_COMP_KNEE]    = c->knee_db;
        comp[BUS_DYN_COMP_MAKEUP]  = c->makeup_db;
        comp[BUS_DYN_COMP_MIX]     = c->mix_pct;
        comp[BUS_DYN_COMP_SC_SRC]  = c->sc_src;
        comp[BUS_DYN_COMP_SC_FILT] = c->sc_filt;
        env_to_fields(&c->env, fl->env[BUS_DYN_ENV_COMP(b)]);
    }
    int32_t *lim = fl->lim;
    lim[BUS_DYN_LIM_ON]        = p->lim_on;
    lim[BUS_DYN_LIM_CEILING]   = p->lim_ceiling_x10db;
    lim[BUS_DYN_LIM_RELEASE]   = p->lim_release_ms;
    lim[BUS_DYN_LIM_LOOKAHEAD] = p->lim_lookahead;
}

/* Inverse of params_to_fields; every value is already in its field's range. */
static void fields_to_params(const dyn_fields_t *fl, bus_dyn_params_t *p)
{
    const int32_t *duck = fl->duck;
    p->duck_on         = (uint8_t)duck[BUS_DYN_DUCK_ON];
    p->duck_src        = (uint8_t)duck[BUS_DYN_DUCK_SRC];
    p->duck_depth_db   = (uint8_t)duck[BUS_DYN_DUCK_DEPTH];
    p->duck_bus_mask   = (uint8_t)duck[BUS_DYN_DUCK_MASK];
    p->duck_vel        = (uint8_t)duck[BUS_DYN_DUCK_VEL];
    p->duck_mode       = (uint8_t)duck[BUS_DYN_DUCK_MODE];
    fields_to_env(fl->env[BUS_DYN_ENV_DUCK], &p->duck_env);
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++) {
        bus_dyn_comp_t *c = &p->comp[b];
        const int32_t *comp = fl->comp[b];
        c->on           = (uint8_t)comp[BUS_DYN_COMP_ON];
        c->thr_db       = (int8_t)comp[BUS_DYN_COMP_THR];
        c->ratio_x10    = (uint8_t)comp[BUS_DYN_COMP_RATIO];
        c->knee_db      = (uint8_t)comp[BUS_DYN_COMP_KNEE];
        c->makeup_db    = (uint8_t)comp[BUS_DYN_COMP_MAKEUP];
        c->mix_pct      = (uint8_t)comp[BUS_DYN_COMP_MIX];
        c->sc_src       = (uint8_t)comp[BUS_DYN_COMP_SC_SRC];
        c->sc_filt      = (int8_t)comp[BUS_DYN_COMP_SC_FILT];
        fields_to_env(fl->env[BUS_DYN_ENV_COMP(b)], &c->env);
    }
    const int32_t *lim = fl->lim;
    p->lim_on            = (uint8_t)lim[BUS_DYN_LIM_ON];
    p->lim_ceiling_x10db = (int8_t)lim[BUS_DYN_LIM_CEILING];
    p->lim_release_ms    = (uint16_t)lim[BUS_DYN_LIM_RELEASE];
    p->lim_lookahead     = (uint8_t)lim[BUS_DYN_LIM_LOOKAHEAD];
}

void bus_dyn_clamp_params(bus_dyn_params_t *p)
{
    dyn_fields_t fl;
    params_to_fields(p, &fl);
    for (int f = 0; f < BUS_DYN_DUCK_FIELD_COUNT; f++)
        fl.duck[f] = clamp_duck((bus_dyn_duck_field_t)f, fl.duck[f]);
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++)
        for (int f = 0; f < BUS_DYN_COMP_FIELD_COUNT; f++)
            fl.comp[b][f] = clamp_range(&k_comp_range[f], fl.comp[b][f]);
    for (uint8_t s = 0; s < BUS_DYN_ENV_STAGES; s++)
        for (int f = 0; f < BUS_DYN_ENV_FIELD_COUNT; f++)
            fl.env[s][f] = clamp_range(&k_env_range[f], fl.env[s][f]);
    for (int f = 0; f < BUS_DYN_LIM_FIELD_COUNT; f++)
        fl.lim[f] = clamp_range(&k_lim_range[f], fl.lim[f]);
    fields_to_params(&fl, p);
}

/* ── Trigger: the source synth's note output ─────────────────────────────── */

/* The synth whose note output is on; -1 for none. UI task. */
static int16_t s_key_synth = -1;

/* False if AMY could not allocate the note-output records at init: the duck
 * then has no trigger and the Dynamics page shows it (bus_dyn_duck_available).
 * UI task. */
static bool s_duck_avail = true;

/* Velocity on control output 0, pitch and gate parked on output 3:
 * iG1,3,3,0. */
static void key_output_on(uint8_t synth)
{
    float args[3] = { 3.0f, 3.0f, 0.0f };
    note_output_config(synth, NOTE_OUTPUT_CV_GATE, args, 3);
}

/* Move the note output to where duck_on and duck_src say it belongs; with
 * force, re-send it even where it already is. */
static void key_sync(bool force)
{
    int16_t want = -1;
    if (bus_dyn_rt_load(&g_bus_dyn_rt.duck[BUS_DYN_DUCK_ON]))
        want = (int16_t)(SEQ_DRUM_SYNTH_BASE + bus_dyn_rt_load(&g_bus_dyn_rt.duck[BUS_DYN_DUCK_SRC]));
    if (want == s_key_synth && !force) return;
    /* note_output_config rewrites the source synth's note-output record, which
     * note_output_handle_event reads on the render task under amy_queue_lock.
     * Hold the lock across the rewrite so a hit landing mid-update cannot read
     * num_held while note_output_all_off has it part-way to zero. */
    amy_grab_lock();
    if (s_key_synth >= 0 && s_key_synth != want)
        note_output_config((uint8_t)s_key_synth, NOTE_OUTPUT_OFF, NULL, 0);
    if (want >= 0) key_output_on((uint8_t)want);
    amy_release_lock();
    s_key_synth = want;
}

/* ── UI-task API ─────────────────────────────────────────────────────────── */

static void store(_Atomic int32_t *w, int32_t v)
{
    atomic_store_explicit(w, v, memory_order_relaxed);
}

/* The release in force of stage from its stored fields (bus_dyn.h). */
static int32_t env_release_in_force(uint8_t stage)
{
    _Atomic int32_t *w = g_bus_dyn_rt.env[stage];
    if (!bus_dyn_rt_load(&w[BUS_DYN_ENV_REL_SYNC])) return bus_dyn_rt_load(&w[BUS_DYN_ENV_RELEASE]);
    uint16_t bpm = sequencer_core_get_bpm();
    float ms = bpm > 0 ? note_div_ms((note_div_t)bus_dyn_rt_load(&w[BUS_DYN_ENV_REL_DIV]), (float)bpm)
                       : (float)BUS_DYN_ENV_RELEASE_MAX_MS;
    if (ms < (float)BUS_DYN_ENV_RELEASE_MIN_MS) ms = (float)BUS_DYN_ENV_RELEASE_MIN_MS;
    if (ms > (float)BUS_DYN_ENV_RELEASE_MAX_MS) ms = (float)BUS_DYN_ENV_RELEASE_MAX_MS;
    return (int32_t)(ms + 0.5f);
}

static void publish_release(uint8_t stage)
{
    store(&g_bus_dyn_rt.env[stage][BUS_DYN_ENV_REL_IN_FORCE], env_release_in_force(stage));
}

static void store_fields(const bus_dyn_params_t *p)
{
    bus_dyn_params_t c = *p;
    dyn_fields_t fl;
    bus_dyn_clamp_params(&c);
    params_to_fields(&c, &fl);
    for (int f = 0; f < BUS_DYN_DUCK_FIELD_COUNT; f++) store(&g_bus_dyn_rt.duck[f], fl.duck[f]);
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++)
        for (int f = 0; f < BUS_DYN_COMP_FIELD_COUNT; f++) store(&g_bus_dyn_rt.comp[b][f], fl.comp[b][f]);
    for (uint8_t s = 0; s < BUS_DYN_ENV_STAGES; s++) {
        for (int f = 0; f < BUS_DYN_ENV_FIELD_COUNT; f++) store(&g_bus_dyn_rt.env[s][f], fl.env[s][f]);
        publish_release(s);
    }
    for (int f = 0; f < BUS_DYN_LIM_FIELD_COUNT; f++) store(&g_bus_dyn_rt.lim[f], fl.lim[f]);
}

void bus_dyn_init(void)
{
    bus_dyn_params_t p;
    bus_dyn_defaults(&p);
    store_fields(&p);
    /* Allocate every drum synth's note-output record now. AMY allocates its
     * table and the record on the first configure of a synth; doing it here,
     * under the lock, keeps the later configures (which only rewrite fields)
     * off the allocator while the render task may be reading. If the table
     * fails to allocate the duck has no trigger: mark it unavailable so the
     * page shows it instead of claiming ON. */
    amy_grab_lock();
    for (uint8_t t = 0; t < SEQ_TRACKS; t++) {
        uint8_t s = (uint8_t)(SEQ_DRUM_SYNTH_BASE + t);
        key_output_on(s);
        if (t == 0) s_duck_avail = note_output_mode_for(s) == NOTE_OUTPUT_CV_GATE;
        note_output_config(s, NOTE_OUTPUT_OFF, NULL, 0);
    }
    amy_release_lock();
    s_key_synth = -1;
    bus_dyn_lim_init();
    store(&g_bus_dyn_rt.split_ok, fx_group_is_split(FX_GROUP_DRUMS) ? 1 : 0);
}

int32_t bus_dyn_get_duck(bus_dyn_duck_field_t f)
{
    if ((unsigned)f >= BUS_DYN_DUCK_FIELD_COUNT) return 0;
    return bus_dyn_rt_load(&g_bus_dyn_rt.duck[f]);
}

bool bus_dyn_set_duck(bus_dyn_duck_field_t f, int32_t v)
{
    if ((unsigned)f >= BUS_DYN_DUCK_FIELD_COUNT) return false;
    v = clamp_duck(f, v);
    if (v == bus_dyn_rt_load(&g_bus_dyn_rt.duck[f])) return false;
    store(&g_bus_dyn_rt.duck[f], v);
    if (f == BUS_DYN_DUCK_ON || f == BUS_DYN_DUCK_SRC) key_sync(false);
    return true;
}

int32_t bus_dyn_get_comp(uint8_t bus, bus_dyn_comp_field_t f)
{
    if (bus >= FX_BUS_COUNT || (unsigned)f >= BUS_DYN_COMP_FIELD_COUNT) return 0;
    return bus_dyn_rt_load(&g_bus_dyn_rt.comp[bus][f]);
}

bool bus_dyn_set_comp(uint8_t bus, bus_dyn_comp_field_t f, int32_t v)
{
    if (bus >= FX_BUS_COUNT || (unsigned)f >= BUS_DYN_COMP_FIELD_COUNT) return false;
    v = clamp_range(&k_comp_range[f], v);
    if (v == bus_dyn_rt_load(&g_bus_dyn_rt.comp[bus][f])) return false;
    store(&g_bus_dyn_rt.comp[bus][f], v);
    return true;
}

int32_t bus_dyn_get_env(uint8_t stage, bus_dyn_env_field_t f)
{
    if (stage >= BUS_DYN_ENV_STAGES || (unsigned)f >= BUS_DYN_ENV_FIELD_COUNT) return 0;
    return bus_dyn_rt_load(&g_bus_dyn_rt.env[stage][f]);
}

bool bus_dyn_set_env(uint8_t stage, bus_dyn_env_field_t f, int32_t v)
{
    if (stage >= BUS_DYN_ENV_STAGES || (unsigned)f >= BUS_DYN_ENV_FIELD_COUNT) return false;
    v = clamp_range(&k_env_range[f], v);
    if (v == bus_dyn_rt_load(&g_bus_dyn_rt.env[stage][f])) return false;
    store(&g_bus_dyn_rt.env[stage][f], v);
    if (f == BUS_DYN_ENV_RELEASE || f == BUS_DYN_ENV_REL_SYNC || f == BUS_DYN_ENV_REL_DIV)
        publish_release(stage);
    return true;
}

int32_t bus_dyn_env_release_ms(uint8_t stage)
{
    if (stage >= BUS_DYN_ENV_STAGES) return 0;
    return bus_dyn_rt_load(&g_bus_dyn_rt.env[stage][BUS_DYN_ENV_REL_IN_FORCE]);
}

void bus_dyn_on_tempo_change(void)
{
    for (uint8_t s = 0; s < BUS_DYN_ENV_STAGES; s++)
        if (bus_dyn_rt_load(&g_bus_dyn_rt.env[s][BUS_DYN_ENV_REL_SYNC])) publish_release(s);
}

int32_t bus_dyn_get_lim(bus_dyn_lim_field_t f)
{
    if ((unsigned)f >= BUS_DYN_LIM_FIELD_COUNT) return 0;
    return bus_dyn_rt_load(&g_bus_dyn_rt.lim[f]);
}

bool bus_dyn_set_lim(bus_dyn_lim_field_t f, int32_t v)
{
    if ((unsigned)f >= BUS_DYN_LIM_FIELD_COUNT) return false;
    v = clamp_range(&k_lim_range[f], v);
    if (v == bus_dyn_rt_load(&g_bus_dyn_rt.lim[f])) return false;
    store(&g_bus_dyn_rt.lim[f], v);
    return true;
}

void bus_dyn_get_params(bus_dyn_params_t *out)
{
    dyn_fields_t fl;
    for (int f = 0; f < BUS_DYN_DUCK_FIELD_COUNT; f++) fl.duck[f] = bus_dyn_rt_load(&g_bus_dyn_rt.duck[f]);
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++)
        for (int f = 0; f < BUS_DYN_COMP_FIELD_COUNT; f++)
            fl.comp[b][f] = bus_dyn_rt_load(&g_bus_dyn_rt.comp[b][f]);
    for (uint8_t s = 0; s < BUS_DYN_ENV_STAGES; s++)
        for (int f = 0; f < BUS_DYN_ENV_FIELD_COUNT; f++)
            fl.env[s][f] = bus_dyn_rt_load(&g_bus_dyn_rt.env[s][f]);
    for (int f = 0; f < BUS_DYN_LIM_FIELD_COUNT; f++) fl.lim[f] = bus_dyn_rt_load(&g_bus_dyn_rt.lim[f]);
    fields_to_params(&fl, out);
}

void bus_dyn_apply_params(const bus_dyn_params_t *p)
{
    store_fields(p);
    key_sync(true);
}

bool bus_dyn_duck_available(void)
{
    return s_duck_avail;
}

bool bus_dyn_duck_needs_split(void)
{
    return bus_dyn_rt_load(&g_bus_dyn_rt.duck[BUS_DYN_DUCK_ON]) &&
           !fx_group_is_split(FX_GROUP_DRUMS);
}

void bus_dyn_service(void)
{
    int32_t s = fx_group_is_split(FX_GROUP_DRUMS) ? 1 : 0;
    if (s != bus_dyn_rt_load(&g_bus_dyn_rt.split_ok)) store(&g_bus_dyn_rt.split_ok, s);
}

/* ── Render side ─────────────────────────────────────────────────────────── */

void bus_dyn_cv_hook(uint8_t channel, float volts)
{
    if (channel != 0 || !(volts > 0.0f)) return;
    int32_t v = (int32_t)(volts * (127.0f / 5.0f) + 0.5f);
    v = v < 1 ? 1 : (v > 127 ? 127 : v);
    atomic_store_explicit(&s_key, 0x100u | (uint32_t)v, memory_order_relaxed);
}

/* This block's bus blocks as the hook saw them, and whether this block has
 * been dispatched. Render task only. */
static SAMPLE *s_bufs[FX_BUS_COUNT];
static bool s_dispatched;

void bus_dyn_bus_hook(uint16_t bus, SAMPLE *buf, uint16_t len)
{
    /* AMY walks the buses from 0 upward, so bus 0 opens every block. */
    if (bus == 0) s_dispatched = false;
    if (s_dispatched || bus >= FX_BUS_COUNT || len != BUS_DYN_BS) {
        /* A bus beyond the one dispatched (a hook that loads a patch can raise
         * highest_bus during a walk) or outside the tables: capture only. */
        clip_bounce_bus_hook(bus, buf, len);
        return;
    }
    s_bufs[bus] = buf;
    if (bus != amy_global.highest_bus) return;
    s_dispatched = true;

    bus_dyn_block_t blk;
    blk.nb = (uint8_t)(bus + 1);
    for (uint8_t b = 0; b < blk.nb; b++) blk.buf[b] = s_bufs[b];
    uint32_t key = atomic_exchange_explicit(&s_key, 0, memory_order_relaxed);

    bus_dyn_comp_detect(&blk);
    bus_dyn_duck_apply(&blk, key);
    bus_dyn_comp_apply(&blk);
    for (uint8_t b = 0; b < blk.nb; b++) clip_bounce_bus_hook(b, blk.buf[b], len);
    bus_dyn_lim_apply(&blk);
}

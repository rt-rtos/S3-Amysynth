#include "bus_dyn_internal.h"
#include "amy_helpers.h"
#include "synth_slots.h"
#include "custompatches/clip_bounce.h"
#include "sequencer_core.h"

dyn_ui_to_render_t g_dyn_ui_to_render;

static _Atomic uint32_t s_pending_hit = DYN_HIT_NONE;

#define COMP_THR_MIN_DB       (-48)
#define COMP_KNEE_MAX_DB      12
#define COMP_MAKEUP_MAX_DB    24
#define COMP_MIX_MAX_PCT      100
#define ENV_ATTACK_MAX_X10MS  500
#define ENV_HOLD_MAX_MS       500
#define LIM_CEILING_MIN_X10DB (-120)
#define LIM_RELEASE_MIN_MS    10
#define LIM_RELEASE_MAX_MS    1000

typedef struct { int16_t min, max; } dyn_range_t;

static const dyn_range_t k_duck_ranges[BUS_DYN_DUCK_FIELD_COUNT] = {
    [BUS_DYN_DUCK_ON]               = { 0, 1 },
    [BUS_DYN_DUCK_SRC]              = { 0, SEQ_MAX_TRACKS - 1 },
    [BUS_DYN_DUCK_DEPTH_DB]         = { 0, BUS_DYN_DUCK_DEPTH_MAX_DB },
    [BUS_DYN_DUCK_MASK]             = { 0, (1 << FX_BUS_COUNT) - 1 },
    [BUS_DYN_DUCK_FOLLOWS_VELOCITY] = { 0, 1 },
    [BUS_DYN_DUCK_MODE]             = { BUS_DYN_DUCK_MODE_DUCK, BUS_DYN_DUCK_MODE_GATE },
};

static const dyn_range_t k_comp_ranges[BUS_DYN_COMP_FIELD_COUNT] = {
    [BUS_DYN_COMP_ON]               = { 0, 1 },
    [BUS_DYN_COMP_THR_DB]           = { COMP_THR_MIN_DB, 0 },
    [BUS_DYN_COMP_RATIO_X10]        = { DYN_RATIO_ONE_X10, BUS_DYN_COMP_RATIO_INF_X10 },
    [BUS_DYN_COMP_KNEE_DB]          = { 0, COMP_KNEE_MAX_DB },
    [BUS_DYN_COMP_MAKEUP_DB]        = { 0, COMP_MAKEUP_MAX_DB },
    [BUS_DYN_COMP_MIX_PCT]          = { 0, COMP_MIX_MAX_PCT },
    [BUS_DYN_COMP_SIDECHAIN_SRC]    = { BUS_DYN_COMP_SIDECHAIN_SRC_SELF,
                                        BUS_DYN_COMP_SIDECHAIN_SRC_BUS0 + FX_BUS_COUNT - 1 },
    [BUS_DYN_COMP_SIDECHAIN_FILTER] = { -DYN_COMP_SIDECHAIN_FILTER_MAX, DYN_COMP_SIDECHAIN_FILTER_MAX },
};

static const dyn_range_t k_env_ranges[BUS_DYN_ENV_FIELD_COUNT] = {
    [BUS_DYN_ENV_ATTACK_X10MS] = { 0, ENV_ATTACK_MAX_X10MS },
    [BUS_DYN_ENV_HOLD_MS]      = { 0, ENV_HOLD_MAX_MS },
    [BUS_DYN_ENV_RELEASE_MS]   = { BUS_DYN_ENV_RELEASE_MIN_MS, BUS_DYN_ENV_RELEASE_MAX_MS },
    [BUS_DYN_ENV_REL_SYNC]     = { 0, 1 },
    [BUS_DYN_ENV_REL_DIV]      = { NOTE_DIV_1_2, NOTE_DIV_1_32D },
};

static const dyn_range_t k_lim_ranges[BUS_DYN_LIM_FIELD_COUNT] = {
    [BUS_DYN_LIM_ON]            = { 0, 1 },
    [BUS_DYN_LIM_CEILING_X10DB] = { LIM_CEILING_MIN_X10DB, 0 },
    [BUS_DYN_LIM_RELEASE_MS]    = { LIM_RELEASE_MIN_MS, LIM_RELEASE_MAX_MS },
    [BUS_DYN_LIM_LOOKAHEAD]     = { 0, 1 },
};

static int32_t clamp_to(const dyn_range_t *range, int32_t v)
{
    return v < range->min ? range->min : (v > range->max ? range->max : v);
}

static int32_t clamp_duck(bus_dyn_duck_field_t f, int32_t v)
{
    v = clamp_to(&k_duck_ranges[f], v);
    if (f == BUS_DYN_DUCK_MASK) v &= ~DYN_DRUMS_BUS_MASK;
    return v;
}

_Static_assert(BUS_DYN_DEF_DUCK_BUS_MASK == ((1 << FX_BUS_MAIN) | (1 << FX_BUS_DRONES)),
               "ducks the main and the drones bus");

void bus_dyn_file_defaults(bus_dyn_params_t *out)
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
        .duck_follows_velocity = 0,
        .duck_mode = BUS_DYN_DUCK_MODE_DUCK,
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
            .sidechain_src = BUS_DYN_COMP_SIDECHAIN_SRC_SELF,
            .sidechain_filter = 0,
        };
    }
}

typedef struct {
    int32_t duck[BUS_DYN_DUCK_FIELD_COUNT];
    int32_t comp[FX_BUS_COUNT][BUS_DYN_COMP_FIELD_COUNT];
    int32_t env[BUS_DYN_ENV_OWNER_COUNT][BUS_DYN_ENV_FIELD_COUNT];
    int32_t lim[BUS_DYN_LIM_FIELD_COUNT];
} dyn_fields_t;

static void env_to_fields(const bus_dyn_env_t *e, int32_t f[BUS_DYN_ENV_FIELD_COUNT])
{
    f[BUS_DYN_ENV_ATTACK_X10MS] = e->attack_x10ms;
    f[BUS_DYN_ENV_HOLD_MS]      = e->hold_ms;
    f[BUS_DYN_ENV_RELEASE_MS]   = e->release_ms;
    f[BUS_DYN_ENV_REL_SYNC]     = e->rel_sync;
    f[BUS_DYN_ENV_REL_DIV]      = e->rel_div;
}

static void fields_to_env(const int32_t f[BUS_DYN_ENV_FIELD_COUNT], bus_dyn_env_t *e)
{
    e->attack_x10ms = (uint16_t)f[BUS_DYN_ENV_ATTACK_X10MS];
    e->hold_ms      = (uint16_t)f[BUS_DYN_ENV_HOLD_MS];
    e->release_ms   = (uint16_t)f[BUS_DYN_ENV_RELEASE_MS];
    e->rel_sync     = (uint8_t)f[BUS_DYN_ENV_REL_SYNC];
    e->rel_div      = (uint8_t)f[BUS_DYN_ENV_REL_DIV];
}

static void params_to_fields(const bus_dyn_params_t *p, dyn_fields_t *fields)
{
    int32_t *duck = fields->duck;
    duck[BUS_DYN_DUCK_ON]               = p->duck_on;
    duck[BUS_DYN_DUCK_SRC]              = p->duck_src;
    duck[BUS_DYN_DUCK_DEPTH_DB]         = p->duck_depth_db;
    duck[BUS_DYN_DUCK_MASK]             = p->duck_bus_mask;
    duck[BUS_DYN_DUCK_FOLLOWS_VELOCITY] = p->duck_follows_velocity;
    duck[BUS_DYN_DUCK_MODE]             = p->duck_mode;
    env_to_fields(&p->duck_env, fields->env[BUS_DYN_ENV_DUCK]);
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++) {
        const bus_dyn_comp_t *c = &p->comp[b];
        int32_t *comp = fields->comp[b];
        comp[BUS_DYN_COMP_ON]               = c->on;
        comp[BUS_DYN_COMP_THR_DB]           = c->thr_db;
        comp[BUS_DYN_COMP_RATIO_X10]        = c->ratio_x10;
        comp[BUS_DYN_COMP_KNEE_DB]          = c->knee_db;
        comp[BUS_DYN_COMP_MAKEUP_DB]        = c->makeup_db;
        comp[BUS_DYN_COMP_MIX_PCT]          = c->mix_pct;
        comp[BUS_DYN_COMP_SIDECHAIN_SRC]    = c->sidechain_src;
        comp[BUS_DYN_COMP_SIDECHAIN_FILTER] = c->sidechain_filter;
        env_to_fields(&c->env, fields->env[BUS_DYN_ENV_COMP(b)]);
    }
    int32_t *lim = fields->lim;
    lim[BUS_DYN_LIM_ON]            = p->lim_on;
    lim[BUS_DYN_LIM_CEILING_X10DB] = p->lim_ceiling_x10db;
    lim[BUS_DYN_LIM_RELEASE_MS]    = p->lim_release_ms;
    lim[BUS_DYN_LIM_LOOKAHEAD]     = p->lim_lookahead;
}

static void fields_to_params(const dyn_fields_t *fields, bus_dyn_params_t *p)
{
    const int32_t *duck = fields->duck;
    p->duck_on               = (uint8_t)duck[BUS_DYN_DUCK_ON];
    p->duck_src              = (uint8_t)duck[BUS_DYN_DUCK_SRC];
    p->duck_depth_db         = (uint8_t)duck[BUS_DYN_DUCK_DEPTH_DB];
    p->duck_bus_mask         = (uint8_t)duck[BUS_DYN_DUCK_MASK];
    p->duck_follows_velocity = (uint8_t)duck[BUS_DYN_DUCK_FOLLOWS_VELOCITY];
    p->duck_mode             = (uint8_t)duck[BUS_DYN_DUCK_MODE];
    fields_to_env(fields->env[BUS_DYN_ENV_DUCK], &p->duck_env);
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++) {
        bus_dyn_comp_t *c = &p->comp[b];
        const int32_t *comp = fields->comp[b];
        c->on               = (uint8_t)comp[BUS_DYN_COMP_ON];
        c->thr_db           = (int8_t)comp[BUS_DYN_COMP_THR_DB];
        c->ratio_x10        = (uint8_t)comp[BUS_DYN_COMP_RATIO_X10];
        c->knee_db          = (uint8_t)comp[BUS_DYN_COMP_KNEE_DB];
        c->makeup_db        = (uint8_t)comp[BUS_DYN_COMP_MAKEUP_DB];
        c->mix_pct          = (uint8_t)comp[BUS_DYN_COMP_MIX_PCT];
        c->sidechain_src    = (uint8_t)comp[BUS_DYN_COMP_SIDECHAIN_SRC];
        c->sidechain_filter = (int8_t)comp[BUS_DYN_COMP_SIDECHAIN_FILTER];
        fields_to_env(fields->env[BUS_DYN_ENV_COMP(b)], &c->env);
    }
    const int32_t *lim = fields->lim;
    p->lim_on            = (uint8_t)lim[BUS_DYN_LIM_ON];
    p->lim_ceiling_x10db = (int8_t)lim[BUS_DYN_LIM_CEILING_X10DB];
    p->lim_release_ms    = (uint16_t)lim[BUS_DYN_LIM_RELEASE_MS];
    p->lim_lookahead     = (uint8_t)lim[BUS_DYN_LIM_LOOKAHEAD];
}

void bus_dyn_clamp_params(bus_dyn_params_t *p)
{
    dyn_fields_t fields;
    params_to_fields(p, &fields);
    for (int f = 0; f < BUS_DYN_DUCK_FIELD_COUNT; f++)
        fields.duck[f] = clamp_duck((bus_dyn_duck_field_t)f, fields.duck[f]);
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++)
        for (int f = 0; f < BUS_DYN_COMP_FIELD_COUNT; f++)
            fields.comp[b][f] = clamp_to(&k_comp_ranges[f], fields.comp[b][f]);
    for (uint8_t env_owner = 0; env_owner < BUS_DYN_ENV_OWNER_COUNT; env_owner++)
        for (int f = 0; f < BUS_DYN_ENV_FIELD_COUNT; f++)
            fields.env[env_owner][f] = clamp_to(&k_env_ranges[f], fields.env[env_owner][f]);
    for (int f = 0; f < BUS_DYN_LIM_FIELD_COUNT; f++)
        fields.lim[f] = clamp_to(&k_lim_ranges[f], fields.lim[f]);
    fields_to_params(&fields, p);
}

static void store(_Atomic int32_t *shared, int32_t v)
{
    atomic_store_explicit(shared, v, memory_order_relaxed);
}

static bool store_if_changed(_Atomic int32_t *shared, int32_t v)
{
    if (v == dyn_load(shared)) return false;
    store(shared, v);
    return true;
}

static void store_all(_Atomic int32_t *shared, const int32_t *fields, int count)
{
    for (int f = 0; f < count; f++) store(&shared[f], fields[f]);
}

static void load_all(int32_t *fields, _Atomic int32_t *shared, int count)
{
    for (int f = 0; f < count; f++) fields[f] = dyn_load(&shared[f]);
}

#define HIT_VELOCITY_CV_CHANNEL 0
#define IGNORED_CV_CHANNEL      3
#define AMY_DEFAULT_GATE_VOLTS  5.0f
#define NO_SYNTH                (-1)
#define ALLOCATION_PROBE_TRACK  0

_Static_assert(IGNORED_CV_CHANNEL < AMY_MAX_CV_OUT, "AMY prints an error for a channel it lacks");

static int16_t s_synth_reporting_hits = NO_SYNTH;
static bool    s_probed_note_output_allocated = true;

static void start_reporting_hits_of(uint8_t synth)
{
    enum { PITCH_CV_ARG, GATE_CV_ARG, VELOCITY_CV_ARG, CV_ARG_COUNT };
    float args[CV_ARG_COUNT] = {
        [PITCH_CV_ARG] = IGNORED_CV_CHANNEL,
        [GATE_CV_ARG] = IGNORED_CV_CHANNEL,
        [VELOCITY_CV_ARG] = HIT_VELOCITY_CV_CHANNEL,
    };
    note_output_config(synth, NOTE_OUTPUT_CV_GATE, args, CV_ARG_COUNT);
}

static void stop_reporting_hits_of(uint8_t synth)
{
    note_output_config(synth, NOTE_OUTPUT_OFF, NULL, 0);
}

static int16_t wanted_synth_reporting_hits(void)
{
    if (!dyn_load(&g_dyn_ui_to_render.duck[BUS_DYN_DUCK_ON])) return NO_SYNTH;
    return (int16_t)(SEQ_DRUM_SYNTH_BASE + dyn_load(&g_dyn_ui_to_render.duck[BUS_DYN_DUCK_SRC]));
}

static void report_hits_of_duck_source(void)
{
    int16_t wanted = wanted_synth_reporting_hits();
    amy_grab_lock();
    if (s_synth_reporting_hits != NO_SYNTH && s_synth_reporting_hits != wanted)
        stop_reporting_hits_of((uint8_t)s_synth_reporting_hits);
    if (wanted != NO_SYNTH) start_reporting_hits_of((uint8_t)wanted);
    amy_release_lock();
    s_synth_reporting_hits = wanted;
}

static void allocate_note_outputs(void)
{
    amy_grab_lock();
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
        uint8_t synth = (uint8_t)(SEQ_DRUM_SYNTH_BASE + track);
        start_reporting_hits_of(synth);
        if (track == ALLOCATION_PROBE_TRACK)
            s_probed_note_output_allocated = note_output_mode_for(synth) == NOTE_OUTPUT_CV_GATE;
        stop_reporting_hits_of(synth);
    }
    amy_release_lock();
    s_synth_reporting_hits = NO_SYNTH;
}

static float clampf(float v, float min, float max)
{
    if (v < min) v = min;
    if (v > max) v = max;
    return v;
}

static int32_t release_in_force_ms(uint8_t env_owner)
{
    _Atomic int32_t *fields = g_dyn_ui_to_render.env[env_owner];
    if (!dyn_load(&fields[BUS_DYN_ENV_REL_SYNC])) return dyn_load(&fields[BUS_DYN_ENV_RELEASE_MS]);
    uint16_t bpm = sequencer_core_get_bpm();
    if (bpm == 0) return BUS_DYN_ENV_RELEASE_MAX_MS;
    float ms = note_div_ms((note_div_t)dyn_load(&fields[BUS_DYN_ENV_REL_DIV]), (float)bpm);
    return (int32_t)(clampf(ms, BUS_DYN_ENV_RELEASE_MIN_MS, BUS_DYN_ENV_RELEASE_MAX_MS) + 0.5f);
}

static void publish_release_in_force(uint8_t env_owner)
{
    store(&g_dyn_ui_to_render.env[env_owner][DYN_ENV_RELEASE_IN_FORCE_MS], release_in_force_ms(env_owner));
}

static void store_params(const bus_dyn_params_t *p)
{
    bus_dyn_params_t clamped = *p;
    dyn_fields_t fields;
    bus_dyn_clamp_params(&clamped);
    params_to_fields(&clamped, &fields);
    store_all(g_dyn_ui_to_render.duck, fields.duck, BUS_DYN_DUCK_FIELD_COUNT);
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++)
        store_all(g_dyn_ui_to_render.comp[b], fields.comp[b], BUS_DYN_COMP_FIELD_COUNT);
    for (uint8_t env_owner = 0; env_owner < BUS_DYN_ENV_OWNER_COUNT; env_owner++) {
        store_all(g_dyn_ui_to_render.env[env_owner], fields.env[env_owner], BUS_DYN_ENV_FIELD_COUNT);
        publish_release_in_force(env_owner);
    }
    store_all(g_dyn_ui_to_render.lim, fields.lim, BUS_DYN_LIM_FIELD_COUNT);
}

void bus_dyn_init(void)
{
    configASSERT(!amy_helpers_ingest_started());
    bus_dyn_params_t defaults;
    bus_dyn_file_defaults(&defaults);
    store_params(&defaults);
    allocate_note_outputs();
    dyn_limiter_alloc();
    bus_dyn_publish_drums_split();
}

int32_t bus_dyn_get_duck(bus_dyn_duck_field_t f)
{
    if ((unsigned)f >= BUS_DYN_DUCK_FIELD_COUNT) return 0;
    return dyn_load(&g_dyn_ui_to_render.duck[f]);
}

bool bus_dyn_set_duck(bus_dyn_duck_field_t f, int32_t v)
{
    if ((unsigned)f >= BUS_DYN_DUCK_FIELD_COUNT) return false;
    if (!store_if_changed(&g_dyn_ui_to_render.duck[f], clamp_duck(f, v))) return false;
    bool selects_duck_source = f == BUS_DYN_DUCK_ON || f == BUS_DYN_DUCK_SRC;
    if (selects_duck_source && wanted_synth_reporting_hits() != s_synth_reporting_hits)
        report_hits_of_duck_source();
    return true;
}

int32_t bus_dyn_get_comp(uint8_t bus, bus_dyn_comp_field_t f)
{
    if (bus >= FX_BUS_COUNT || (unsigned)f >= BUS_DYN_COMP_FIELD_COUNT) return 0;
    return dyn_load(&g_dyn_ui_to_render.comp[bus][f]);
}

bool bus_dyn_set_comp(uint8_t bus, bus_dyn_comp_field_t f, int32_t v)
{
    if (bus >= FX_BUS_COUNT || (unsigned)f >= BUS_DYN_COMP_FIELD_COUNT) return false;
    return store_if_changed(&g_dyn_ui_to_render.comp[bus][f], clamp_to(&k_comp_ranges[f], v));
}

int32_t bus_dyn_get_env(uint8_t env_owner, bus_dyn_env_field_t f)
{
    if (env_owner >= BUS_DYN_ENV_OWNER_COUNT || (unsigned)f >= BUS_DYN_ENV_FIELD_COUNT) return 0;
    return dyn_load(&g_dyn_ui_to_render.env[env_owner][f]);
}

bool bus_dyn_set_env(uint8_t env_owner, bus_dyn_env_field_t f, int32_t v)
{
    if (env_owner >= BUS_DYN_ENV_OWNER_COUNT || (unsigned)f >= BUS_DYN_ENV_FIELD_COUNT) return false;
    if (!store_if_changed(&g_dyn_ui_to_render.env[env_owner][f], clamp_to(&k_env_ranges[f], v)))
        return false;
    if (f == BUS_DYN_ENV_RELEASE_MS || f == BUS_DYN_ENV_REL_SYNC || f == BUS_DYN_ENV_REL_DIV)
        publish_release_in_force(env_owner);
    return true;
}

int32_t bus_dyn_env_release_in_force_ms(uint8_t env_owner)
{
    if (env_owner >= BUS_DYN_ENV_OWNER_COUNT) return 0;
    return dyn_load(&g_dyn_ui_to_render.env[env_owner][DYN_ENV_RELEASE_IN_FORCE_MS]);
}

void bus_dyn_on_tempo_change(void)
{
    for (uint8_t env_owner = 0; env_owner < BUS_DYN_ENV_OWNER_COUNT; env_owner++)
        if (dyn_load(&g_dyn_ui_to_render.env[env_owner][BUS_DYN_ENV_REL_SYNC]))
            publish_release_in_force(env_owner);
}

int32_t bus_dyn_get_lim(bus_dyn_lim_field_t f)
{
    if ((unsigned)f >= BUS_DYN_LIM_FIELD_COUNT) return 0;
    return dyn_load(&g_dyn_ui_to_render.lim[f]);
}

bool bus_dyn_set_lim(bus_dyn_lim_field_t f, int32_t v)
{
    if ((unsigned)f >= BUS_DYN_LIM_FIELD_COUNT) return false;
    return store_if_changed(&g_dyn_ui_to_render.lim[f], clamp_to(&k_lim_ranges[f], v));
}

void bus_dyn_get_params(bus_dyn_params_t *out)
{
    dyn_fields_t fields;
    load_all(fields.duck, g_dyn_ui_to_render.duck, BUS_DYN_DUCK_FIELD_COUNT);
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++)
        load_all(fields.comp[b], g_dyn_ui_to_render.comp[b], BUS_DYN_COMP_FIELD_COUNT);
    for (uint8_t env_owner = 0; env_owner < BUS_DYN_ENV_OWNER_COUNT; env_owner++)
        load_all(fields.env[env_owner], g_dyn_ui_to_render.env[env_owner], BUS_DYN_ENV_FIELD_COUNT);
    load_all(fields.lim, g_dyn_ui_to_render.lim, BUS_DYN_LIM_FIELD_COUNT);
    fields_to_params(&fields, out);
}

void bus_dyn_apply_params(const bus_dyn_params_t *p)
{
    store_params(p);
    report_hits_of_duck_source();
}

bool bus_dyn_duck_hit_signal_available(void)
{
    return s_probed_note_output_allocated;
}

bool bus_dyn_duck_lacks_drums_bus(void)
{
    return dyn_load(&g_dyn_ui_to_render.duck[BUS_DYN_DUCK_ON]) &&
           !fx_group_is_split(FX_GROUP_DRUMS);
}

void bus_dyn_publish_drums_split(void)
{
    store_if_changed(&g_dyn_ui_to_render.drums_split, fx_group_is_split(FX_GROUP_DRUMS));
}

void bus_dyn_hit_velocity_cv_hook(uint8_t channel, float volts)
{
    if (channel != HIT_VELOCITY_CV_CHANNEL || !(volts > 0.0f)) return;
    int32_t velocity = (int32_t)(volts * (DYN_VELOCITY_MAX / AMY_DEFAULT_GATE_VOLTS) + 0.5f);
    velocity = velocity < 1 ? 1 : (velocity > DYN_VELOCITY_MAX ? DYN_VELOCITY_MAX : velocity);
    atomic_store_explicit(&s_pending_hit, DYN_HIT_FLAG | (uint32_t)velocity, memory_order_relaxed);
}

static SAMPLE *s_collected_buses[FX_BUS_COUNT];
static bool    s_block_already_processed;

static void record_clip_bounce_before_limiter(const dyn_block_t *block)
{
    for (uint8_t b = 0; b < block->bus_count; b++) clip_bounce_bus_hook(b, block->bus[b], AMY_BLOCK_SIZE);
}

static void process_collected_block(uint8_t bus_count)
{
    dyn_block_t block;
    block.bus_count = bus_count;
    for (uint8_t b = 0; b < block.bus_count; b++) block.bus[b] = s_collected_buses[b];
    uint32_t hit = atomic_exchange_explicit(&s_pending_hit, DYN_HIT_NONE, memory_order_relaxed);

    dyn_comp_measure_keys_before_gains(&block);
    dyn_duck_apply(&block, hit);
    dyn_comp_apply(&block);
    record_clip_bounce_before_limiter(&block);
    dyn_limiter_apply(&block);
}

static bool bus_was_added_while_rendering(void)
{
    return s_block_already_processed;
}

static void bounce_without_dynamics(uint16_t bus, SAMPLE *buf, uint16_t len)
{
    clip_bounce_bus_hook(bus, buf, len);
}

void bus_dyn_bus_hook(uint16_t bus, SAMPLE *buf, uint16_t len)
{
    bool first_of_block = bus == 0;
    if (first_of_block) s_block_already_processed = false;
    if (bus_was_added_while_rendering() || bus >= FX_BUS_COUNT || len != AMY_BLOCK_SIZE) {
        bounce_without_dynamics(bus, buf, len);
        return;
    }
    s_collected_buses[bus] = buf;
    bool last_of_block = bus == amy_global.highest_bus;
    if (!last_of_block) return;
    s_block_already_processed = true;
    process_collected_block((uint8_t)(bus + 1));
}

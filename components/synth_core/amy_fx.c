/* amy_fx.c - cached state for AMY's effect buses (EQ, echo, chorus, reverb,
 * distortion) plus the master output volume and the per-bus trims. Kept out of
 * synth_ui.c so the sequencer/arp/drone cores can call synth_ui_fx_reassert()
 * without depending on the UI headers (u8g2, display_*).
 *
 * One cache per bus; fx_bus.c decides which synths feed which bus. Inactive
 * buses are held muted (rule in amy_fx.h at the fx_push_* group). */

#include "amy_fx.h"
#include "fx_bus.h"
#include "amy.h"
#include "amy_helpers.h"
#include "sdkconfig.h"
#include "seq_clamp.h"
#include "sequencer_core.h"   /* sequencer_core_get_bpm: synced echo */

/* ── Default initialisation guards ─────────────────────────────────────── */
#ifndef CONFIG_SEQ_FX_DEFAULT_ECHO
#define CONFIG_SEQ_FX_DEFAULT_ECHO    0
#endif
#ifndef CONFIG_SEQ_FX_DEFAULT_REVERB
#define CONFIG_SEQ_FX_DEFAULT_REVERB  0
#endif
#ifndef CONFIG_SEQ_FX_DEFAULT_CHORUS
#define CONFIG_SEQ_FX_DEFAULT_CHORUS  0
#endif

/* ── FX state ───────────────────────────────────────────────────────────── */

void amy_fx_bus_defaults(uint8_t bus, fx_state_t *out)
{
    (void)bus;   /* every bus falls back alike; FX_BUS_HOME differs only at boot */
    *out = (fx_state_t){
        .eq_low_db  = 0,
        .eq_mid_db  = 0,
        .eq_high_db = 0,
        .echo_level   = 0,
        .chorus_level = 0,
        .reverb_level = 0,
        /* Extended params start UNSET so AMY keeps its factory character until
         * edited. Load-bearing: designated-init would zero these, and 0
         * liveness/damping silently mangles the reverb. */
        .echo_delay_ms   = FX_PARAM_UNSET,
        .echo_feedback   = FX_PARAM_UNSET,
        .echo_tone       = FX_PARAM_UNSET,
        /* Echo starts in time with the pattern, on a dotted 8th. */
        .echo_sync       = true,
        .echo_div        = NOTE_DIV_1_8D,
        .reverb_liveness = FX_PARAM_UNSET,
        .reverb_damping  = FX_PARAM_UNSET,
        .reverb_xover_hz = FX_PARAM_UNSET,
        .chorus_rate     = FX_PARAM_UNSET,
        .chorus_depth    = FX_PARAM_UNSET,
        .chorus_delay    = FX_PARAM_UNSET,
        /* Stage off, unity drive, transparent crusher (mirrors bus_reset()).
         * Mix starts dry, diverging from the engine's wet default: at bus
         * scope the wet amount is small and dialed in deliberately. */
        .bus_dist_type   = 0,
        .bus_dist_drive  = 1,
        .bus_dist_bits   = 16,
        .bus_dist_rate   = 1,
        .bus_dist_mix    = 0,
        .level           = 100,
    };
}

fx_state_t s_fx[FX_BUS_COUNT];

/* The shape pushed to any bus that is not currently carrying a group: a
 * non-home bus's defaults (amy_fx_init). */
static fx_state_t s_fx_muted;

void amy_fx_init(void)
{
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) amy_fx_bus_defaults(bus, &s_fx[bus]);
    amy_fx_bus_defaults(FX_BUS_COUNT - 1u, &s_fx_muted);
    /* Bus 0 is where everything renders until a group is split off, so it
     * carries the configured boot FX. */
    s_fx[FX_BUS_HOME].echo_level   = CONFIG_SEQ_FX_DEFAULT_ECHO;
    s_fx[FX_BUS_HOME].chorus_level = CONFIG_SEQ_FX_DEFAULT_CHORUS;
    s_fx[FX_BUS_HOME].reverb_level = CONFIG_SEQ_FX_DEFAULT_REVERB;
}

bool s_fx_presets_alter_global = AMY_FX_PRESETS_ALTER_GLOBAL_DEFAULT;

/* What the engine must be holding for this bus: its cache while the bus
 * carries a group, the silent shape otherwise. */
static const fx_state_t *fx_engine_state(uint8_t bus)
{
    return fx_bus_is_active(bus) ? &s_fx[bus] : &s_fx_muted;
}

/* ── Master volume ──────────────────────────────────────────────────────── */
/* Range 0..2.0, unity=1.0. Matches AMY's own init (amy_start sets
 * amy_global.volume[bus]=1.0f), so no push is needed at boot. */
static float s_master_volume = AMY_FX_MASTER_VOLUME_DEFAULT;

/* What amy_global.volume[bus] holds: master x trim, times the clip bus's
 * makeup (FX_BUS_CLIPS_MAKEUP). Direct write: an aligned float store, atomic
 * on Xtensa. UI task, never the render body. */
static void push_volume(uint8_t bus)
{
    if (bus >= amy_global.config.max_buses) return;
    float v = s_master_volume * (float)s_fx[bus].level / 100.0f;
    if (bus == FX_BUS_CLIPS) v *= FX_BUS_CLIPS_MAKEUP;
    amy_global.volume[bus] = v;
}

/* amy_fill_buffer()'s bus gain step, computed from the same state: the bus
 * ends the block on its target, starting from where its last block left it
 * (AMY_UNSET before its first block: no ramp). */
void amy_fx_mix_gain(uint8_t bus, int32_t *start, int32_t *step)
{
    SAMPLE target = MUL4_SS(F2S(0.1f), F2S(amy_global.volume[bus]));
    SAMPLE prev = amy_global.bus[bus]->volume_scale;
    SAMPLE st = AMY_IS_UNSET(prev) ? 0 : (target - prev) / AMY_BLOCK_SIZE;
    *step = st;
    *start = target - AMY_BLOCK_SIZE * st;
}

/* ── FX push helpers ────────────────────────────────────────────────────── */
void fx_push_eq(uint8_t bus)
{
    const fx_state_t *f = fx_engine_state(bus);
    amy_event *e = amy_helpers_event_begin();
    e->bus  = bus;
    e->eq_l = (float)f->eq_low_db;   /* AMY interprets these as dB */
    e->eq_m = (float)f->eq_mid_db;
    e->eq_h = (float)f->eq_high_db;
    amy_helpers_event_send(e);
}

float amy_fx_echo_time_ms(uint8_t bus)
{
    if (bus >= FX_BUS_COUNT) return ECHO_DEFAULT_DELAY_MS;
    const fx_state_t *f = &s_fx[bus];
    float ms;
    if (f->echo_sync && f->echo_div < NOTE_DIV_STD_COUNT) {
        uint16_t bpm = sequencer_core_get_bpm();
        ms = (bpm > 0) ? note_div_ms((note_div_t)f->echo_div, (float)bpm)
                       : (float)FX_ECHO_MAX_MS;
    } else {
        ms = (f->echo_delay_ms == FX_PARAM_UNSET) ? ECHO_DEFAULT_DELAY_MS
                                                  : (float)f->echo_delay_ms;
    }
    if (ms < 0.0f) ms = 0.0f;
    if (ms > (float)FX_ECHO_MAX_MS) ms = (float)FX_ECHO_MAX_MS;
    return ms;
}

void amy_fx_on_tempo_change(void)
{
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) {
        if (s_fx[bus].echo_sync && fx_bus_is_active(bus)) fx_push_echo(bus);
    }
}

/* ── FX drain ───────────────────────────────────────────────────────────── */
/* Contract in amy_fx.h. Level 0 would freeze the delay lines with their
 * contents (AMY skips the effect), so a draining bus keeps the effect running
 * at an inaudible wet level with its feedback path cut until the lines are
 * empty. The caches are never touched. */
#define FX_DRAIN_LEVEL      1e-4f
#define FX_DRAIN_REVERB_MS  300u   /* reverb empties within this once liveness is 0 */
#define FX_DRAIN_BLOCK_MS   6u     /* one render block, rounded up */

static bool     s_drain[FX_BUS_COUNT];
static uint32_t s_drain_deadline[FX_BUS_COUNT];
/* A drained value reached the engine: on restore, a param the cache holds
 * unset goes back to AMY's default explicitly instead of staying at 0. */
static bool     s_drain_echo_sent[FX_BUS_COUNT];
static bool     s_drain_reverb_sent[FX_BUS_COUNT];

static void push_echo(uint8_t bus, bool restore)
{
    const fx_state_t *f = fx_engine_state(bus);
    bool drained = bus < FX_BUS_COUNT && s_drain[bus] && f->echo_level > 0u;
    amy_event *e = amy_helpers_event_begin();
    e->bus        = bus;
    e->echo_level = drained ? FX_DRAIN_LEVEL : (float)f->echo_level / 100.0f;
    /* The time is always sent: after a synced push, AMY no longer holds
     * the factory 500 ms an unset Free time displays. */
    e->echo_delay_ms = amy_fx_echo_time_ms(bus);
    /* Only send the other sub-params once set; unset ones stay AMY_UNSET so
     * config_echo keeps the bus's current value. */
    if (drained)
        e->echo_feedback   = 0.0f;
    else if (f->echo_feedback != FX_PARAM_UNSET)
        e->echo_feedback   = (float)f->echo_feedback / 100.0f;
    else if (restore)
        e->echo_feedback   = (float)ECHO_DEFAULT_FEEDBACK;
    if (f->echo_tone != FX_PARAM_UNSET)
        e->echo_filter_coef = (float)f->echo_tone / 100.0f;
    if (drained) s_drain_echo_sent[bus] = true;
    amy_helpers_event_send(e);
}

void fx_push_echo(uint8_t bus)
{
    push_echo(bus, false);
}

void fx_push_chorus(uint8_t bus)
{
    const fx_state_t *f = fx_engine_state(bus);
    amy_event *e = amy_helpers_event_begin();
    e->bus          = bus;
    e->chorus_level = (float)f->chorus_level / 100.0f;
    if (f->chorus_rate != FX_PARAM_UNSET)
        e->chorus_lfo_freq = (float)f->chorus_rate / 100.0f;   /* centi-Hz -> Hz */
    if (f->chorus_depth != FX_PARAM_UNSET)
        e->chorus_depth    = (float)f->chorus_depth / 100.0f;
    if (f->chorus_delay != FX_PARAM_UNSET)
        e->chorus_max_delay = (float)f->chorus_delay;
    amy_helpers_event_send(e);
}

static void push_reverb(uint8_t bus, bool restore)
{
    const fx_state_t *f = fx_engine_state(bus);
    bool drained = bus < FX_BUS_COUNT && s_drain[bus] && f->reverb_level > 0u;
    amy_event *e = amy_helpers_event_begin();
    e->bus          = bus;
    e->reverb_level = drained ? FX_DRAIN_LEVEL : (float)f->reverb_level / 100.0f;
    if (drained)
        e->reverb_liveness = 0.0f;
    else if (f->reverb_liveness != FX_PARAM_UNSET)
        e->reverb_liveness = (float)f->reverb_liveness / 100.0f;
    else if (restore)
        e->reverb_liveness = REVERB_DEFAULT_LIVENESS;
    if (f->reverb_damping != FX_PARAM_UNSET)
        e->reverb_damping  = (float)f->reverb_damping / 100.0f;
    if (f->reverb_xover_hz != FX_PARAM_UNSET)
        e->reverb_xover_hz = (float)f->reverb_xover_hz;
    if (drained) s_drain_reverb_sent[bus] = true;
    amy_helpers_event_send(e);
}

void fx_push_reverb(uint8_t bus)
{
    push_reverb(bus, false);
}

void amy_fx_drain_begin(uint8_t bus)
{
    if (bus >= FX_BUS_COUNT) return;
    uint32_t ms = (uint32_t)amy_fx_echo_time_ms(bus);
    if (ms < FX_DRAIN_REVERB_MS) ms = FX_DRAIN_REVERB_MS;
    s_drain[bus]          = true;
    s_drain_deadline[bus] = amy_sysclock() + ms + FX_DRAIN_BLOCK_MS;
    fx_push_echo(bus);
    fx_push_reverb(bus);
}

void amy_fx_service(void)
{
    uint32_t now = amy_sysclock();
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) {
        if (!s_drain[bus] || !AMY_TIME_GEQ(now, s_drain_deadline[bus])) continue;
        s_drain[bus] = false;
        push_echo(bus, s_drain_echo_sent[bus]);
        push_reverb(bus, s_drain_reverb_sent[bus]);
        s_drain_echo_sent[bus]   = false;
        s_drain_reverb_sent[bus] = false;
    }
}

void fx_push_dist(uint8_t bus)
{
    /* One set of dist fields serves both scopes; the event decides which.
     * Naming no osc puts them at bus scope, and the named bus is the one they
     * land on. Naming a synth would instead fan them out over its voices. */
    const fx_state_t *f = fx_engine_state(bus);
    amy_event *e = amy_helpers_event_begin();
    e->bus = bus;
    /* bus_dist_type is a stage mask; author all three enables explicitly
     * so a mask change turns dropped stages off. */
    e->dist_clip  = !!(f->bus_dist_type & 1u);
    e->dist_fold  = !!(f->bus_dist_type & 2u);
    e->dist_crush = !!(f->bus_dist_type & 4u);
    e->dist_bits  = (uint8_t)f->bus_dist_bits;
    e->dist_rate  = (uint16_t)f->bus_dist_rate;
    /* A bus sum has no per-note modulation sources, so only the CONST coef
     * of each rail reaches it: drive linear 1..16, mix linear 0..1. */
    e->dist_drive_coefs[COEF_CONST] = (float)f->bus_dist_drive;
    e->dist_mix_coefs[COEF_CONST]   = (float)f->bus_dist_mix / 100.0f;
    amy_helpers_event_send(e);
}

void fx_bus_sync(uint8_t bus)
{
    fx_push_eq(bus);
    fx_push_chorus(bus);
    fx_push_echo(bus);
    fx_push_reverb(bus);
    fx_push_dist(bus);
    /* AMY boots every bus at 1.0; the clip bus's makeup has to be in place
     * before its first clip sounds. */
    push_volume(bus);
}

/* ── Public API ─────────────────────────────────────────────────────────── */

/* Move a group's existing synths onto whatever bus the routing table now names.
 * Slots with no instrument behind them are skipped: a bare synth event would
 * otherwise create one. The event names the bus explicitly, so the ingress
 * routing hook leaves it alone. */
static void fx_retag_group(fx_group_t g)
{
    uint8_t slots[8];
    uint8_t n   = fx_group_slots(g, slots);
    uint8_t bus = fx_bus_of_group(g);
    for (uint8_t i = 0; i < n; i++) {
        if (!instrument_number_exists(slots[i], NULL)) continue;
        amy_event *e = amy_helpers_event_begin();
        e->synth = slots[i];
        e->bus   = bus;
        amy_helpers_config_send(e);
    }
}

void amy_fx_set_bus_split(fx_group_t g, bool on)
{
    if (!fx_bus_set_split(g, on)) return;
    fx_retag_group(g);
    /* Sync the group's OWN bus either way: splitting arms its cached FX,
     * folding back mutes it. Bus 0 keeps whatever the user dialed in. */
    fx_bus_sync(fx_group_own_bus(g));
}

/* Re-tag the movable groups and sync the buses, the clips' own included or
 * left alone. */
static void apply_routing(bool clips)
{
    static const fx_group_t movable[] = {
        FX_GROUP_DRUMS, FX_GROUP_DRONES, FX_GROUP_CLIPS
    };
    for (unsigned i = 0; i < sizeof movable / sizeof movable[0]; i++) {
        if (clips || movable[i] != FX_GROUP_CLIPS) fx_retag_group(movable[i]);
    }
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++) {
        if (clips || b != fx_group_own_bus(FX_GROUP_CLIPS)) fx_bus_sync(b);
    }
}

void amy_fx_apply_routing(void)
{
    apply_routing(true);
}

void amy_fx_apply_source_routing(void)
{
    apply_routing(false);
}

/* Why and when: see synth_ui_fx_reassert() in amy_fx.h. These events are
 * queued AFTER the patch's own FX deltas, so they win, and both drain in the
 * same render quantum - no audible blip. Safe from the sequencer/arp/drone
 * task contexts: each fx_push_* goes through the amy_helpers seam. */
void synth_ui_fx_reassert(uint8_t slot)
{
    if (s_fx_presets_alter_global) return;
    uint8_t bus = fx_bus_for_synth(slot);
    fx_push_eq(bus);
    fx_push_chorus(bus);
    fx_push_echo(bus);
    fx_push_reverb(bus);
}

void synth_ui_fx_reassert_all(void)
{
    if (s_fx_presets_alter_global) return;
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++) {
        fx_push_eq(b);
        fx_push_chorus(b);
        fx_push_echo(b);
        fx_push_reverb(b);
    }
}

void amy_fx_set_master_volume(float v)
{
    v = SEQ_CLAMP_F32(v, 0.0f, 2.0f);
    s_master_volume = v;
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++) push_volume(b);
}

float amy_fx_get_master_volume(void)
{
    return s_master_volume;
}

void amy_fx_set_bus_level(uint8_t bus, uint8_t pct)
{
    if (bus >= FX_BUS_COUNT) return;
    s_fx[bus].level = (uint8_t)SEQ_CLAMP_INT((int)pct, 0, 200);
    push_volume(bus);
}

#include "amy_fx.h"
#include "fx_bus.h"
#include "amy.h"
#include "amy_helpers.h"
#include "sdkconfig.h"
#include "seq_clamp.h"
#include "sequencer_core.h"

#ifndef CONFIG_SEQ_FX_DEFAULT_ECHO
#define CONFIG_SEQ_FX_DEFAULT_ECHO    0
#endif
#ifndef CONFIG_SEQ_FX_DEFAULT_REVERB
#define CONFIG_SEQ_FX_DEFAULT_REVERB  0
#endif
#ifndef CONFIG_SEQ_FX_DEFAULT_CHORUS
#define CONFIG_SEQ_FX_DEFAULT_CHORUS  0
#endif

void amy_fx_bus_file_defaults(fx_state_t *defaults)
{
    *defaults = (fx_state_t){
        .eq_low_db            = 0,
        .eq_mid_db            = 0,
        .eq_high_db           = 0,
        .echo_level_pct       = 0,
        .chorus_level_pct     = 0,
        .reverb_level_pct     = 0,
        .echo_delay_ms        = FX_PARAM_UNSET,
        .echo_feedback_pct    = FX_PARAM_UNSET,
        .echo_tone_pct        = FX_PARAM_UNSET,
        .echo_sync            = true,
        .echo_div             = NOTE_DIV_1_8D,
        .reverb_liveness_pct  = FX_PARAM_UNSET,
        .reverb_damping_pct   = FX_PARAM_UNSET,
        .reverb_xover_hz      = FX_PARAM_UNSET,
        .chorus_rate_centihz  = FX_PARAM_UNSET,
        .chorus_depth_pct     = FX_PARAM_UNSET,
        .chorus_delay_samples = FX_PARAM_UNSET,
        .bus_dist_stage_mask  = 0,
        .bus_dist_drive       = 1,
        .bus_dist_bits        = 16,
        .bus_dist_rate        = 1,
        .bus_dist_mix_pct     = 0,
        .level_pct            = 100,
    };
}

#define MASTER_VOLUME_MAX 2.0f

#define AMY_MIXDOWN_BUS_GAIN            0.1f
#define CLIPS_UNDO_SECOND_MIXDOWN_GAIN  (1.0f / AMY_MIXDOWN_BUS_GAIN)

fx_state_t amy_fx_bus_state[FX_BUS_COUNT];
bool amy_fx_patches_may_change_bus_fx = AMY_FX_PATCHES_MAY_CHANGE_BUS_FX_DEFAULT;

static fx_state_t s_fx_all_off;
static float s_master_volume = AMY_FX_MASTER_VOLUME_DEFAULT;

void amy_fx_init(void)
{
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) amy_fx_bus_file_defaults(&amy_fx_bus_state[bus]);
    amy_fx_bus_file_defaults(&s_fx_all_off);
    amy_fx_bus_state[FX_BUS_MAIN].echo_level_pct   = CONFIG_SEQ_FX_DEFAULT_ECHO;
    amy_fx_bus_state[FX_BUS_MAIN].chorus_level_pct = CONFIG_SEQ_FX_DEFAULT_CHORUS;
    amy_fx_bus_state[FX_BUS_MAIN].reverb_level_pct = CONFIG_SEQ_FX_DEFAULT_REVERB;
}

static const fx_state_t *state_or_all_off_if_inactive(uint8_t bus)
{
    return fx_bus_is_active(bus) ? &amy_fx_bus_state[bus] : &s_fx_all_off;
}

static float percent_to_unit(int percent)
{
    return (float)percent / 100.0f;
}

static void push_volume(uint8_t bus)
{
    if (bus >= amy_global.config.max_buses) return;
    float volume = s_master_volume * (float)amy_fx_bus_state[bus].level_pct / 100.0f;
    if (bus == FX_BUS_CLIPS) volume *= CLIPS_UNDO_SECOND_MIXDOWN_GAIN;
    amy_global.volume[bus] = volume;
}

void amy_fx_predict_mixdown_gain_ramp(uint8_t bus, int32_t *gain_before_first_frame,
                                      int32_t *gain_step_per_frame)
{
    SAMPLE target = MUL4_SS(F2S(AMY_MIXDOWN_BUS_GAIN), F2S(amy_global.volume[bus]));
    SAMPLE previous = amy_global.bus[bus]->volume_scale;
    SAMPLE step = AMY_IS_UNSET(previous) ? 0 : (target - previous) / AMY_BLOCK_SIZE;
    *gain_step_per_frame = step;
    *gain_before_first_frame = target - AMY_BLOCK_SIZE * step;
}

void amy_fx_push_eq(uint8_t bus)
{
    const fx_state_t *f = state_or_all_off_if_inactive(bus);
    amy_event *e = amy_helpers_event_begin();
    e->bus  = bus;
    e->eq_l = (float)f->eq_low_db;
    e->eq_m = (float)f->eq_mid_db;
    e->eq_h = (float)f->eq_high_db;
    amy_helpers_event_send(e);
}

#define AMY_ECHO_LINE_SAMPLES    65536u
#define SAMPLES_PER_MS           (AMY_SAMPLE_RATE / 1000u)
_Static_assert(ECHO_DEFAULT_MAX_DELAY_MS * SAMPLES_PER_MS > AMY_ECHO_LINE_SAMPLES / 2u &&
               ECHO_DEFAULT_MAX_DELAY_MS * SAMPLES_PER_MS <= AMY_ECHO_LINE_SAMPLES,
               "AMY rounds ECHO_DEFAULT_MAX_DELAY_MS up to a power of two of samples");
_Static_assert(FX_ECHO_MAX_MS * SAMPLES_PER_MS < AMY_ECHO_LINE_SAMPLES,
               "AMY silently shortens an echo that does not fit its delay line");

static float synced_echo_time_ms(note_div_t division)
{
    uint16_t bpm = sequencer_core_get_bpm();
    return (bpm > 0) ? note_div_ms(division, (float)bpm) : (float)FX_ECHO_MAX_MS;
}

static float free_echo_time_ms(int16_t delay_ms)
{
    return (delay_ms == FX_PARAM_UNSET) ? ECHO_DEFAULT_DELAY_MS : (float)delay_ms;
}

float amy_fx_echo_time_ms(uint8_t bus)
{
    if (bus >= FX_BUS_COUNT) return ECHO_DEFAULT_DELAY_MS;
    const fx_state_t *f = &amy_fx_bus_state[bus];
    bool synced = f->echo_sync && f->echo_div < NOTE_DIV_STD_COUNT;
    float ms = synced ? synced_echo_time_ms((note_div_t)f->echo_div)
                      : free_echo_time_ms(f->echo_delay_ms);
    if (ms < 0.0f) ms = 0.0f;
    if (ms > (float)FX_ECHO_MAX_MS) ms = (float)FX_ECHO_MAX_MS;
    return ms;
}

void amy_fx_on_tempo_change(void)
{
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) {
        if (amy_fx_bus_state[bus].echo_sync && fx_bus_is_active(bus)) amy_fx_push_echo(bus);
    }
}

#define DRAIN_WET_LEVEL         1e-4f
#define REVERB_DRAIN_MS         300u
#define RENDER_BLOCK_CEIL_MS    ((AMY_BLOCK_SIZE * 1000u + AMY_SAMPLE_RATE - 1u) / AMY_SAMPLE_RATE)
_Static_assert(DRAIN_WET_LEVEL > 0.0f, "AMY stops an effect at level 0 with its delay lines still full");

static bool     s_draining[FX_BUS_COUNT];
static uint32_t s_drain_end_ms[FX_BUS_COUNT];
static bool     s_echo_feedback_zeroed[FX_BUS_COUNT];
static bool     s_reverb_liveness_zeroed[FX_BUS_COUNT];

static bool is_draining(uint8_t bus)
{
    return bus < FX_BUS_COUNT && s_draining[bus];
}

static void push_echo(uint8_t bus, bool reset_unset_feedback)
{
    const fx_state_t *f = state_or_all_off_if_inactive(bus);
    bool drain = is_draining(bus) && f->echo_level_pct > 0u;
    amy_event *e = amy_helpers_event_begin();
    e->bus           = bus;
    e->echo_level    = drain ? DRAIN_WET_LEVEL : percent_to_unit(f->echo_level_pct);
    e->echo_delay_ms = amy_fx_echo_time_ms(bus);
    if (drain)
        e->echo_feedback = 0.0f;
    else if (f->echo_feedback_pct != FX_PARAM_UNSET)
        e->echo_feedback = percent_to_unit(f->echo_feedback_pct);
    else if (reset_unset_feedback)
        e->echo_feedback = (float)ECHO_DEFAULT_FEEDBACK;
    if (f->echo_tone_pct != FX_PARAM_UNSET)
        e->echo_filter_coef = percent_to_unit(f->echo_tone_pct);
    if (drain) s_echo_feedback_zeroed[bus] = true;
    amy_helpers_event_send(e);
}

void amy_fx_push_echo(uint8_t bus)
{
    push_echo(bus, false);
}

#define CENTIHZ_PER_HZ 100.0f

void amy_fx_push_chorus(uint8_t bus)
{
    const fx_state_t *f = state_or_all_off_if_inactive(bus);
    amy_event *e = amy_helpers_event_begin();
    e->bus          = bus;
    e->chorus_level = percent_to_unit(f->chorus_level_pct);
    if (f->chorus_rate_centihz != FX_PARAM_UNSET)
        e->chorus_lfo_freq = (float)f->chorus_rate_centihz / CENTIHZ_PER_HZ;
    if (f->chorus_depth_pct != FX_PARAM_UNSET)
        e->chorus_depth    = percent_to_unit(f->chorus_depth_pct);
    if (f->chorus_delay_samples != FX_PARAM_UNSET)
        e->chorus_max_delay = (float)f->chorus_delay_samples;
    amy_helpers_event_send(e);
}

static void push_reverb(uint8_t bus, bool reset_unset_liveness)
{
    const fx_state_t *f = state_or_all_off_if_inactive(bus);
    bool drain = is_draining(bus) && f->reverb_level_pct > 0u;
    amy_event *e = amy_helpers_event_begin();
    e->bus          = bus;
    e->reverb_level = drain ? DRAIN_WET_LEVEL : percent_to_unit(f->reverb_level_pct);
    if (drain)
        e->reverb_liveness = 0.0f;
    else if (f->reverb_liveness_pct != FX_PARAM_UNSET)
        e->reverb_liveness = percent_to_unit(f->reverb_liveness_pct);
    else if (reset_unset_liveness)
        e->reverb_liveness = REVERB_DEFAULT_LIVENESS;
    if (f->reverb_damping_pct != FX_PARAM_UNSET)
        e->reverb_damping  = percent_to_unit(f->reverb_damping_pct);
    if (f->reverb_xover_hz != FX_PARAM_UNSET)
        e->reverb_xover_hz = (float)f->reverb_xover_hz;
    if (drain) s_reverb_liveness_zeroed[bus] = true;
    amy_helpers_event_send(e);
}

void amy_fx_push_reverb(uint8_t bus)
{
    push_reverb(bus, false);
}

void amy_fx_begin_tail_drain(uint8_t bus)
{
    if (bus >= FX_BUS_COUNT) return;
    uint32_t drain_ms = (uint32_t)amy_fx_echo_time_ms(bus);
    if (drain_ms < REVERB_DRAIN_MS) drain_ms = REVERB_DRAIN_MS;
    s_draining[bus]     = true;
    s_drain_end_ms[bus] = amy_sysclock() + drain_ms + RENDER_BLOCK_CEIL_MS;
    amy_fx_push_echo(bus);
    amy_fx_push_reverb(bus);
}

void amy_fx_end_due_tail_drains(void)
{
    uint32_t now_ms = amy_sysclock();
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) {
        if (!s_draining[bus] || !AMY_TIME_GEQ(now_ms, s_drain_end_ms[bus])) continue;
        s_draining[bus] = false;
        push_echo(bus, s_echo_feedback_zeroed[bus]);
        push_reverb(bus, s_reverb_liveness_zeroed[bus]);
        s_echo_feedback_zeroed[bus]   = false;
        s_reverb_liveness_zeroed[bus] = false;
    }
}

void amy_fx_push_dist(uint8_t bus)
{
    const fx_state_t *f = state_or_all_off_if_inactive(bus);
    amy_event *e = amy_helpers_event_begin();
    e->bus = bus;
    e->dist_clip  = !!(f->bus_dist_stage_mask & FX_DIST_STAGE_CLIP);
    e->dist_fold  = !!(f->bus_dist_stage_mask & FX_DIST_STAGE_FOLD);
    e->dist_crush = !!(f->bus_dist_stage_mask & FX_DIST_STAGE_CRUSH);
    e->dist_bits  = (uint8_t)f->bus_dist_bits;
    e->dist_rate  = (uint16_t)f->bus_dist_rate;
    e->dist_drive_coefs[COEF_CONST] = (float)f->bus_dist_drive;
    e->dist_mix_coefs[COEF_CONST]   = percent_to_unit(f->bus_dist_mix_pct);
    amy_helpers_event_send(e);
}

static void push_fx_that_patches_change(uint8_t bus)
{
    amy_fx_push_eq(bus);
    amy_fx_push_chorus(bus);
    amy_fx_push_echo(bus);
    amy_fx_push_reverb(bus);
}

void amy_fx_push_bus(uint8_t bus)
{
    push_fx_that_patches_change(bus);
    amy_fx_push_dist(bus);
    push_volume(bus);
}

static void move_group_synths_to_current_bus(fx_group_t g)
{
    uint8_t synths[FX_GROUP_FIXED_SYNTHS_MAX];
    uint8_t synth_count = fx_group_fixed_synths(g, synths);
    uint8_t bus = fx_group_current_bus(g);
    for (uint8_t i = 0; i < synth_count; i++) {
        if (!instrument_number_exists(synths[i], NULL)) continue;
        amy_event *e = amy_helpers_event_begin();
        e->synth = synths[i];
        e->bus   = bus;
        amy_helpers_event_send_unscheduled(e);
    }
}

void amy_fx_set_bus_split(fx_group_t g, bool on)
{
    if (!fx_group_store_split(g, on)) return;
    move_group_synths_to_current_bus(g);
    amy_fx_push_bus(fx_group_own_bus(g));
}

static void apply_routing(bool include_clips)
{
    static const fx_group_t groups_with_own_bus[] = {
        FX_GROUP_DRUMS, FX_GROUP_DRONES, FX_GROUP_CLIPS
    };
    for (unsigned i = 0; i < sizeof groups_with_own_bus / sizeof groups_with_own_bus[0]; i++) {
        fx_group_t g = groups_with_own_bus[i];
        if (include_clips || g != FX_GROUP_CLIPS) move_group_synths_to_current_bus(g);
    }
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) {
        if (include_clips || bus != FX_BUS_CLIPS) amy_fx_push_bus(bus);
    }
}

void amy_fx_apply_routing(void)
{
    apply_routing(true);
}

void amy_fx_apply_bounced_sources_routing(void)
{
    apply_routing(false);
}

void amy_fx_restore_bus_of_synth(uint8_t synth)
{
    if (amy_fx_patches_may_change_bus_fx) return;
    push_fx_that_patches_change(fx_bus_for_synth(synth));
}

void amy_fx_restore_all_buses(void)
{
    if (amy_fx_patches_may_change_bus_fx) return;
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) push_fx_that_patches_change(bus);
}

void amy_fx_set_master_volume(float volume)
{
    s_master_volume = SEQ_CLAMP_F32(volume, 0.0f, MASTER_VOLUME_MAX);
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) push_volume(bus);
}

float amy_fx_get_master_volume(void)
{
    return s_master_volume;
}

void amy_fx_set_bus_level(uint8_t bus, uint8_t percent)
{
    if (bus >= FX_BUS_COUNT) return;
    amy_fx_bus_state[bus].level_pct = (uint8_t)SEQ_CLAMP_INT((int)percent, 0, FX_BUS_LEVEL_MAX_PCT);
    push_volume(bus);
}

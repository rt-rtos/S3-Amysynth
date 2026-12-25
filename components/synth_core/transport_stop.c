#include "transport_stop.h"
#include "synth_level.h"
#include "synth_slots.h"
#include "mixer.h"
#include "amy_fx.h"
#include "fx_bus.h"
#include "amy_helpers.h"
#include "sequencer_core.h"
#include "seq_core_config.h"
#include "sequencer.h"
#include "custompatches/clip_bounce.h"
#include "synth_ui/synth_ui_internal.h"
#include "esp_log.h"

static const char *TAG = "transport_stop";

#define GAIN_DOWN_6DB   0.5011872f
#define GAIN_UP_6DB     1.9952623f
#define GAIN_MINUS_60DB 0.001f

#define CUT_RAMP_STEPS 10u

#define TICKS_PER_QUARTER_NOTE AMY_SEQUENCER_PPQ

static const uint32_t FADE_LENGTH_TICKS[TSTOP_FADE_COUNT] = {
    [TSTOP_FADE_QUARTER_NOTE] = TICKS_PER_QUARTER_NOTE,
    [TSTOP_FADE_1_BAR]        = SEQ_TICKS_PER_BAR,
    [TSTOP_FADE_2_BARS]       = 2u * SEQ_TICKS_PER_BAR,
    [TSTOP_FADE_4_BARS]       = 4u * SEQ_TICKS_PER_BAR,
};

typedef enum {
    PHASE_IDLE = 0,
    PHASE_ARMED,
    PHASE_CUTTING,
    PHASE_ONE_SLICE_FOR_NOTE_CUT,
} stop_phase_t;
_Static_assert(SYNTH_UI_SLICE_MS * 1000u > AMY_BLOCK_US,
               "a slice must outlast the audio block that applies the note cut");

static tstop_mode_t s_mode     = TSTOP_LET_RING;
static uint8_t      s_fade_idx = TSTOP_FADE_1_BAR;

static stop_phase_t s_phase;
static tstop_mode_t s_armed_mode;
static uint32_t     s_fade_start_tick;
static uint32_t     s_cut_tick;
static uint8_t      s_cut_step;
static bool         s_owns_event_block;
static bool         s_play_after_cut;

static float s_level = 1.0f;
static bool  s_level_recovering;

void transport_stop_file_defaults(transport_stop_params_t *out)
{
    out->mode     = TSTOP_LET_RING;
    out->fade_idx = TSTOP_FADE_1_BAR;
}

tstop_mode_t transport_stop_get_mode(void) { return s_mode; }

void transport_stop_set_mode(uint8_t mode)
{
    s_mode = (tstop_mode_t)((mode < TSTOP_MODE_COUNT) ? mode : TSTOP_MODE_COUNT - 1);
}

uint8_t transport_stop_get_fade_idx(void) { return s_fade_idx; }

void transport_stop_set_fade_idx(uint8_t idx)
{
    s_fade_idx = (idx < TSTOP_FADE_COUNT) ? idx : (uint8_t)(TSTOP_FADE_COUNT - 1);
}

uint32_t transport_stop_fade_ticks(uint8_t idx)
{
    return FADE_LENGTH_TICKS[(idx < TSTOP_FADE_COUNT) ? idx : TSTOP_FADE_COUNT - 1];
}

bool transport_stop_is_armed(void) { return s_phase == PHASE_ARMED; }

static inline bool tick_reached(uint32_t now, uint32_t tick)
{
    return (int32_t)(now - tick) >= 0;
}

static uint32_t next_quarter_note_tick(uint32_t now)
{
    return (now / TICKS_PER_QUARTER_NOTE + 1u) * TICKS_PER_QUARTER_NOTE;
}

static bool loop_bounce_in_progress(void)
{
    return clip_bounce_get_state() != CLIP_BOUNCE_IDLE;
}

static bool synth_has_instrument(uint8_t synth)
{
    bool always_configured = synth == DROP_SYNTH || synth == DROP_SUB_SYNTH;
    return always_configured || mixer_synth_present(synth);
}

typedef void (*synth_action_t)(uint8_t synth);

static void for_each_track_synth(synth_action_t action)
{
    uint8_t layers = sequencer_core_get_num_layers();
    if (layers > SEQ_MAX_LAYERS) layers = SEQ_MAX_LAYERS;
    for (uint8_t layer = 0; layer < layers; layer++) {
        uint8_t tracks = sequencer_core_get_layer_tracks(layer);
        if (tracks > SEQ_MAX_TRACKS) tracks = SEQ_MAX_TRACKS;
        for (uint8_t track = 0; track < tracks; track++) {
            uint8_t synth = sequencer_core_get_track_synth(layer, track);
            if (synth >= SYNTH_SLOT_COUNT || synth == LIVE_SYNTH) continue;
            if (synth_has_instrument(synth)) action(synth);
        }
    }
}

static void for_each_sequenced_synth(synth_action_t action)
{
    static const uint8_t arp_drop_and_drone[] = {
        SEQ_ARP_SYNTH, DROP_SYNTH, DROP_SUB_SYNTH,
        DRONE_SYNTH_MAIN, DRONE_SYNTH_SUB,
    };
    for_each_track_synth(action);
    for (unsigned i = 0; i < sizeof arp_drop_and_drone / sizeof arp_drop_and_drone[0]; i++) {
        if (synth_has_instrument(arp_drop_and_drone[i])) action(arp_drop_and_drone[i]);
    }
    for (uint8_t clip = 0; clip < CLIP_SLOT_COUNT; clip++) {
        uint8_t synth = (uint8_t)(CLIP_SYNTH_BASE + clip);
        if (synth_has_instrument(synth)) action(synth);
    }
}

static void cut_notes(uint8_t synth)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth     = synth;
    e->reset_osc = RESET_NOTE_CUT;
    amy_helpers_event_send_unscheduled(e);
}

static void set_level(float level)
{
    if (level == s_level) return;
    s_level = level;
    synth_level_store_transport(level);
    for_each_sequenced_synth(synth_level_send);
}

static void start_level_recovery(void)
{
    if (s_level < 1.0f) s_level_recovering = true;
}

static float next_recovery_level(float target)
{
    float raised = (s_level < GAIN_MINUS_60DB) ? GAIN_MINUS_60DB : s_level * GAIN_UP_6DB;
    if (raised < target) return raised;
    s_level_recovering = false;
    return target;
}

void transport_set_playing(bool playing)
{
    ui_state.playing = playing;
    sequencer_core_set_playing(playing);
}

static void block_sequenced_events_from(uint32_t tick)
{
    sequencer_core_block_events_from(tick);
    s_owns_event_block = true;
}

static void unblock_sequenced_events(void)
{
    if (!s_owns_event_block) return;
    sequencer_core_unblock_events();
    s_owns_event_block = false;
}

static void drain_active_fx_buses(void)
{
    amy_fx_begin_tail_drain(FX_BUS_MAIN);
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) {
        if (bus != FX_BUS_MAIN && fx_bus_is_active(bus)) amy_fx_begin_tail_drain(bus);
    }
}

static void advance_cut(void)
{
    s_cut_step++;
    if (s_cut_step < CUT_RAMP_STEPS) {
        set_level(s_level * GAIN_DOWN_6DB);
        return;
    }
    set_level(0.0f);
    for_each_sequenced_synth(cut_notes);
    s_phase = PHASE_ONE_SLICE_FOR_NOTE_CUT;
}

static void finish_cut(void)
{
    set_level(1.0f);
    drain_active_fx_buses();
    s_phase = PHASE_IDLE;
    if (s_play_after_cut) {
        s_play_after_cut = false;
        transport_set_playing(true);
    }
}

static void begin_cut(void)
{
    transport_set_playing(false);
    unblock_sequenced_events();
    s_phase            = PHASE_CUTTING;
    s_level_recovering = false;
    s_cut_step         = 0;
    ESP_LOGI(TAG, "cut at tick %u", (unsigned)sequencer_ticks());
    advance_cut();
}

static void disarm_and_keep_playing(void)
{
    unblock_sequenced_events();
    s_phase = PHASE_IDLE;
    start_level_recovery();
}

static void leave_event_block_to_loop_bounce(void)
{
    s_owns_event_block = false;
}

static void cut_with_new_events_blocked(void)
{
    block_sequenced_events_from(sequencer_ticks());
    begin_cut();
}

static void arm(tstop_mode_t mode)
{
    uint32_t now = sequencer_ticks();
    s_fade_start_tick = next_quarter_note_tick(now);
    s_cut_tick        = s_fade_start_tick;
    if (mode == TSTOP_FADE) s_cut_tick += transport_stop_fade_ticks(s_fade_idx);
    s_armed_mode = mode;
    block_sequenced_events_from(s_cut_tick);
    s_phase = PHASE_ARMED;
    ESP_LOGI(TAG, "stop armed: mode %u, tick %u -> %u",
             (unsigned)mode, (unsigned)now, (unsigned)s_cut_tick);
}

void transport_stop_press(void)
{
    if (s_phase == PHASE_CUTTING || s_phase == PHASE_ONE_SLICE_FOR_NOTE_CUT) return;
    if (s_phase == PHASE_ARMED) {
        disarm_and_keep_playing();
        return;
    }
    if (s_mode == TSTOP_LET_RING || loop_bounce_in_progress()) {
        transport_set_playing(false);
        return;
    }
    if (s_mode == TSTOP_CUT) {
        cut_with_new_events_blocked();
        return;
    }
    arm(s_mode);
}

void transport_stop_play_press(void)
{
    switch (s_phase) {
        case PHASE_ARMED:
            disarm_and_keep_playing();
            return;
        case PHASE_CUTTING:
        case PHASE_ONE_SLICE_FOR_NOTE_CUT:
            s_play_after_cut = true;
            return;
        default:
            transport_set_playing(true);
            return;
    }
}

static float fade_level_at(uint32_t now)
{
    bool fading = s_phase == PHASE_ARMED && s_armed_mode == TSTOP_FADE &&
                  tick_reached(now, s_fade_start_tick);
    if (!fading) return 1.0f;
    bool done;
    uint8_t position = mixer_fade_pos((uint8_t)MIXER_POS_MAX, 0u, s_fade_start_tick,
                                      s_cut_tick - s_fade_start_tick, now, &done);
    return mixer_pos_gain(position);
}

void transport_stop_service(void)
{
    if (s_phase == PHASE_IDLE && !s_level_recovering) return;
    if (s_phase == PHASE_CUTTING) {
        advance_cut();
        return;
    }
    if (s_phase == PHASE_ONE_SLICE_FOR_NOTE_CUT) {
        finish_cut();
        return;
    }
    uint32_t now = sequencer_ticks();
    if (s_phase == PHASE_ARMED) {
        if (loop_bounce_in_progress()) {
            leave_event_block_to_loop_bounce();
            disarm_and_keep_playing();
        } else if (tick_reached(now, s_cut_tick)) {
            begin_cut();
            return;
        }
    }
    float level = fade_level_at(now);
    set_level(s_level_recovering ? next_recovery_level(level) : level);
}

void transport_stop_reset(void)
{
    unblock_sequenced_events();
    s_phase            = PHASE_IDLE;
    s_level_recovering = false;
    s_play_after_cut   = false;
    set_level(1.0f);
}

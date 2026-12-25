#include "custompatches/clip_player.h"

#include <stdatomic.h>
#include <string.h>
#include "esp_log.h"
#include "amy.h"
#include "amy_helpers.h"
#include "amy_fx.h"
#include "fx_bus.h"
#include "sequencer_core.h"
#include "seq_core_config.h"
#include "custompatches/clip_bounce.h"
#include "custompatches/memory_presets.h"

static const char *TAG = "clip_player";

#define ROOT_NOTE_IGNORED_WITHOUT_MIDI_NOTE 60.0f
#define DRIFT_TOLERANCE_FRAMES              1024u
#define FALLBACK_BPM                        120
#define OSC_UNRESOLVED                      0xFFFFu

#define AMY_MIN_US_PER_TICK                 50u
#define AMY_PCM_INDEX_BITS                  23
#define AMY_FIT_TICKS_OFF                   (-1.0f)
#define AMY_EXACT_RATE_FREQ                 ZERO_LOGFREQ_IN_HZ

_Static_assert(DRIFT_TOLERANCE_FRAMES > AMY_BLOCK_SIZE + PCM_STRETCH_HOP,
               "the stretcher reads up to one hop ahead");

enum { LEFT_OR_MONO_OSC, RIGHT_OSC };

typedef enum { RIGHT_OSC_SETUP_TAG, NOTE_ON_TAG, START_TAGS_PER_SLOT } start_tag_t;

_Static_assert(RIGHT_OSC_SETUP_TAG < NOTE_ON_TAG, "AMY fires one tick's events in tag order");
_Static_assert(START_TAGS_PER_SLOT * CLIP_SLOT_COUNT == SEQ_CLIP_TAG_COUNT, "clip tag block size");

typedef struct {
    _Atomic(clip_slot_state_t) state;
    _Atomic uint8_t blocks_until_unload;
    _Atomic bool    resync_requested;
    uint8_t  level_pct;
    bool     stereo;
    bool     unmuted;
    bool     running;
    clip_tempo_mode_t tempo_mode;
    uint32_t bytes;
    uint32_t loop_frames;
    uint32_t loop_ticks;
    uint32_t recorded_us_per_tick;
    uint32_t frame_zero_tick;
    uint32_t start_tick;
    uint16_t base_osc;
} clip_slot_t;

typedef struct {
    float trigger_phase;
    float fit_ticks;
    float freq;
} start_params_t;

static clip_slot_t s_slot[CLIP_SLOT_COUNT];
static bool s_bus_active;
static uint32_t s_last_checked_bar;

static inline uint8_t  slot_synth(uint8_t slot)  { return (uint8_t)(CLIP_SYNTH_BASE + slot); }
static inline uint16_t slot_preset(uint8_t slot) { return (uint16_t)(CLIP_PRESET_BASE + slot); }
static inline uint8_t  slot_oscs(const clip_slot_t *s) { return clip_channels(s->stereo); }

static inline uint32_t slot_tag(uint8_t slot, start_tag_t tag)
{
    return SEQ_CLIP_TAG_BASE + START_TAGS_PER_SLOT * slot + tag;
}

static bool slot_allocated(uint8_t slot)
{
    return clip_player_slot_state(slot) == CLIP_SLOT_ALLOCATED;
}

uint32_t clip_player_amy_us_per_tick(uint16_t bpm)
{
    if (bpm == 0) bpm = FALLBACK_BPM;
    uint32_t us_per_tick = (uint32_t)((float)US_PER_MINUTE / ((float)bpm * (float)AMY_SEQUENCER_PPQ));
    return us_per_tick < AMY_MIN_US_PER_TICK ? AMY_MIN_US_PER_TICK : us_per_tick;
}

static float playback_freq(const clip_slot_t *s, uint32_t us_per_tick)
{
    if (s->tempo_mode != CLIP_TEMPO_VARI || us_per_tick == s->recorded_us_per_tick) {
        return AMY_EXACT_RATE_FREQ;
    }
    return AMY_EXACT_RATE_FREQ * (float)s->recorded_us_per_tick / (float)us_per_tick;
}

static float slot_gain(const clip_slot_t *s)
{
    return s->unmuted ? (float)s->level_pct / 100.0f : 0.0f;
}

static void push_gain(uint8_t slot)
{
    const clip_slot_t *s = &s_slot[slot];
    for (uint8_t osc = 0; osc < slot_oscs(s); osc++) {
        amy_event *e = amy_helpers_event_begin();
        e->synth = slot_synth(slot);
        e->osc   = osc;
        e->amp_coefs[COEF_CONST] = slot_gain(s);
        amy_helpers_event_send_unscheduled(e);
    }
}

static void push_playback_freq(uint8_t slot, uint32_t us_per_tick)
{
    const clip_slot_t *s = &s_slot[slot];
    for (uint8_t osc = 0; osc < slot_oscs(s); osc++) {
        amy_event *e = amy_helpers_event_begin();
        e->synth = slot_synth(slot);
        e->osc   = osc;
        e->freq_coefs[COEF_CONST] = playback_freq(s, us_per_tick);
        amy_helpers_event_send_unscheduled(e);
    }
}

static void define_instrument(uint8_t slot)
{
    const clip_slot_t *s = &s_slot[slot];
    amy_event *e = amy_helpers_event_begin();
    e->synth          = slot_synth(slot);
    e->num_voices     = 1;
    e->oscs_per_voice = slot_oscs(s);
    e->synth_flags    = 0;
    e->bus            = FX_BUS_CLIPS;
    amy_helpers_event_send_unscheduled(e);
}

static void configure_oscs(uint8_t slot)
{
    const clip_slot_t *s = &s_slot[slot];
    for (uint8_t osc = 0; osc < slot_oscs(s); osc++) {
        amy_event *e = amy_helpers_event_begin();
        e->synth  = slot_synth(slot);
        e->osc    = osc;
        e->preset = (int16_t)slot_preset(slot);
        e->mode   = PCM_LOOP_FOREVER;
        e->amp_coefs[COEF_CONST] = slot_gain(s);
        if (!s->stereo) {
            e->wave = PCM;
        } else if (osc == RIGHT_OSC) {
            e->wave = PCM_RIGHT;
            e->pan_coefs[COEF_CONST] = 1.0f;
        } else {
            e->wave = PCM_LEFT;
            e->pan_coefs[COEF_CONST] = 0.0f;
            e->chained_osc = RIGHT_OSC;
        }
        amy_helpers_event_send_unscheduled(e);
    }
}

static void reset_oscs(uint8_t slot)
{
    const clip_slot_t *s = &s_slot[slot];
    for (uint8_t osc = 0; osc < slot_oscs(s); osc++) {
        amy_event *e = amy_helpers_event_begin();
        e->synth     = slot_synth(slot);
        e->reset_osc = osc;
        amy_helpers_event_send_unscheduled(e);
    }
}

static void cancel_tag(uint8_t slot, start_tag_t tag)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth               = slot_synth(slot);
    e->ticks[TICKS_TAG]    = slot_tag(slot, tag);
    e->ticks[TICKS_TICK]   = 0;
    e->ticks[TICKS_PERIOD] = 0;
    amy_helpers_event_send(e);
}

static void cancel_scheduled_start(uint8_t slot)
{
    cancel_tag(slot, RIGHT_OSC_SETUP_TAG);
    cancel_tag(slot, NOTE_ON_TAG);
}

static start_params_t start_params(const clip_slot_t *s, uint32_t ticks_into_loop)
{
    uint32_t us_per_tick = clip_player_amy_us_per_tick(sequencer_core_get_bpm());
    uint32_t start_frame = (s->loop_ticks != 0)
        ? (uint32_t)(((uint64_t)ticks_into_loop * s->loop_frames) / s->loop_ticks) : 0;
    bool stretch = s->tempo_mode == CLIP_TEMPO_STRETCH && us_per_tick != s->recorded_us_per_tick;
    return (start_params_t){
        .trigger_phase = (float)start_frame / (float)(1u << AMY_PCM_INDEX_BITS),
        .fit_ticks     = stretch ? (float)(s->loop_ticks - ticks_into_loop) : AMY_FIT_TICKS_OFF,
        .freq          = playback_freq(s, us_per_tick),
    };
}

static void send_at_tick(amy_event *e, const start_params_t *params, uint32_t tag, uint32_t tick)
{
    e->trigger_phase          = params->trigger_phase;
    e->fit_ticks              = params->fit_ticks;
    e->freq_coefs[COEF_CONST] = params->freq;
    e->ticks[TICKS_TAG]       = tag;
    e->ticks[TICKS_TICK]      = tick;
    e->ticks[TICKS_PERIOD]    = 0;
    amy_helpers_event_send(e);
}

static void schedule_start_inside_loop(uint8_t slot, uint32_t tick, uint32_t ticks_into_loop)
{
    clip_slot_t *s = &s_slot[slot];
    const start_params_t params = start_params(s, ticks_into_loop);

    if (s->stereo) {
        amy_event *setup = amy_helpers_event_begin();
        setup->synth = slot_synth(slot);
        setup->osc   = RIGHT_OSC;
        send_at_tick(setup, &params, slot_tag(slot, RIGHT_OSC_SETUP_TAG), tick);
    }
    amy_event *note_on = amy_helpers_event_begin();
    note_on->synth    = slot_synth(slot);
    note_on->velocity = 1.0f;
    send_at_tick(note_on, &params, slot_tag(slot, NOTE_ON_TAG), tick);

    s->running    = true;
    s->start_tick = tick;
}

static void reschedule_start_in_phase(uint8_t slot, uint32_t tick)
{
    const clip_slot_t *s = &s_slot[slot];
    cancel_scheduled_start(slot);
    uint32_t ticks_into_loop = (s->loop_ticks != 0) ? (tick - s->frame_zero_tick) % s->loop_ticks : 0;
    schedule_start_inside_loop(slot, tick, ticks_into_loop);
}

void clip_player_schedule_start(uint8_t slot, uint32_t tick)
{
    if (slot >= CLIP_SLOT_COUNT) return;
    cancel_scheduled_start(slot);
    s_slot[slot].frame_zero_tick = tick;
    schedule_start_inside_loop(slot, tick, 0);
}

static bool next_bar_while_playing(uint32_t *tick)
{
    *tick = sequencer_core_next_bar_tick();
    return *tick != SEQ_TICK_NOW;
}

static void restart_at_next_bar(uint8_t slot)
{
    uint32_t next_bar;
    if (next_bar_while_playing(&next_bar)) reschedule_start_in_phase(slot, next_bar);
}

void clip_player_params_default(clip_player_params_t *out)
{
    *out = (clip_player_params_t){ .level_pct = 100, .tempo_mode = CLIP_TEMPO_STRETCH };
}

void clip_player_init(void)
{
    clip_player_params_t defaults;
    clip_player_params_default(&defaults);
    for (uint8_t i = 0; i < CLIP_SLOT_COUNT; i++) {
        atomic_store_explicit(&s_slot[i].state, CLIP_SLOT_EMPTY, memory_order_relaxed);
        atomic_store_explicit(&s_slot[i].resync_requested, false, memory_order_relaxed);
        s_slot[i].unmuted    = true;
        s_slot[i].level_pct  = defaults.level_pct;
        s_slot[i].tempo_mode = defaults.tempo_mode;
        s_slot[i].base_osc   = OSC_UNRESOLVED;
    }
    s_bus_active       = false;
    s_last_checked_bar = 0;
}

clip_tempo_mode_t clip_player_get_tempo_mode(uint8_t slot)
{
    return slot < CLIP_SLOT_COUNT ? s_slot[slot].tempo_mode : CLIP_TEMPO_STRETCH;
}

void clip_player_set_tempo_mode(uint8_t slot, clip_tempo_mode_t mode)
{
    if (slot >= CLIP_SLOT_COUNT) return;
    clip_slot_t *s = &s_slot[slot];
    if (s->tempo_mode == mode) return;
    s->tempo_mode = mode;
    if (slot_allocated(slot) && s->running) restart_at_next_bar(slot);
}

void clip_player_on_tempo_change(uint16_t bpm)
{
    uint32_t us_per_tick = clip_player_amy_us_per_tick(bpm);
    for (uint8_t i = 0; i < CLIP_SLOT_COUNT; i++) {
        const clip_slot_t *s = &s_slot[i];
        if (!slot_allocated(i) || !s->running) continue;
        if (s->tempo_mode == CLIP_TEMPO_VARI) {
            push_playback_freq(i, us_per_tick);
        } else {
            restart_at_next_bar(i);
        }
    }
}

clip_slot_state_t clip_player_slot_state(uint8_t slot)
{
    if (slot >= CLIP_SLOT_COUNT) return CLIP_SLOT_EMPTY;
    return atomic_load_explicit(&s_slot[slot].state, memory_order_acquire);
}

uint32_t clip_player_pool_bytes_used(void)
{
    uint32_t used = 0;
    for (uint8_t i = 0; i < CLIP_SLOT_COUNT; i++) {
        if (clip_player_slot_state(i) != CLIP_SLOT_EMPTY) used += s_slot[i].bytes;
    }
    return used;
}

bool clip_player_get_unmuted(uint8_t slot)
{
    return slot < CLIP_SLOT_COUNT ? s_slot[slot].unmuted : false;
}

void clip_player_set_unmuted(uint8_t slot, bool unmuted)
{
    if (slot >= CLIP_SLOT_COUNT) return;
    clip_slot_t *s = &s_slot[slot];
    if (s->unmuted == unmuted) return;
    s->unmuted = unmuted;
    if (!slot_allocated(slot)) return;
    if (unmuted && !s->running) {
        uint32_t next_bar;
        if (!next_bar_while_playing(&next_bar)) return;
        configure_oscs(slot);
        reschedule_start_in_phase(slot, next_bar);
        return;
    }
    push_gain(slot);
}

uint8_t clip_player_get_level(uint8_t slot)
{
    return slot < CLIP_SLOT_COUNT ? s_slot[slot].level_pct : 0;
}

void clip_player_set_level(uint8_t slot, uint8_t pct)
{
    if (slot >= CLIP_SLOT_COUNT) return;
    if (pct > 100) pct = 100;
    clip_slot_t *s = &s_slot[slot];
    if (s->level_pct == pct) return;
    s->level_pct = pct;
    if (slot_allocated(slot)) push_gain(slot);
}

static void stop_playback(uint8_t slot)
{
    cancel_scheduled_start(slot);
    reset_oscs(slot);
    s_slot[slot].running = false;
}

void clip_player_begin_clearing(uint8_t slot)
{
    clip_slot_t *s = &s_slot[slot];
    if (!slot_allocated(slot)) return;
    stop_playback(slot);
    s->base_osc = OSC_UNRESOLVED;
    atomic_store_explicit(&s->resync_requested, false, memory_order_relaxed);
    atomic_store_explicit(&s->blocks_until_unload, BLOCKS_UNTIL_OSCS_RELEASE_PRESET, memory_order_relaxed);
    atomic_store_explicit(&s->state, CLIP_SLOT_CLEARING, memory_order_release);
}

void clip_player_clear(uint8_t slot)
{
    if (slot >= CLIP_SLOT_COUNT) return;
    bool being_recorded = clip_bounce_get_state() != CLIP_BOUNCE_IDLE && clip_bounce_target_slot() == slot;
    if (being_recorded) {
        clip_bounce_cancel();
        return;
    }
    clip_player_begin_clearing(slot);
}

void clip_player_on_transport(bool playing)
{
    if (!playing) {
        clip_bounce_cancel();
        for (uint8_t i = 0; i < CLIP_SLOT_COUNT; i++) {
            if (slot_allocated(i)) stop_playback(i);
        }
        return;
    }
    uint32_t next_bar;
    if (!next_bar_while_playing(&next_bar)) return;
    for (uint8_t i = 0; i < CLIP_SLOT_COUNT; i++) {
        if (!slot_allocated(i) || !s_slot[i].unmuted) continue;
        configure_oscs(i);
        reschedule_start_in_phase(i, next_bar);
    }
}

uint8_t clip_player_first_empty_slot(void)
{
    for (uint8_t i = 0; i < CLIP_SLOT_COUNT; i++) {
        if (clip_player_slot_state(i) == CLIP_SLOT_EMPTY) return i;
    }
    return CLIP_SLOT_NONE;
}

static void set_slot_length(clip_slot_t *s, const clip_length_t *length)
{
    s->bytes       = clip_length_bytes(length, s->stereo);
    s->loop_frames = length->loop_frames;
    s->loop_ticks  = (uint32_t)length->bars * SEQ_TICKS_PER_BAR;
}

bool clip_player_shrink_slot_in_place(uint8_t slot, const clip_length_t *length)
{
    if (slot >= CLIP_SLOT_COUNT || !slot_allocated(slot)) return false;
    amy_grab_lock();
    bool shrunk = pcm_shrink_preset(slot_preset(slot), length->block_padded_frames);
    amy_release_lock();
    if (shrunk) set_slot_length(&s_slot[slot], length);
    return shrunk;
}

static void resync_drifted_slots(void)
{
    for (uint8_t i = 0; i < CLIP_SLOT_COUNT; i++) {
        clip_slot_t *s = &s_slot[i];
        if (!atomic_load_explicit(&s->resync_requested, memory_order_acquire)) continue;
        atomic_store_explicit(&s->resync_requested, false, memory_order_relaxed);
        if (!slot_allocated(i) || !s->running) continue;
        ESP_LOGI(TAG, "slot %u: re-anchor", (unsigned)i);
        restart_at_next_bar(i);
    }
}

static void set_clip_bus_active(bool active)
{
    if (s_bus_active == active) return;
    s_bus_active = active;
    fx_bus_set_clips_loaded(active);
    amy_fx_push_bus(FX_BUS_CLIPS);
}

void clip_player_service(void)
{
    resync_drifted_slots();
    if (!s_bus_active) return;
    for (uint8_t i = 0; i < CLIP_SLOT_COUNT; i++) {
        if (clip_player_slot_state(i) != CLIP_SLOT_EMPTY) return;
    }
    set_clip_bus_active(false);
}

void clip_player_check_drift_after_amy_update(void)
{
    uint32_t now = amy_global.sequencer_tick_count;
    uint32_t bar = now / SEQ_TICKS_PER_BAR;
    if (bar == s_last_checked_bar) return;
    s_last_checked_bar = bar;

    for (uint8_t i = 0; i < CLIP_SLOT_COUNT; i++) {
        clip_slot_t *s = &s_slot[i];
        if (atomic_load_explicit(&s->state, memory_order_acquire) != CLIP_SLOT_ALLOCATED) continue;
        if (!s->running || !s->unmuted || s->loop_ticks == 0) continue;
        bool start_pending = (int32_t)(now - s->start_tick) < 0;
        if (start_pending) continue;
        if (atomic_load_explicit(&s->resync_requested, memory_order_relaxed)) continue;

        if (s->base_osc == OSC_UNRESOLVED) {
            uint16_t voices[MAX_VOICES_PER_INSTRUMENT];
            uint16_t base_osc = 0;
            if (instrument_get_num_voices(slot_synth(i), voices) < 1) continue;
            if (!amy_voice_base_osc(voices[0], &base_osc)) continue;
            s->base_osc = base_osc;
        }
        uint32_t expected_frame = (uint32_t)(((uint64_t)((now - s->frame_zero_tick) % s->loop_ticks)
                                              * s->loop_frames) / s->loop_ticks);
        uint32_t actual_frame = pcm_osc_frame(s->base_osc);
        if (actual_frame >= s->loop_frames) actual_frame -= s->loop_frames;
        uint32_t drift = (actual_frame > expected_frame) ? actual_frame - expected_frame
                                                         : expected_frame - actual_frame;
        uint32_t drift_across_seam = s->loop_frames - drift;
        if (drift > drift_across_seam) drift = drift_across_seam;
        if (drift > DRIFT_TOLERANCE_FRAMES) {
            atomic_store_explicit(&s->resync_requested, true, memory_order_release);
        }
    }
}

int16_t *clip_player_allocate_slot(uint8_t slot, const clip_length_t *length, bool stereo,
                                   uint32_t recorded_us_per_tick)
{
    if (slot >= CLIP_SLOT_COUNT) return NULL;
    if (clip_player_slot_state(slot) != CLIP_SLOT_EMPTY) return NULL;
    clip_slot_t *s = &s_slot[slot];
    uint8_t channels = clip_channels(stereo);

    amy_grab_lock();
    int16_t *samples = pcm_load(slot_preset(slot), length->block_padded_frames, AMY_SAMPLE_RATE, channels,
                                ROOT_NOTE_IGNORED_WITHOUT_MIDI_NOTE, 0, length->loop_frames);
    if (samples != NULL) {
        memset(samples, 0, clip_length_bytes(length, stereo));
    }
    amy_release_lock();
    if (samples == NULL) {
        ESP_LOGW(TAG, "slot %u: no RAM for %lu frames x%u", (unsigned)slot,
                 (unsigned long)length->block_padded_frames, (unsigned)channels);
        return NULL;
    }

    s->stereo               = stereo;
    s->recorded_us_per_tick = recorded_us_per_tick;
    s->running              = false;
    s->base_osc             = OSC_UNRESOLVED;
    set_slot_length(s, length);
    atomic_store_explicit(&s->resync_requested, false, memory_order_relaxed);
    atomic_store_explicit(&s->state, CLIP_SLOT_ALLOCATED, memory_order_release);

    define_instrument(slot);
    configure_oscs(slot);
    set_clip_bus_active(true);
    ESP_LOGI(TAG, "slot %u: %u bars %s, %lu KB", (unsigned)slot, (unsigned)length->bars,
             stereo ? "stereo" : "mono", (unsigned long)(s->bytes / 1024u));
    return samples;
}

void clip_player_unload_cleared_after_amy_update(void)
{
    for (uint8_t i = 0; i < CLIP_SLOT_COUNT; i++) {
        clip_slot_t *s = &s_slot[i];
        if (atomic_load_explicit(&s->state, memory_order_acquire) != CLIP_SLOT_CLEARING) continue;
        uint8_t blocks_left = atomic_load_explicit(&s->blocks_until_unload, memory_order_relaxed);
        if (blocks_left > 0) {
            atomic_store_explicit(&s->blocks_until_unload, (uint8_t)(blocks_left - 1), memory_order_relaxed);
            continue;
        }
        amy_grab_lock();
        pcm_unload_preset(slot_preset(i));
        amy_release_lock();
        s->bytes = 0;
        atomic_store_explicit(&s->state, CLIP_SLOT_EMPTY, memory_order_release);
    }
}

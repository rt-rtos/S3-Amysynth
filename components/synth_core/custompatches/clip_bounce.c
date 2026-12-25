#include "custompatches/clip_bounce.h"

#include <stdatomic.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "fx_bus.h"
#include "amy_fx.h"
#include "sequencer_core.h"
#include "seq_core_config.h"
#include "custompatches/clip_player.h"
#include "custompatches/drone_core.h"
#include "arp_core.h"
#include "drop_core.h"
#include "project/project_snapshot.h"

static const char *TAG = "clip_bounce";

_Static_assert(AMY_NCHANS == 2, "the capture converts a stereo bus sum");
_Static_assert(SEQ_MAX_LAYERS <= 8 * sizeof(clip_replaced_layers_mask_t), "one bit per layer");

#define CLIP_BOUNCE_POOL_KB 1536u
#define DEFAULT_MAX_BARS    4
#define MIN_STOP_LEAD_TICKS 4u
#define TICKS_PER_BEAT      (SEQ_TICKS_PER_BAR / 4u)
#define US_PER_SECOND       1000000ull

#define BLOCKS_TO_APPLY_STOP 3u
_Static_assert(MIN_STOP_LEAD_TICKS * US_PER_MINUTE / (SEQ_MAX_BPM * AMY_SEQUENCER_PPQ)
                   >= BLOCKS_TO_APPLY_STOP * AMY_BLOCK_US,
               "the shrink, the new end tick and its note-on must be through before the bar line");

static clip_bounce_settings_t s_next_settings;

static _Atomic(clip_bounce_state_t) s_state = CLIP_BOUNCE_IDLE;
static _Atomic uint32_t s_loop_frames_written;
static _Atomic uint32_t s_tail_frames_folded;
static _Atomic bool s_tempo_changed;
static _Atomic bool s_undo_requested;

static uint8_t s_take_slot;
static uint8_t s_take_bars;
static bool s_take_stereo;
static clip_sources_after_t s_take_sources_after;
static bool s_take_stop_pending;
static uint32_t s_take_start_tick;
static uint32_t s_take_period_ticks;
static uint32_t s_take_us_per_tick;
static _Atomic uint32_t s_take_end_tick;
static _Atomic uint32_t s_take_loop_frames;
static _Atomic uint32_t s_take_block_padded_frames;
static _Atomic uint32_t s_take_tail_frames;
static int16_t *s_preset_samples;

typedef struct {
    uint8_t *data;
    size_t   len;
} encoded_session_t;
static encoded_session_t s_source_session_by_slot[CLIP_SLOT_COUNT];

static struct {
    bool    valid;
    bool    sources_were_cleared;
    uint8_t slot;
    uint8_t layer_count;
    uint8_t mute_masks[SEQ_MAX_LAYERS];
    bool    arp_enabled;
    bool    drone_enabled;
    bool    drop_enabled;
} s_undo;

static SAMPLE s_block_sum[AMY_NCHANS * AMY_BLOCK_SIZE];

static void free_source_session(uint8_t slot)
{
    heap_caps_free(s_source_session_by_slot[slot].data);
    s_source_session_by_slot[slot] = (encoded_session_t){ 0 };
}

static void free_source_sessions_of_unloaded_clips(void)
{
    for (uint8_t i = 0; i < CLIP_SLOT_COUNT; i++) {
        if (clip_player_slot_state(i) != CLIP_SLOT_ALLOCATED) free_source_session(i);
    }
}

static bool save_source_session(uint8_t slot)
{
    free_source_session(slot);
    uint8_t *buf = heap_caps_malloc(PROJECT_SNAPSHOT_MAX_LEN, MALLOC_CAP_SPIRAM);
    if (buf == NULL) return false;
    size_t len = project_snapshot_encode(buf, PROJECT_SNAPSHOT_MAX_LEN);
    if (len == 0) {
        heap_caps_free(buf);
        return false;
    }
    uint8_t *shrunk = heap_caps_realloc(buf, len, MALLOC_CAP_SPIRAM);
    s_source_session_by_slot[slot] = (encoded_session_t){ .data = shrunk ? shrunk : buf, .len = len };
    return true;
}

static uint32_t us_per_tick_now(void)
{
    uint32_t us_per_tick = amy_global.us_per_tick;
    if (us_per_tick != 0) return us_per_tick;
    return clip_player_amy_us_per_tick(sequencer_core_get_bpm());
}

static uint32_t frames_for_ticks(uint32_t ticks, uint32_t us_per_tick)
{
    uint64_t frames_times_us = (uint64_t)ticks * us_per_tick * AMY_SAMPLE_RATE;
    return (uint32_t)((frames_times_us + US_PER_SECOND / 2u) / US_PER_SECOND);
}

static uint32_t round_up_to_block(uint32_t frames)
{
    return (frames + AMY_BLOCK_SIZE - 1u) / AMY_BLOCK_SIZE * AMY_BLOCK_SIZE;
}

static clip_length_t clip_length(uint8_t bars, uint32_t us_per_tick)
{
    uint32_t loop_frames = frames_for_ticks((uint32_t)bars * SEQ_TICKS_PER_BAR, us_per_tick);
    return (clip_length_t){
        .bars                = bars,
        .loop_frames         = loop_frames,
        .block_padded_frames = round_up_to_block(loop_frames),
    };
}

static uint8_t pattern_period_bars(void)
{
    uint8_t bars = sequencer_core_pattern_period_bars();
    if (bars == 0) bars = 1;
    if (bars > CLIP_BOUNCE_MAX_BARS) bars = CLIP_BOUNCE_MAX_BARS;
    return bars;
}

static uint8_t round_up_to_whole_periods(uint8_t max_bars, uint8_t period_bars)
{
    uint32_t bars = ((uint32_t)max_bars + period_bars - 1u) / period_bars * period_bars;
    if (bars > CLIP_BOUNCE_MAX_BARS) bars = (CLIP_BOUNCE_MAX_BARS / period_bars) * period_bars;
    if (bars < period_bars) bars = period_bars;
    return (uint8_t)bars;
}

static uint32_t tail_frames_for(clip_tail_t tail, uint32_t us_per_tick, uint32_t loop_frames)
{
    uint32_t tail_frames = 0;
    if (tail == CLIP_TAIL_BEAT)     tail_frames = frames_for_ticks(TICKS_PER_BEAT, us_per_tick);
    else if (tail == CLIP_TAIL_BAR) tail_frames = frames_for_ticks(SEQ_TICKS_PER_BAR, us_per_tick);
    if (tail_frames > loop_frames / 2u) tail_frames = loop_frames / 2u;
    return tail_frames;
}

void clip_bounce_settings_default(clip_bounce_settings_t *out)
{
    *out = (clip_bounce_settings_t){ .max_bars = DEFAULT_MAX_BARS, .stereo = false,
                                     .tail = CLIP_TAIL_BAR, .sources_after = CLIP_SOURCES_MUTED };
}

void clip_bounce_init(void)
{
    clip_bounce_settings_default(&s_next_settings);
    atomic_store_explicit(&s_state, CLIP_BOUNCE_IDLE, memory_order_relaxed);
    atomic_store_explicit(&s_loop_frames_written, 0, memory_order_relaxed);
    atomic_store_explicit(&s_tail_frames_folded, 0, memory_order_relaxed);
    atomic_store_explicit(&s_tempo_changed, false, memory_order_relaxed);
    atomic_store_explicit(&s_undo_requested, false, memory_order_relaxed);
    s_undo.valid = false;
}

clip_bounce_state_t clip_bounce_get_state(void)
{
    return atomic_load_explicit(&s_state, memory_order_acquire);
}

void clip_bounce_get_settings(clip_bounce_settings_t *out)
{
    if (out) *out = s_next_settings;
}

const uint8_t clip_bounce_max_bars_choices[CLIP_BOUNCE_MAX_BARS_CHOICE_COUNT] = {
    1, 2, 4, 8, CLIP_BOUNCE_MAX_BARS
};

static bool is_offered_max_bars(uint8_t bars)
{
    for (uint8_t i = 0; i < CLIP_BOUNCE_MAX_BARS_CHOICE_COUNT; i++) {
        if (clip_bounce_max_bars_choices[i] == bars) return true;
    }
    return false;
}

void clip_bounce_set_settings(const clip_bounce_settings_t *settings)
{
    if (!settings) return;
    s_next_settings.max_bars = is_offered_max_bars(settings->max_bars) ? settings->max_bars : DEFAULT_MAX_BARS;
    s_next_settings.stereo = settings->stereo;
    s_next_settings.tail = (settings->tail > CLIP_TAIL_BAR) ? CLIP_TAIL_BAR : settings->tail;
    s_next_settings.sources_after = (settings->sources_after > CLIP_SOURCES_CLEARED) ? CLIP_SOURCES_MUTED
                                                                                     : settings->sources_after;
}

uint32_t clip_bounce_bytes_for(const clip_bounce_settings_t *settings)
{
    if (!settings) return 0;
    uint8_t bars = round_up_to_whole_periods(settings->max_bars, pattern_period_bars());
    clip_length_t length = clip_length(bars, us_per_tick_now());
    return clip_length_bytes(&length, settings->stereo);
}

bool clip_bounce_fits(const clip_bounce_settings_t *settings)
{
    uint64_t total = (uint64_t)clip_player_pool_bytes_used() + clip_bounce_bytes_for(settings);
    return total <= (uint64_t)CLIP_BOUNCE_POOL_KB * 1024u;
}

static void set_take_length(const clip_length_t *length)
{
    atomic_store_explicit(&s_take_loop_frames, length->loop_frames, memory_order_relaxed);
    atomic_store_explicit(&s_take_block_padded_frames, length->block_padded_frames, memory_order_release);
}

static void set_tail_length(clip_tail_t tail, uint32_t loop_frames)
{
    atomic_store_explicit(&s_take_tail_frames, tail_frames_for(tail, s_take_us_per_tick, loop_frames),
                          memory_order_relaxed);
}

static void hand_over_to_clip_at(uint32_t end_tick)
{
    atomic_store_explicit(&s_take_end_tick, end_tick, memory_order_release);
    clip_player_schedule_start(s_take_slot, end_tick);
    sequencer_core_block_events_from(end_tick);
}

bool clip_bounce_start(uint8_t slot)
{
    if (clip_bounce_get_state() != CLIP_BOUNCE_IDLE) return false;
    if (slot >= CLIP_SLOT_COUNT) return false;
    if (clip_player_slot_state(slot) != CLIP_SLOT_EMPTY) return false;

    uint8_t  period_bars  = pattern_period_bars();
    uint32_t period_ticks = (uint32_t)period_bars * SEQ_TICKS_PER_BAR;
    uint32_t start_tick   = sequencer_core_next_period_tick(period_ticks);
    bool transport_stopped = start_tick == SEQ_TICK_NOW;
    if (transport_stopped) return false;
    uint32_t us_per_tick = amy_global.us_per_tick;
    if (us_per_tick == 0) return false;
    const clip_bounce_settings_t settings = s_next_settings;
    if (!clip_bounce_fits(&settings)) return false;

    uint8_t bars = round_up_to_whole_periods(settings.max_bars, period_bars);
    const clip_length_t length = clip_length(bars, us_per_tick);
    int16_t *samples = clip_player_allocate_slot(slot, &length, settings.stereo, us_per_tick);
    if (samples == NULL) return false;

    uint32_t end_tick    = start_tick + (uint32_t)bars * SEQ_TICKS_PER_BAR;
    s_take_slot          = slot;
    s_take_bars          = bars;
    s_take_stereo        = settings.stereo;
    s_take_sources_after = settings.sources_after;
    s_take_stop_pending  = false;
    s_take_start_tick    = start_tick;
    s_take_period_ticks  = period_ticks;
    s_take_us_per_tick   = us_per_tick;
    s_preset_samples     = samples;
    set_take_length(&length);
    set_tail_length(settings.tail, length.loop_frames);
    atomic_store_explicit(&s_loop_frames_written, 0, memory_order_relaxed);
    atomic_store_explicit(&s_tail_frames_folded, 0, memory_order_relaxed);
    atomic_store_explicit(&s_tempo_changed, false, memory_order_relaxed);
    hand_over_to_clip_at(end_tick);
    atomic_store_explicit(&s_state, CLIP_BOUNCE_ARMED, memory_order_release);
    ESP_LOGI(TAG, "start: slot %u, up to %u bars (period %u), ticks %lu..%lu",
             (unsigned)slot, (unsigned)bars, (unsigned)period_bars,
             (unsigned long)start_tick, (unsigned long)end_tick);
    return true;
}

static uint32_t next_stop_tick(uint32_t now)
{
    uint32_t periods = (now - s_take_start_tick) / s_take_period_ticks + 1u;
    uint32_t stop_tick = s_take_start_tick + periods * s_take_period_ticks;
    if (stop_tick - now < MIN_STOP_LEAD_TICKS) stop_tick += s_take_period_ticks;
    return stop_tick;
}

bool clip_bounce_stop(void)
{
    if (clip_bounce_get_state() != CLIP_BOUNCE_RECORDING) return false;
    if (s_take_stop_pending) return true;
    uint32_t end_tick = next_stop_tick(amy_global.sequencer_tick_count);
    s_take_stop_pending = true;
    if (end_tick >= atomic_load_explicit(&s_take_end_tick, memory_order_relaxed)) return true;

    const clip_length_t reserved = clip_length(s_take_bars, s_take_us_per_tick);
    uint8_t bars = (uint8_t)((end_tick - s_take_start_tick) / SEQ_TICKS_PER_BAR);
    const clip_length_t recorded = clip_length(bars, s_take_us_per_tick);
    const clip_tail_t tail_chosen_at_stop = s_next_settings.tail;
    set_tail_length(tail_chosen_at_stop, recorded.loop_frames);
    /* Bounds first, then the shrink frees the rest. A block the render task is writing against the old bound
     * still lands inside: the new end is MIN_STOP_LEAD_TICKS ahead of the write position. */
    set_take_length(&recorded);
    if (!clip_player_shrink_slot_in_place(s_take_slot, &recorded)) {
        ESP_LOGW(TAG, "trim failed; keeping the reservation");
        set_take_length(&reserved);
        return true;
    }
    s_take_bars = bars;
    hand_over_to_clip_at(end_tick);
    ESP_LOGI(TAG, "stop: %u bars, end tick %lu", (unsigned)bars, (unsigned long)end_tick);
    return true;
}

void clip_bounce_cancel(void)
{
    if (clip_bounce_get_state() == CLIP_BOUNCE_IDLE) return;
    atomic_store_explicit(&s_state, CLIP_BOUNCE_IDLE, memory_order_release);
    sequencer_core_unblock_events();
    clip_player_begin_clearing(s_take_slot);
    ESP_LOGI(TAG, "cancelled");
}

void clip_bounce_request_undo(void)
{
    atomic_store_explicit(&s_undo_requested, true, memory_order_release);
}

void clip_bounce_discard_undo(void)
{
    atomic_store_explicit(&s_undo_requested, false, memory_order_relaxed);
    s_undo.valid = false;
    free_source_sessions_of_unloaded_clips();
}

void clip_bounce_on_layer_deleted(uint8_t deleted_layer)
{
    if (deleted_layer >= s_undo.layer_count) return;
    s_undo.layer_count--;
    for (uint8_t i = deleted_layer; i < s_undo.layer_count; i++) {
        s_undo.mute_masks[i] = s_undo.mute_masks[i + 1];
    }
}

static clip_replaced_layers_mask_t all_layers_mask(void)
{
    return (clip_replaced_layers_mask_t)((1u << sequencer_core_get_num_layers()) - 1u);
}

static bool restore_cleared_sources(uint8_t slot)
{
    const encoded_session_t *session = &s_source_session_by_slot[slot];
    return project_snapshot_restore_bounced_sources(session->data, session->len);
}

static void restore_muted_sources(void)
{
    uint8_t masks[SEQ_MAX_LAYERS];
    sequencer_core_get_mute_masks(masks);
    for (uint8_t i = 0; i < s_undo.layer_count; i++) masks[i] = s_undo.mute_masks[i];
    sequencer_core_set_mute_masks(masks);
    arp_set_enabled(s_undo.arp_enabled);
    drone_set_enabled(s_undo.drone_enabled);
    drop_set_enabled(s_undo.drop_enabled);
}

static clip_replaced_layers_mask_t undo_last_bounce(void)
{
    if (!s_undo.valid || clip_bounce_get_state() != CLIP_BOUNCE_IDLE) return 0;
    uint8_t slot = s_undo.slot;
    if (s_undo.sources_were_cleared) {
        if (!restore_cleared_sources(slot)) {
            ESP_LOGW(TAG, "undo failed; the clip stays");
            return 0;
        }
    } else {
        restore_muted_sources();
    }
    free_source_session(slot);
    s_undo.valid = false;
    clip_player_clear(slot);
    ESP_LOGI(TAG, "undo: slot %u", (unsigned)slot);
    return all_layers_mask();
}

uint8_t clip_bounce_target_slot(void)     { return s_take_slot; }
uint8_t clip_bounce_bars_total(void)      { return s_take_bars; }
bool    clip_bounce_stop_is_pending(void) { return s_take_stop_pending; }

uint8_t clip_bounce_bars_done(void)
{
    if (clip_bounce_get_state() != CLIP_BOUNCE_RECORDING || s_take_bars == 0) return 0;
    uint32_t frames_per_bar = atomic_load_explicit(&s_take_loop_frames, memory_order_relaxed) / s_take_bars;
    if (frames_per_bar == 0) return 0;
    return (uint8_t)(atomic_load_explicit(&s_loop_frames_written, memory_order_relaxed) / frames_per_bar);
}

static void remember_sources_for_undo(clip_sources_after_t after)
{
    s_undo.layer_count          = sequencer_core_get_num_layers();
    sequencer_core_get_mute_masks(s_undo.mute_masks);
    s_undo.arp_enabled          = arp_get_enabled();
    s_undo.drone_enabled        = drone_get_enabled();
    s_undo.drop_enabled         = drop_get_enabled();
    s_undo.slot                 = s_take_slot;
    s_undo.sources_were_cleared = after == CLIP_SOURCES_CLEARED;
    s_undo.valid                = true;
}

static void clear_all_patterns(void)
{
    uint8_t layers = sequencer_core_get_num_layers();
    for (uint8_t layer = 0; layer < layers; layer++) {
        for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
            sequencer_core_clear_track_pattern(layer, track);
        }
    }
}

static void replace_sources_with_clip(void)
{
    free_source_sessions_of_unloaded_clips();
    clip_sources_after_t after = s_take_sources_after;
    if (!save_source_session(s_take_slot)) {
        ESP_LOGW(TAG, "no RAM for the clip's session; the tracks are muted");
        after = CLIP_SOURCES_MUTED;
    }
    remember_sources_for_undo(after);
    if (after == CLIP_SOURCES_CLEARED) clear_all_patterns();
    else                               sequencer_core_mute_all_tracks();
    arp_set_enabled(false);
    drone_set_enabled(false);
    drop_set_enabled(false);
    sequencer_core_unblock_events();
    atomic_store_explicit(&s_state, CLIP_BOUNCE_IDLE, memory_order_release);
    ESP_LOGI(TAG, "slot %u committed", (unsigned)s_take_slot);
}

clip_replaced_layers_mask_t clip_bounce_service(void)
{
    if (atomic_load_explicit(&s_tempo_changed, memory_order_acquire)) {
        atomic_store_explicit(&s_tempo_changed, false, memory_order_relaxed);
        ESP_LOGW(TAG, "tempo changed during capture");
        clip_bounce_cancel();
        return 0;
    }
    clip_replaced_layers_mask_t replaced = 0;
    if (atomic_exchange_explicit(&s_undo_requested, false, memory_order_acquire)) {
        replaced = undo_last_bounce();
    }
    if (clip_bounce_get_state() != CLIP_BOUNCE_READY) return replaced;
    replace_sources_with_clip();
    return all_layers_mask();
}

void clip_bounce_bus_hook(uint16_t bus, SAMPLE *buf, uint16_t len)
{
    clip_bounce_state_t state = atomic_load_explicit(&s_state, memory_order_relaxed);
    if (state == CLIP_BOUNCE_IDLE || state == CLIP_BOUNCE_READY) return;
    const bool first_bus_of_block = bus == 0;
    if (first_bus_of_block) {
        uint32_t now = amy_global.sequencer_tick_count;
        if (state == CLIP_BOUNCE_ARMED) {
            if ((int32_t)(now - s_take_start_tick) < 0) return;
            state = CLIP_BOUNCE_RECORDING;
            atomic_store_explicit(&s_state, state, memory_order_release);
        }
        if (state == CLIP_BOUNCE_RECORDING) {
            if (amy_global.us_per_tick != s_take_us_per_tick) {
                atomic_store_explicit(&s_tempo_changed, true, memory_order_release);
                return;
            }
            if ((int32_t)(now - atomic_load_explicit(&s_take_end_tick, memory_order_acquire)) >= 0) {
                sequencer_core_kill_sequenced_voices_enqueue();
                state = CLIP_BOUNCE_TAIL;
                atomic_store_explicit(&s_state, state, memory_order_release);
            }
        }
    }
    if (state != CLIP_BOUNCE_RECORDING && state != CLIP_BOUNCE_TAIL) return;
    if (bus >= FX_BUS_CLIPS) return;

    int32_t start_gain, gain_step;
    amy_fx_predict_mixdown_gain_ramp((uint8_t)bus, &start_gain, &gain_step);
    uint32_t frames = len > AMY_BLOCK_SIZE ? AMY_BLOCK_SIZE : len;

    for (uint32_t ch = 0; ch < AMY_NCHANS; ch++) {
        const SAMPLE *in = buf + ch * len;
        SAMPLE *sum = s_block_sum + ch * AMY_BLOCK_SIZE;
        SAMPLE gain = start_gain;
        if (first_bus_of_block) {
            for (uint32_t i = 0; i < frames; i++) { gain += gain_step; sum[i] = MUL8_SS(gain, in[i]); }
        } else {
            for (uint32_t i = 0; i < frames; i++) { gain += gain_step; sum[i] += MUL8_SS(gain, in[i]); }
        }
    }
}

static inline int16_t sample_to_int16(SAMPLE v)
{
    int32_t clamped = S2L(v);
    if (clamped > SAMPLE_MAX)  clamped = SAMPLE_MAX;
    if (clamped < -SAMPLE_MAX) clamped = -SAMPLE_MAX;
    return (int16_t)clamped;
}

static inline int16_t add_saturated(int16_t a, int16_t b)
{
    int32_t sum = (int32_t)a + b;
    if (sum > SAMPLE_MAX)  return SAMPLE_MAX;
    if (sum < -SAMPLE_MAX) return -SAMPLE_MAX;
    return (int16_t)sum;
}

static inline SAMPLE mono_mix(SAMPLE left, SAMPLE right)
{
    return (left >> 1) + (right >> 1);
}

static void write_loop_block(uint32_t block_frames)
{
    uint32_t capacity = atomic_load_explicit(&s_take_block_padded_frames, memory_order_acquire);
    uint32_t written = atomic_load_explicit(&s_loop_frames_written, memory_order_relaxed);
    if (written >= capacity) return;
    uint32_t frames = block_frames;
    if (frames > capacity - written) frames = capacity - written;

    const SAMPLE *left = s_block_sum;
    const SAMPLE *right = s_block_sum + AMY_BLOCK_SIZE;
    if (s_take_stereo) {
        int16_t *dst = s_preset_samples + (size_t)written * 2u;
        for (uint32_t i = 0; i < frames; i++) {
            dst[i * 2u]      = sample_to_int16(left[i]);
            dst[i * 2u + 1u] = sample_to_int16(right[i]);
        }
    } else {
        int16_t *dst = s_preset_samples + written;
        for (uint32_t i = 0; i < frames; i++) {
            dst[i] = sample_to_int16(mono_mix(left[i], right[i]));
        }
    }
    atomic_store_explicit(&s_loop_frames_written, written + frames, memory_order_release);
}

static void fold_tail_block_into_loop_head(uint32_t block_frames)
{
    uint32_t tail_frames = atomic_load_explicit(&s_take_tail_frames, memory_order_relaxed);
    uint32_t folded = atomic_load_explicit(&s_tail_frames_folded, memory_order_relaxed);
    if (folded >= tail_frames) return;
    uint32_t frames = block_frames;
    if (frames > tail_frames - folded) frames = tail_frames - folded;

    const SAMPLE *left = s_block_sum;
    const SAMPLE *right = s_block_sum + AMY_BLOCK_SIZE;
    if (s_take_stereo) {
        int16_t *dst = s_preset_samples + (size_t)folded * 2u;
        for (uint32_t i = 0; i < frames; i++) {
            dst[i * 2u]      = add_saturated(dst[i * 2u],      sample_to_int16(left[i]));
            dst[i * 2u + 1u] = add_saturated(dst[i * 2u + 1u], sample_to_int16(right[i]));
        }
    } else {
        int16_t *dst = s_preset_samples + folded;
        for (uint32_t i = 0; i < frames; i++) {
            dst[i] = add_saturated(dst[i], sample_to_int16(mono_mix(left[i], right[i])));
        }
    }
    atomic_store_explicit(&s_tail_frames_folded, folded + frames, memory_order_release);
}

void clip_bounce_after_amy_update(const int16_t *synth_output_stereo, uint16_t frames)
{
    (void)synth_output_stereo;
    clip_player_unload_cleared_after_amy_update();
    clip_player_check_drift_after_amy_update();

    clip_bounce_state_t state = atomic_load_explicit(&s_state, memory_order_acquire);
    if (state != CLIP_BOUNCE_RECORDING && state != CLIP_BOUNCE_TAIL) return;
    uint32_t block_frames = frames;
    if (block_frames > AMY_BLOCK_SIZE) block_frames = AMY_BLOCK_SIZE;

    uint32_t written = atomic_load_explicit(&s_loop_frames_written, memory_order_relaxed);
    const bool loop_incomplete = written < atomic_load_explicit(&s_take_loop_frames, memory_order_acquire);
    const bool tail_started = state == CLIP_BOUNCE_TAIL;
    if (loop_incomplete) write_loop_block(block_frames);
    if (tail_started) {
        fold_tail_block_into_loop_head(block_frames);
        if (atomic_load_explicit(&s_tail_frames_folded, memory_order_relaxed)
            >= atomic_load_explicit(&s_take_tail_frames, memory_order_relaxed)) {
            atomic_store_explicit(&s_state, CLIP_BOUNCE_READY, memory_order_release);
        }
    }
}

#include "custompatches/sample_rec.h"
#include "custompatches/memory_presets.h"
#include "sequencer_core.h"
#include "amy.h"
#include "esp_log.h"
#include <stdatomic.h>
#include <string.h>

static const char *TAG = "sample_rec";

#define SAMPLE_REC_SECONDS         1.5f
#define SAMPLE_REC_FRAMES          ((uint32_t)(SAMPLE_REC_SECONDS * (float)AMY_SAMPLE_RATE))
#define SAMPLE_REC_ROOT_NOTE       60u
#define SAMPLE_REC_CHANNELS        1u
#define PCM_LOOP_END_IS_LAST_FRAME 0u

static _Atomic(sample_rec_state_t) s_state = SAMPLE_REC_IDLE;
static _Atomic bool     s_cancel_requested = false;
static _Atomic uint32_t s_frames_recorded = 0;
static int16_t *s_preset_samples = NULL;
static uint8_t  s_target_layer = 0;
static uint8_t  s_target_track = 0;

void sample_rec_init(void)
{
    atomic_store_explicit(&s_state, SAMPLE_REC_IDLE, memory_order_relaxed);
    atomic_store_explicit(&s_cancel_requested, false, memory_order_relaxed);
    atomic_store_explicit(&s_frames_recorded, 0, memory_order_relaxed);
    s_preset_samples = NULL;
    s_target_layer = 0;
    s_target_track = 0;
}

static int16_t *allocate_silent_preset(void)
{
    amy_grab_lock();
    int16_t *samples = pcm_load(SAMPLE_REC_PRESET, SAMPLE_REC_FRAMES,
                                AMY_SAMPLE_RATE, SAMPLE_REC_CHANNELS, SAMPLE_REC_ROOT_NOTE,
                                0, PCM_LOOP_END_IS_LAST_FRAME);
    if (samples != NULL) {
        memset(samples, 0, SAMPLE_REC_FRAMES * sizeof(int16_t));
    }
    amy_release_lock();
    return samples;
}

bool sample_rec_arm(uint8_t drum_layer_idx, uint8_t track)
{
    if (atomic_load_explicit(&s_state, memory_order_acquire) != SAMPLE_REC_IDLE) {
        return false;
    }
    if (track >= SEQ_MAX_TRACKS) {
        return false;
    }

    int16_t *samples = allocate_silent_preset();
    if (samples == NULL) {
        ESP_LOGW(TAG, "arm failed: no RAM for %lu-sample slot",
                 (unsigned long)SAMPLE_REC_FRAMES);
        return false;
    }

    s_preset_samples = samples;
    s_target_layer   = drum_layer_idx;
    s_target_track   = track;
    atomic_store_explicit(&s_frames_recorded, 0, memory_order_relaxed);
    atomic_store_explicit(&s_cancel_requested, false, memory_order_relaxed);
    atomic_store_explicit(&s_state, SAMPLE_REC_ARMED, memory_order_release);
    ESP_LOGI(TAG, "armed: L%u T%u, %lu samples", drum_layer_idx + 1u, track + 1u,
             (unsigned long)SAMPLE_REC_FRAMES);
    return true;
}

bool sample_rec_start(void)
{
    sample_rec_state_t expected = SAMPLE_REC_ARMED;
    atomic_store_explicit(&s_frames_recorded, 0, memory_order_relaxed);
    if (!atomic_compare_exchange_strong_explicit(&s_state, &expected, SAMPLE_REC_RECORDING,
                                                 memory_order_release, memory_order_acquire)) {
        return false;
    }
    ESP_LOGI(TAG, "recording started");
    return true;
}

bool sample_rec_assign(void)
{
    if (atomic_load_explicit(&s_state, memory_order_acquire) != SAMPLE_REC_READY) {
        return false;
    }
    sequencer_core_set_drum_pcm_preset(s_target_layer, s_target_track,
                                       SAMPLE_REC_PRESET);
    sequencer_core_set_drum_engine(SEQ_DRUM_PCM);
    atomic_store_explicit(&s_state, SAMPLE_REC_IDLE, memory_order_release);
    ESP_LOGI(TAG, "assigned: L%u T%u", s_target_layer + 1u, s_target_track + 1u);
    return true;
}

void sample_rec_cancel(void)
{
    if (atomic_load_explicit(&s_state, memory_order_acquire) == SAMPLE_REC_IDLE) {
        return;
    }
    atomic_store_explicit(&s_cancel_requested, true, memory_order_release);
}

sample_rec_state_t sample_rec_get_state(void)
{
    return atomic_load_explicit(&s_state, memory_order_relaxed);
}

uint8_t sample_rec_get_progress_pct(void)
{
    if (atomic_load_explicit(&s_state, memory_order_relaxed) != SAMPLE_REC_RECORDING) {
        return 0;
    }
    uint32_t recorded = atomic_load_explicit(&s_frames_recorded, memory_order_relaxed);
    return (uint8_t)((recorded * 100u) / SAMPLE_REC_FRAMES);
}

static void unload_preset_on_render_task(void)
{
    amy_grab_lock();
    pcm_unload_preset(SAMPLE_REC_PRESET);
    amy_release_lock();
    s_preset_samples = NULL;
}

void sample_rec_after_amy_update(const int16_t *synth_output_stereo, uint16_t frames)
{
    sample_rec_state_t state = atomic_load_explicit(&s_state, memory_order_acquire);
    if (state == SAMPLE_REC_IDLE) {
        return;
    }
    if (atomic_load_explicit(&s_cancel_requested, memory_order_acquire)) {
        unload_preset_on_render_task();
        atomic_store_explicit(&s_frames_recorded, 0, memory_order_relaxed);
        atomic_store_explicit(&s_cancel_requested, false, memory_order_relaxed);
        atomic_store_explicit(&s_state, SAMPLE_REC_IDLE, memory_order_release);
        ESP_LOGI(TAG, "cancelled");
        return;
    }
    if (state != SAMPLE_REC_RECORDING) {
        return;
    }

    uint32_t recorded  = atomic_load_explicit(&s_frames_recorded, memory_order_relaxed);
    uint32_t remaining = SAMPLE_REC_FRAMES - recorded;
    uint32_t frames_to_record = ((uint32_t)frames < remaining) ? (uint32_t)frames : remaining;

    int16_t *dst = s_preset_samples + recorded;
    for (uint32_t i = 0; i < frames_to_record; i++) {
        int32_t left  = synth_output_stereo[i * 2];
        int32_t right = synth_output_stereo[i * 2 + 1];
        dst[i] = (int16_t)((left + right) / 2);
    }

    recorded += frames_to_record;
    atomic_store_explicit(&s_frames_recorded, recorded, memory_order_release);

    if (recorded >= SAMPLE_REC_FRAMES) {
        atomic_store_explicit(&s_state, SAMPLE_REC_READY, memory_order_release);
        ESP_LOGI(TAG, "capture complete (%lu samples)", (unsigned long)SAMPLE_REC_FRAMES);
    }
}

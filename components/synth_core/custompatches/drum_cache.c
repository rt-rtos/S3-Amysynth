#include "custompatches/drum_cache.h"

#include <assert.h>
#include <stdatomic.h>
#include "esp_log.h"
#include "amy.h"
#include "sequencer_core.h"
#include "seq_core_config.h"
#include "custompatches/memory_presets.h"

static const char *TAG = "drum_cache";

#ifdef GAMMA9001

typedef struct {
    bool     loaded;
    uint32_t bytes;
    _Atomic uint8_t blocks_until_unload;
    bool     unload_pending;
} cached_preset_t;

static const esp_partition_t *s_samples_partition;
static cached_preset_t s_cache[GAMMA9001_PRESET_COUNT];
static uint32_t s_cached_bytes;
static uint16_t s_first_preset;
static uint16_t s_preset_count;

static inline uint16_t preset_number(uint16_t i) { return (uint16_t)(s_first_preset + i); }

void drum_cache_init(const esp_partition_t *samples_partition)
{
    s_samples_partition = samples_partition;
    s_first_preset      = amy_gamma9001_preset_base();
    s_preset_count      = amy_gamma9001_preset_count();
    assert(s_first_preset == GAMMA9001_FIRST_PRESET && s_preset_count == GAMMA9001_PRESET_COUNT);
}

bool drum_cache_available(void)
{
    return s_samples_partition != NULL;
}

static void unload_preset(uint16_t i)
{
    amy_grab_lock();
    pcm_unload_preset(preset_number(i));
    amy_release_lock();
}

static int16_t *reserve_preset_samples(uint16_t i, const amy_gamma9001_span_t *span)
{
    amy_grab_lock();
    int16_t *samples = pcm_load(preset_number(i), span->length, span->samplerate, 1,
                                span->midinote, span->loopstart, span->loopend);
    amy_release_lock();
    return samples;
}

static bool read_samples_from_flash(int16_t *samples, const amy_gamma9001_span_t *span)
{
    return esp_partition_read(s_samples_partition, (size_t)span->offset * sizeof(int16_t),
                              samples, span->length * sizeof(int16_t)) == ESP_OK;
}

static bool load_preset(uint16_t i)
{
    amy_gamma9001_span_t span;
    if (!amy_gamma9001_preset_span(preset_number(i), &span) || span.length == 0) return false;
    uint32_t bytes = span.length * (uint32_t)sizeof(int16_t);
    int16_t *samples = reserve_preset_samples(i, &span);
    if (samples == NULL) {
        ESP_LOGW(TAG, "preset %u: no PSRAM for %lu KB", (unsigned)preset_number(i),
                 (unsigned long)(bytes / 1024u));
        return false;
    }
    if (!read_samples_from_flash(samples, &span)) {
        ESP_LOGW(TAG, "preset %u: partition read failed", (unsigned)preset_number(i));
        unload_preset(i);
        return false;
    }
    s_cache[i].loaded = true;
    s_cache[i].bytes  = bytes;
    s_cached_bytes += bytes;
    return true;
}

static void schedule_unload(uint16_t i)
{
    s_cache[i].unload_pending = true;
    atomic_store_explicit(&s_cache[i].blocks_until_unload, BLOCKS_UNTIL_OSCS_RELEASE_PRESET,
                          memory_order_release);
}

static void cancel_unload(uint16_t i)
{
    s_cache[i].unload_pending = false;
    atomic_store_explicit(&s_cache[i].blocks_until_unload, 0, memory_order_relaxed);
}

static void find_presets_in_use(bool in_use[GAMMA9001_PRESET_COUNT])
{
    if (sequencer_core_get_drum_engine() != SEQ_DRUM_PCM) return;
    uint8_t layers = sequencer_core_get_num_layers();
    for (uint8_t layer = 0; layer < layers; layer++) {
        if (sequencer_core_get_layer_type(layer) != SEQ_LAYER_DRUM) continue;
        uint8_t tracks = sequencer_core_get_layer_tracks(layer);
        for (uint8_t track = 0; track < tracks; track++) {
            uint16_t preset = sequencer_core_get_drum_pcm_preset(layer, track);
            if (preset >= s_first_preset && preset < s_first_preset + s_preset_count) {
                in_use[preset - s_first_preset] = true;
            }
        }
    }
}

void drum_cache_load_used_release_unused_presets(void)
{
    if (s_samples_partition == NULL) return;
    bool in_use[GAMMA9001_PRESET_COUNT] = { false };
    find_presets_in_use(in_use);

    uint32_t bytes_before = s_cached_bytes;
    for (uint16_t i = 0; i < s_preset_count; i++) {
        cached_preset_t *cached = &s_cache[i];
        if (in_use[i]) {
            if (!cached->loaded)             load_preset(i);
            else if (cached->unload_pending) cancel_unload(i);
        } else if (cached->loaded && !cached->unload_pending) {
            schedule_unload(i);
        }
    }
    if (s_cached_bytes != bytes_before) {
        ESP_LOGI(TAG, "presets: %lu KB in PSRAM", (unsigned long)(s_cached_bytes / 1024u));
    }
}

void drum_cache_unload_released_presets(void)
{
    for (uint16_t i = 0; i < s_preset_count; i++) {
        cached_preset_t *cached = &s_cache[i];
        if (!cached->unload_pending || !cached->loaded) continue;
        if (atomic_load_explicit(&cached->blocks_until_unload, memory_order_acquire) != 0) continue;
        unload_preset(i);
        s_cached_bytes -= cached->bytes;
        cached->loaded = false;
        cached->bytes = 0;
        cached->unload_pending = false;
    }
}

void drum_cache_count_down_unloads_after_amy_update(void)
{
    for (uint16_t i = 0; i < s_preset_count; i++) {
        uint8_t blocks_left = atomic_load_explicit(&s_cache[i].blocks_until_unload, memory_order_relaxed);
        if (blocks_left > 0) {
            atomic_store_explicit(&s_cache[i].blocks_until_unload, (uint8_t)(blocks_left - 1),
                                  memory_order_release);
        }
    }
}

#else

void     drum_cache_init(const esp_partition_t *samples_partition) { (void)samples_partition; }
bool     drum_cache_available(void) { return false; }
void     drum_cache_load_used_release_unused_presets(void) {}
void     drum_cache_unload_released_presets(void) {}
void     drum_cache_count_down_unloads_after_amy_update(void) {}

#endif

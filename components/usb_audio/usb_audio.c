#include "usb_audio.h"
#include "usb_device_uac.h"
#include "tusb.h"
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_compiler.h"
#include "diag_mem.h"
#include <stdatomic.h>
#include <string.h>

#ifndef CONFIG_USB_AUDIO_DIAGNOSTICS
#define CONFIG_USB_AUDIO_DIAGNOSTICS 0
#endif

#ifndef CONFIG_OUTPUT_WATCHDOG
#define CONFIG_OUTPUT_WATCHDOG 0
#endif

static const char *TAG = "usb_audio";

#define STEREO_CHANNELS      2
#define RING_BUFFER_SAMPLES  32768
#define RING_BUFFER_BYTES    (RING_BUFFER_SAMPLES * sizeof(int16_t))

/* Lock-free: only the render task may store s_write_idx, only the USB mic task s_read_idx. */
static int16_t *s_ring_buffer = NULL;
static _Atomic size_t s_write_idx = 0;
static _Atomic size_t s_read_idx  = 0;

static bool s_initialized = false;

#define USB_AUDIO_HOST_PULL_TIMEOUT_MS 200
#define HOST_NEVER_PULLED              0
static _Atomic uint32_t s_last_host_pull_tick = HOST_NEVER_PULLED;

static inline size_t ring_filled_samples(size_t write_idx, size_t read_idx)
{
    return (write_idx - read_idx + RING_BUFFER_SAMPLES) % RING_BUFFER_SAMPLES;
}

static inline size_t ring_free_samples(size_t write_idx, size_t read_idx)
{
    return (read_idx - write_idx - 1 + RING_BUFFER_SAMPLES) % RING_BUFFER_SAMPLES;
}

static inline size_t ring_advance(size_t idx, size_t samples)
{
    return (idx + samples) % RING_BUFFER_SAMPLES;
}

static inline size_t ring_samples_before_wrap(size_t idx, size_t samples)
{
    size_t until_end = RING_BUFFER_SAMPLES - idx;
    return until_end > samples ? samples : until_end;
}

static inline void ring_copy_in(size_t write_idx, const int16_t *src, size_t samples)
{
    size_t before_wrap = ring_samples_before_wrap(write_idx, samples);
    memcpy(&s_ring_buffer[write_idx], src, before_wrap * sizeof(int16_t));
    if (samples > before_wrap) {
        memcpy(s_ring_buffer, src + before_wrap, (samples - before_wrap) * sizeof(int16_t));
    }
}

static inline void ring_copy_out(uint8_t *dst, size_t read_idx, size_t samples)
{
    size_t before_wrap = ring_samples_before_wrap(read_idx, samples);
    memcpy(dst, &s_ring_buffer[read_idx], before_wrap * sizeof(int16_t));
    if (samples > before_wrap) {
        memcpy(dst + before_wrap * sizeof(int16_t),
               s_ring_buffer,
               (samples - before_wrap) * sizeof(int16_t));
    }
}

static inline size_t usb_audio_fill_samples_relaxed(void)
{
    size_t write_idx = atomic_load_explicit(&s_write_idx, memory_order_relaxed);
    size_t read_idx  = atomic_load_explicit(&s_read_idx, memory_order_relaxed);
    return ring_filled_samples(write_idx, read_idx);
}

bool usb_audio_host_is_recording(void)
{
    if (!s_initialized) return false;
    uint32_t last_host_pull = atomic_load_explicit(&s_last_host_pull_tick, memory_order_relaxed);
    if (last_host_pull == HOST_NEVER_PULLED) return false;
    return (xTaskGetTickCount() - last_host_pull) < pdMS_TO_TICKS(USB_AUDIO_HOST_PULL_TIMEOUT_MS);
}

#if CONFIG_USB_AUDIO_DIAGNOSTICS
static uint32_t s_write_calls = 0;
static uint32_t s_write_drop_events = 0;
static size_t s_peak_fill_samples = 0;
static int16_t s_peak_abs_sample = 0;

static inline void diag_count_write_call(void)
{
    s_write_calls++;
}

static inline void diag_count_dropped_block(void)
{
    s_write_drop_events++;
}

static inline void diag_track_peak_sample(const int16_t *data, size_t samples)
{
    int16_t block_peak = 0;
    for (size_t i = 0; i < samples; i++) {
        int16_t sample = data[i];
        int16_t abs_sample = (sample < 0) ? (int16_t)(-sample) : sample;
        if (abs_sample > block_peak) {
            block_peak = abs_sample;
        }
    }
    if (block_peak > s_peak_abs_sample) {
        s_peak_abs_sample = block_peak;
    }
}

static inline void diag_track_peak_fill(void)
{
    size_t fill_samples = usb_audio_fill_samples_relaxed();
    if (fill_samples > s_peak_fill_samples) {
        s_peak_fill_samples = fill_samples;
    }
}
#else
static inline void diag_count_write_call(void) {}
static inline void diag_count_dropped_block(void) {}
static inline void diag_track_peak_sample(const int16_t *data, size_t samples) { (void)data; (void)samples; }
static inline void diag_track_peak_fill(void) {}
#endif

#if CONFIG_OUTPUT_WATCHDOG
#define PEEK_MAX_SAMPLES (RING_BUFFER_SAMPLES / 4)
_Static_assert((int64_t)PEEK_MAX_SAMPLES * -INT16_MIN <= INT32_MAX,
               "the sum of a full peek window must fit in int32_t");

bool usb_audio_peek_levels(size_t n_samples, int32_t *peak_abs,
                           int32_t *mean_abs, size_t *write_idx)
{
    *peak_abs = 0;
    *mean_abs = 0;
    *write_idx = 0;
    if (!s_initialized || n_samples == 0) return false;
    if (n_samples > PEEK_MAX_SAMPLES) n_samples = PEEK_MAX_SAMPLES;

    size_t window_end = atomic_load_explicit(&s_write_idx, memory_order_acquire);
    size_t window_start = (window_end + RING_BUFFER_SAMPLES - n_samples) % RING_BUFFER_SAMPLES;
    int32_t peak = 0, abs_sum = 0;
    for (size_t i = 0; i < n_samples; ++i) {
        int32_t abs_sample = s_ring_buffer[ring_advance(window_start, i)];
        if (abs_sample < 0) abs_sample = -abs_sample;
        abs_sum += abs_sample;
        if (abs_sample > peak) peak = abs_sample;
    }
    *peak_abs = peak;
    *mean_abs = abs_sum / (int32_t)n_samples;
    *write_idx = window_end;
    return true;
}
#endif

static void discard_audio_from_before_host_gap(uint32_t now)
{
    uint32_t last_host_pull = atomic_load_explicit(&s_last_host_pull_tick, memory_order_relaxed);
    if (last_host_pull != HOST_NEVER_PULLED
        && (now - last_host_pull) > pdMS_TO_TICKS(USB_AUDIO_HOST_PULL_TIMEOUT_MS)) {
        size_t write_idx = atomic_load_explicit(&s_write_idx, memory_order_acquire);
        atomic_store_explicit(&s_read_idx, write_idx, memory_order_release);
    }
}

static esp_err_t uac_supply_rendered_audio_cb(uint8_t *dst, size_t room_bytes,
                                              size_t *bytes_supplied, void *cb_ctx)
{
    (void)cb_ctx;

    if (!s_initialized) {
        *bytes_supplied = 0;
        return ESP_OK;
    }

    uint32_t now = xTaskGetTickCount();
    discard_audio_from_before_host_gap(now);
    atomic_store_explicit(&s_last_host_pull_tick, now, memory_order_relaxed);

    size_t read_idx = atomic_load_explicit(&s_read_idx, memory_order_relaxed);
    size_t write_idx = atomic_load_explicit(&s_write_idx, memory_order_acquire);

    size_t room_samples = room_bytes / sizeof(int16_t);
    size_t available_samples = ring_filled_samples(write_idx, read_idx);
    size_t samples_to_copy = (room_samples < available_samples) ? room_samples : available_samples;

    ring_copy_out(dst, read_idx, samples_to_copy);
    atomic_store_explicit(&s_read_idx, ring_advance(read_idx, samples_to_copy), memory_order_release);

    /* Never pad with silence: short returns are what match the USB packet rate to the render clock. */
    *bytes_supplied = samples_to_copy * sizeof(int16_t);

    return ESP_OK;
}

static void uac_set_mute_cb(uint32_t mute, void *ctx)
{
    ESP_LOGI(TAG, "Mute → %lu", mute);
}

static void uac_set_volume_cb(uint32_t volume, void *ctx)
{
    ESP_LOGI(TAG, "Volume → %lu%%", volume);
}

esp_err_t usb_audio_init(void)
{
    if (s_initialized) return ESP_OK;

    s_ring_buffer = heap_caps_malloc(RING_BUFFER_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_ring_buffer == NULL) {
        ESP_LOGE(TAG, "ring buffer alloc failed (%u bytes PSRAM)",
                 (unsigned)RING_BUFFER_BYTES);
        return ESP_ERR_NO_MEM;
    }
    memset(s_ring_buffer, 0, RING_BUFFER_BYTES);

    diag_mem_track("usb-ring", s_ring_buffer, RING_BUFFER_BYTES);

    atomic_store_explicit(&s_write_idx, 0, memory_order_relaxed);
    atomic_store_explicit(&s_read_idx, 0, memory_order_relaxed);

    uac_device_config_t microphone_only = {
        .skip_tinyusb_init = false,
        .output_cb   = NULL,
        .input_cb    = uac_supply_rendered_audio_cb,
        .set_mute_cb = uac_set_mute_cb,
        .set_volume_cb = uac_set_volume_cb,
        .cb_ctx      = NULL
    };

    esp_err_t ret = uac_device_init(&microphone_only);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "uac_device_init failed: %s", esp_err_to_name(ret));
        heap_caps_free(s_ring_buffer);
        s_ring_buffer = NULL;
        return ret;
    }

    s_initialized = true;
    ESP_LOGI(TAG, "USB Audio ready – 48 kHz 16-bit stereo mic");
    ESP_LOGI(TAG, "Plug into PC and select the new audio input device");
    return ESP_OK;
}

esp_err_t usb_audio_write_from_render_task(const int16_t *interleaved_stereo, size_t num_frames)
{
    if (!s_initialized || !interleaved_stereo || num_frames == 0) return ESP_ERR_INVALID_STATE;

    if (!usb_audio_host_is_recording()) {
        return ESP_OK;
    }

    const size_t samples = num_frames * STEREO_CHANNELS;
    diag_count_write_call();

    size_t write_idx = atomic_load_explicit(&s_write_idx, memory_order_relaxed);
    size_t read_idx  = atomic_load_explicit(&s_read_idx, memory_order_acquire);

    bool whole_block_fits = samples <= ring_free_samples(write_idx, read_idx);
    if (unlikely(!whole_block_fits)) {
        diag_count_dropped_block();
        return USB_AUDIO_ERR_RING_FULL;
    }

    ring_copy_in(write_idx, interleaved_stereo, samples);
    diag_track_peak_sample(interleaved_stereo, samples);
    atomic_store_explicit(&s_write_idx, ring_advance(write_idx, samples), memory_order_release);
    diag_track_peak_fill();

    return ESP_OK;
}

void usb_audio_diag_get_snapshot(usb_audio_diag_snapshot_t *snapshot)
{
    if (snapshot == NULL) {
        return;
    }

    memset(snapshot, 0, sizeof(*snapshot));
    snapshot->initialized = s_initialized;

    if (!s_initialized) {
        return;
    }

    snapshot->fill_samples = usb_audio_fill_samples_relaxed();
#if CONFIG_USB_AUDIO_DIAGNOSTICS
    snapshot->peak_fill_samples = s_peak_fill_samples;
    snapshot->write_calls = s_write_calls;
    snapshot->write_drop_events = s_write_drop_events;
    snapshot->peak_abs_sample = s_peak_abs_sample;
#endif
}

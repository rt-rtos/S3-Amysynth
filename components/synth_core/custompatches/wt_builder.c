#include "custompatches/wt_builder.h"
#include "custompatches/wavetable_bank.h"
#include "custompatches/memory_presets.h"

#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "amy.h"
#include "sequencer_core.h"
#include "sdkconfig.h"
#if CONFIG_SYNTH_CUSTOM_WT_TIMING
#include "esp_timer.h"
#endif

static const char *TAG = "wt_builder";

#define WT_FRAMES_PER_SLICE  16
#define WT_ALL_RUNGS_MASK    ((uint8_t)((1u << AMY_WAVETABLE_LADDER_RUNGS) - 1u))

_Static_assert(WT_FRAME_SAMPLES == WAVETABLE_SAMPLES_PER_CYCLE, "AMY reads one cycle per frame");

static wt_params_t s_edited_params_shared_without_lock;
static uint8_t s_rebuild_requested;

static wt_params_t s_build_params;
static uint8_t s_build_next_frame;
static float *s_scratch;

static int16_t *s_playing_table;
static wt_keyframe_previews_t s_keyframe_previews;
static uint32_t s_generation;
static uint8_t s_stale_rungs_mask;
static bool s_ready;

static void request_rebuild(void)
{
    __atomic_store_n(&s_rebuild_requested, 1, __ATOMIC_RELEASE);
}

static bool take_rebuild_request(void)
{
    return __atomic_exchange_n(&s_rebuild_requested, 0, __ATOMIC_ACQ_REL);
}

static void overwrite_table_while_it_plays(void)
{
    const int16_t *finished = wt_synth_finish_in_place(s_scratch, &s_keyframe_previews);
    memcpy(s_playing_table, finished, WT_TABLE_SAMPLES * sizeof(int16_t));
}

bool wt_builder_init(void)
{
    wt_params_default(&s_edited_params_shared_without_lock);

    s_scratch = heap_caps_malloc(WT_TABLE_SAMPLES * sizeof(float), MALLOC_CAP_SPIRAM);
    if (s_scratch == NULL) {
        ESP_LOGW(TAG, "no PSRAM for the %lu KB scratch, patch %u falls back",
                 (unsigned long)(WT_TABLE_SAMPLES * sizeof(float) / 1024u),
                 (unsigned)SEQ_PATCH_WAVETABLE_CUSTOM);
        return false;
    }
    s_playing_table = wavetable_bank_allocate_permanent_preset((uint16_t)WT_BUILDER_PRESET, WT_TABLE_SAMPLES);
    if (s_playing_table == NULL) {
        heap_caps_free(s_scratch);
        s_scratch = NULL;
        ESP_LOGW(TAG, "no sample RAM for the %lu KB table, patch %u falls back",
                 (unsigned long)(WT_TABLE_SAMPLES * sizeof(int16_t) / 1024u),
                 (unsigned)SEQ_PATCH_WAVETABLE_CUSTOM);
        return false;
    }

    s_build_params = s_edited_params_shared_without_lock;
    wt_synth_build_frames(&s_build_params, 0, WT_FRAMES, s_scratch);
    overwrite_table_while_it_plays();
    if (pcm_wavetable_ladder_build((uint16_t)WT_BUILDER_PRESET) == 0) {
        ESP_LOGW(TAG, "no RAM for the antialias ladder, patch %u plays from its base",
                 (unsigned)SEQ_PATCH_WAVETABLE_CUSTOM);
    }
    s_generation = 1;
    s_stale_rungs_mask = 0;
    s_ready = true;
    ESP_LOGI(TAG, "custom wavetable on preset %u, patch %u",
             (unsigned)WT_BUILDER_PRESET, (unsigned)SEQ_PATCH_WAVETABLE_CUSTOM);
    return true;
}

static uint8_t clamp_keyframe(uint8_t keyframe)
{
    return keyframe > WT_KEYFRAME_B ? WT_KEYFRAME_B : keyframe;
}

static uint8_t *field_of(wt_params_t *p, wt_field_t field, uint8_t keyframe)
{
    switch (field) {
        case WT_FIELD_SHAPE:          return &p->shape[keyframe];
        case WT_FIELD_WIDTH:          return &p->width_pct[keyframe];
        case WT_FIELD_BRIGHT:         return &p->bright[keyframe];
        case WT_FIELD_SYNC:           return &p->sync_ratio_tenths[keyframe];
        case WT_FIELD_PEAK:           return &p->peak_harmonic[keyframe];
        case WT_FIELD_HARMONIC_LIMIT: return &p->harmonic_limit_index;
        default:                      return NULL;
    }
}

static uint8_t clamped_field_value(wt_field_t field, uint8_t keyframe, uint8_t value)
{
    wt_params_t params = { 0 };
    uint8_t *clamped = field_of(&params, field, keyframe);
    *clamped = value;
    wt_params_clamp(&params);
    return *clamped;
}

void wt_builder_set_field(wt_field_t field, uint8_t keyframe, uint8_t value)
{
    const uint8_t k = clamp_keyframe(keyframe);
    uint8_t *edited = field_of(&s_edited_params_shared_without_lock, field, k);
    if (edited == NULL) return;
    *edited = clamped_field_value(field, k, value);
    request_rebuild();
}

void wt_builder_set_params(const wt_params_t *p)
{
    wt_params_t clamped = *p;
    wt_params_clamp(&clamped);
    s_edited_params_shared_without_lock = clamped;
    request_rebuild();
}

void wt_builder_get_params(wt_params_t *out)
{
    *out = s_edited_params_shared_without_lock;
}

static void overwrite_edited_keyframe(uint8_t to, const wt_params_t *source, uint8_t from)
{
    s_edited_params_shared_without_lock.shape[to]             = source->shape[from];
    s_edited_params_shared_without_lock.width_pct[to]         = source->width_pct[from];
    s_edited_params_shared_without_lock.bright[to]            = source->bright[from];
    s_edited_params_shared_without_lock.sync_ratio_tenths[to] = source->sync_ratio_tenths[from];
    s_edited_params_shared_without_lock.peak_harmonic[to]     = source->peak_harmonic[from];
    request_rebuild();
}

void wt_builder_copy_to_next_keyframe(uint8_t from)
{
    const uint8_t source = clamp_keyframe(from);
    const uint8_t next = (uint8_t)((source + 1) % WT_KEYFRAME_COUNT);
    overwrite_edited_keyframe(next, &s_edited_params_shared_without_lock, source);
}

void wt_builder_reset_keyframe(uint8_t keyframe)
{
    wt_params_t defaults;
    wt_params_default(&defaults);
    const uint8_t k = clamp_keyframe(keyframe);
    overwrite_edited_keyframe(k, &defaults, k);
}

void wt_builder_blend_mid(void)
{
    wt_params_blend_mid(&s_edited_params_shared_without_lock);
    request_rebuild();
}

static void rebuild_one_antialias_ladder_rung(void)
{
    uint8_t rung = (uint8_t)__builtin_ctz(s_stale_rungs_mask);
    s_stale_rungs_mask &= (uint8_t)~(1u << rung);
    (void)pcm_wavetable_ladder_rebuild_rung((uint16_t)WT_BUILDER_PRESET, rung);
}

static void build_next_slice(void)
{
    uint8_t first = s_build_next_frame;
    wt_synth_build_frames(&s_build_params, first, WT_FRAMES_PER_SLICE, s_scratch);
    s_build_next_frame = (uint8_t)(first + WT_FRAMES_PER_SLICE);
}

static void finish_build(void)
{
    overwrite_table_while_it_plays();
    s_generation++;
    s_build_next_frame = 0;
    s_stale_rungs_mask = WT_ALL_RUNGS_MASK;
}

static void assert_same_task_every_call(void)
{
    static TaskHandle_t s_service_task;
    const TaskHandle_t caller = xTaskGetCurrentTaskHandle();
    if (s_service_task == NULL) s_service_task = caller;
    configASSERT(caller == s_service_task);
}

void wt_builder_service(void)
{
    assert_same_task_every_call();
    if (!s_ready) return;

    const bool build_in_progress = s_build_next_frame != 0;
    if (!build_in_progress) {
        if (s_stale_rungs_mask != 0) {
            rebuild_one_antialias_ladder_rung();
            return;
        }
        if (!take_rebuild_request()) return;
        s_build_params = s_edited_params_shared_without_lock;
    }

#if CONFIG_SYNTH_CUSTOM_WT_TIMING
    int64_t started_us = esp_timer_get_time();
#endif
    if (s_build_next_frame < WT_FRAMES) {
        build_next_slice();
#if CONFIG_SYNTH_CUSTOM_WT_TIMING
        ESP_LOGI(TAG, "frames %u..%u: %lld us", (unsigned)(s_build_next_frame - WT_FRAMES_PER_SLICE),
                 (unsigned)(s_build_next_frame - 1u), (long long)(esp_timer_get_time() - started_us));
#endif
        return;
    }

    finish_build();
#if CONFIG_SYNTH_CUSTOM_WT_TIMING
    ESP_LOGI(TAG, "finish + copy: %lld us", (long long)(esp_timer_get_time() - started_us));
#endif
}

uint16_t wt_builder_preset(void)
{
    return s_ready ? (uint16_t)WT_BUILDER_PRESET : (uint16_t)WT_BUILDER_PRESET_NONE;
}

uint32_t wt_builder_generation(void)
{
    return s_generation;
}

void wt_builder_keyframe_previews(wt_keyframe_previews_t *out)
{
    *out = s_keyframe_previews;
}

static const int16_t *playing_table_frame(uint8_t frame)
{
    if (frame > WT_FRAMES - 1) frame = WT_FRAMES - 1;
    return s_playing_table + (uint32_t)frame * WT_FRAME_SAMPLES;
}

void wt_builder_frame_preview(uint8_t frame, int8_t out[WT_PREVIEW_POINTS])
{
    if (!s_ready) {
        memset(out, 0, WT_PREVIEW_POINTS);
        return;
    }
    wt_synth_frame_preview(playing_table_frame(frame), out);
}

void wt_builder_frame_harmonics(uint8_t frame, uint8_t count, uint8_t *half_db_below_full)
{
    if (!s_ready) {
        memset(half_db_below_full, WT_HALF_DB_SILENT, count);
        return;
    }
    wt_synth_frame_harmonics(playing_table_frame(frame), count, half_db_below_full);
}

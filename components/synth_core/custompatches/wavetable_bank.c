#include "custompatches/wavetable_bank.h"
#include "custompatches/memory_presets.h"

#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "amy.h"
#include "sequencer_core.h"
#include "sdkconfig.h"
#if CONFIG_SYNTH_CUSTOM_WT
#include "custompatches/wt_builder.h"
#endif

static const char *TAG = "wt_bank";

#if CONFIG_AMY_WAVETABLE

#define WT_PRESET_CHANNELS     1
#define WT_IGNORED_SAMPLE_RATE 44100u
#define WT_IGNORED_MIDINOTE    69.0f
#define WT_IGNORED_LOOP_POINT  0
#define WT_PATCH_NAME_LEN      24

#define WT_VENDORED_PRESET_COUNT            (SEQ_PATCH_WAVETABLE_AMY_MAX - SEQ_PATCH_WAVETABLE_AMY_BASE + 1)
#define WT_BUILDER_PRESET_COUNT             1
#define WT_LADDER_ENTRIES                   (WT_VENDORED_PRESET_COUNT + SEQ_PATCH_WAVETABLE_APP_SLOTS \
                                             + WT_BUILDER_PRESET_COUNT)
#define WT_LADDER_KEEP_FOR_QUEUED_EVENTS_US 200000

#define WT_MANIFEST_INCLUDES
#include "wavetables/manifest.inc"
#undef WT_MANIFEST_INCLUDES

typedef struct {
    const int16_t *samples;
    const char    *label;
    uint16_t       frames;
} wt_flash_table_t;

#define WT_ENTRY(symbol, label, frames) { wt_##symbol, label, frames },
static const wt_flash_table_t s_flash_tables[] = {
#include "wavetables/manifest.inc"
};
#undef WT_ENTRY
#define WT_FLASH_TABLE_COUNT ((uint8_t)(sizeof(s_flash_tables) / sizeof(s_flash_tables[0])))

typedef struct {
    uint16_t preset;
    uint8_t  users;
    bool     awaiting_free;
    int64_t  released_at_us;
} wt_antialias_ladder_t;

static bool s_loaded[SEQ_PATCH_WAVETABLE_APP_SLOTS];
static char s_patch_names[SEQ_PATCH_WAVETABLE_APP_SLOTS][WT_PATCH_NAME_LEN];

static wt_antialias_ladder_t s_ladders_shared_without_lock[WT_LADDER_ENTRIES];

uint8_t wavetable_bank_count(void)
{
    return WT_FLASH_TABLE_COUNT < SEQ_PATCH_WAVETABLE_APP_SLOTS
         ? WT_FLASH_TABLE_COUNT : SEQ_PATCH_WAVETABLE_APP_SLOTS;
}

int16_t *wavetable_bank_allocate_permanent_preset(uint16_t preset, uint32_t samples)
{
    amy_grab_lock();
    assert(pcm_get_memory_preset(preset, NULL, NULL, NULL, NULL) == NULL);
    int16_t *table = pcm_load(preset, samples, WT_IGNORED_SAMPLE_RATE, WT_PRESET_CHANNELS,
                              WT_IGNORED_MIDINOTE, WT_IGNORED_LOOP_POINT, WT_IGNORED_LOOP_POINT);
    amy_release_lock();
    return table;
}

void wavetable_bank_init(void)
{
    const uint8_t count = wavetable_bank_count();
    uint32_t bytes_total = 0;
    for (uint8_t slot = 0; slot < count; slot++) {
        const wt_flash_table_t *flash = &s_flash_tables[slot];
        const uint32_t samples = (uint32_t)flash->frames * WAVETABLE_SAMPLES_PER_CYCLE;
        const uint32_t bytes = samples * sizeof(int16_t);
        snprintf(s_patch_names[slot], sizeof(s_patch_names[slot]), "Wavetable: %s", flash->label);
        int16_t *table = wavetable_bank_allocate_permanent_preset((uint16_t)(WT_BANK_PRESET_BASE + slot), samples);
        if (table == NULL) {
            ESP_LOGW(TAG, "%s: no sample RAM for %lu KB, patch %u falls back",
                     flash->label, (unsigned long)(bytes / 1024u),
                     (unsigned)(SEQ_PATCH_WAVETABLE_APP_BASE + slot));
            continue;
        }
        memcpy(table, flash->samples, bytes);
        s_loaded[slot] = true;
        bytes_total += bytes;
    }
    ESP_LOGI(TAG, "%u wavetable(s) loaded, %lu KB, patches %u..%u",
             (unsigned)count, (unsigned long)(bytes_total / 1024u),
             (unsigned)SEQ_PATCH_WAVETABLE_APP_BASE,
             (unsigned)(SEQ_PATCH_WAVETABLE_APP_BASE + count - 1));
}

uint16_t wavetable_bank_preset_for_patch(uint16_t patch)
{
    if (patch >= SEQ_PATCH_WAVETABLE_AMY_BASE && patch <= SEQ_PATCH_WAVETABLE_AMY_MAX) {
        return (uint16_t)(pcm_wavetable_base + (patch - SEQ_PATCH_WAVETABLE_AMY_BASE));
    }
    if (patch >= SEQ_PATCH_WAVETABLE_APP_BASE && patch <= SEQ_PATCH_WAVETABLE_APP_MAX) {
        uint16_t slot = (uint16_t)(patch - SEQ_PATCH_WAVETABLE_APP_BASE);
        if (slot < wavetable_bank_count() && s_loaded[slot]) {
            return (uint16_t)(WT_BANK_PRESET_BASE + slot);
        }
    }
#if CONFIG_SYNTH_CUSTOM_WT
    if (patch == SEQ_PATCH_WAVETABLE_CUSTOM) {
        uint16_t custom_preset = wt_builder_preset();
        if (custom_preset != WT_BUILDER_PRESET_NONE) return custom_preset;
    }
#endif
    const uint16_t fallback_preset = pcm_wavetable_base;
    return fallback_preset;
}

const char *wavetable_bank_patch_name(uint16_t patch)
{
    if (patch == SEQ_PATCH_WAVETABLE_CUSTOM) return "Wavetable: Custom";
    if (patch < SEQ_PATCH_WAVETABLE_APP_BASE || patch > SEQ_PATCH_WAVETABLE_APP_MAX) return NULL;
    uint16_t slot = (uint16_t)(patch - SEQ_PATCH_WAVETABLE_APP_BASE);
    if (slot >= wavetable_bank_count()) return NULL;
    return s_patch_names[slot];
}

static bool ladder_entry_in_use(const wt_antialias_ladder_t *ladder)
{
    return ladder->users > 0 || ladder->awaiting_free;
}

static wt_antialias_ladder_t *ladder_find(uint16_t preset)
{
    for (int i = 0; i < WT_LADDER_ENTRIES; i++) {
        wt_antialias_ladder_t *ladder = &s_ladders_shared_without_lock[i];
        if (ladder_entry_in_use(ladder) && ladder->preset == preset) return ladder;
    }
    return NULL;
}

static wt_antialias_ladder_t *ladder_claim_entry(uint16_t preset)
{
    for (int i = 0; i < WT_LADDER_ENTRIES; i++) {
        wt_antialias_ladder_t *ladder = &s_ladders_shared_without_lock[i];
        if (!ladder_entry_in_use(ladder)) {
            ladder->preset = preset;
            return ladder;
        }
    }
    assert(!"one entry per preset the bank can return");
    return NULL;
}

static bool ladder_belongs_to_builder(uint16_t preset)
{
    return preset == WT_BUILDER_PRESET;
}

static void build_or_rewrite_ladder(uint16_t preset)
{
    if (pcm_wavetable_ladder_build(preset) == 0) {
        ESP_LOGW(TAG, "preset %u: no ladder, plays from its base", (unsigned)preset);
    }
}

void wavetable_bank_antialias_ladder_acquire(uint16_t preset)
{
    wt_antialias_ladder_t *ladder = ladder_find(preset);
    if (ladder == NULL) ladder = ladder_claim_entry(preset);
    if (ladder->users++ > 0) return;
    if (ladder->awaiting_free) {
        ladder->awaiting_free = false;
        return;
    }
    build_or_rewrite_ladder(preset);
}

void wavetable_bank_antialias_ladder_release(uint16_t preset)
{
    wt_antialias_ladder_t *ladder = ladder_find(preset);
    if (ladder == NULL || ladder->users == 0) return;
    if (--ladder->users > 0) return;
    if (ladder_belongs_to_builder(preset)) return;
    ladder->awaiting_free = true;
    ladder->released_at_us = esp_timer_get_time();
}

void wavetable_bank_service(void)
{
    int64_t now_us = 0;
    for (int i = 0; i < WT_LADDER_ENTRIES; i++) {
        wt_antialias_ladder_t *ladder = &s_ladders_shared_without_lock[i];
        if (!ladder->awaiting_free) continue;
        if (now_us == 0) now_us = esp_timer_get_time();
        if (now_us - ladder->released_at_us <= WT_LADDER_KEEP_FOR_QUEUED_EVENTS_US) continue;
        pcm_wavetable_ladder_free(ladder->preset);
        ladder->awaiting_free = false;
    }
}

#else

uint8_t wavetable_bank_count(void) { return 0; }
void wavetable_bank_init(void) { ESP_LOGI(TAG, "AMY_WAVETABLE off, bank idle"); }
uint16_t wavetable_bank_preset_for_patch(uint16_t patch) { (void)patch; return 0; }
const char *wavetable_bank_patch_name(uint16_t patch) { (void)patch; return NULL; }
void wavetable_bank_antialias_ladder_acquire(uint16_t preset) { (void)preset; }
void wavetable_bank_antialias_ladder_release(uint16_t preset) { (void)preset; }
void wavetable_bank_service(void) {}

#endif

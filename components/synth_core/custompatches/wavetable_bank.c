#include "custompatches/wavetable_bank.h"

#include <string.h>
#include <stdio.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "amy.h"
#include "sequencer_core.h"
#include "sdkconfig.h"
#include "custompatches/wt_synth.h"     /* WT_CYCLE */
#if CONFIG_SYNTH_CUSTOM_WT
#include "custompatches/wt_builder.h"
#endif

static const char *TAG = "wt_bank";

#if CONFIG_AMY_WAVETABLE

#define WT_BANK_SAMPLE_RATE 44100u
#define WT_BANK_MIDINOTE    69.0f

/* First pass: the table definitions. */
#define WT_MANIFEST_INCLUDES
#include "wavetables/manifest.inc"
#undef WT_MANIFEST_INCLUDES

typedef struct {
    const int16_t *data;
    const char    *label;
    uint16_t       frames;
} wt_table_t;

/* Second pass: the enumeration. */
#define WT_ENTRY(sym, lbl, fr) { wt_##sym, lbl, fr },
static const wt_table_t s_tables[] = {
#include "wavetables/manifest.inc"
};
#undef WT_ENTRY
#define WT_TABLE_COUNT ((uint8_t)(sizeof(s_tables) / sizeof(s_tables[0])))

static bool s_loaded[SEQ_PATCH_WAVETABLE_APP_SLOTS];
static char s_names[SEQ_PATCH_WAVETABLE_APP_SLOTS][24];

uint8_t wavetable_bank_count(void)
{
    return WT_TABLE_COUNT < SEQ_PATCH_WAVETABLE_APP_SLOTS
         ? WT_TABLE_COUNT : SEQ_PATCH_WAVETABLE_APP_SLOTS;
}

void wavetable_bank_init(void)
{
    uint8_t n = wavetable_bank_count();
    uint32_t bytes_total = 0;
    for (uint8_t i = 0; i < n; i++) {
        const wt_table_t *t = &s_tables[i];
        uint32_t length = (uint32_t)t->frames * WT_CYCLE;
        snprintf(s_names[i], sizeof(s_names[i]), "Wavetable: %s", t->label);
        /* pcm_load() mutates pcm.c's unlocked memory-preset list, which
         * render_wavetable() walks inside the render body. The copy happens
         * outside the lock: nothing references the preset until a patch is
         * applied, and that cannot happen before this init returns. */
        amy_grab_lock();
        int16_t *buf = pcm_load((uint16_t)(WT_BANK_PRESET_BASE + i), length,
                                WT_BANK_SAMPLE_RATE, 1, WT_BANK_MIDINOTE, 0, 0);
        amy_release_lock();
        if (buf == NULL) {
            ESP_LOGW(TAG, "%s: no sample RAM for %lu KB, patch %u falls back",
                     t->label, (unsigned long)(length * sizeof(int16_t) / 1024u),
                     (unsigned)(SEQ_PATCH_WAVETABLE_APP_BASE + i));
            continue;
        }
        memcpy(buf, t->data, length * sizeof(int16_t));
        s_loaded[i] = true;
        bytes_total += length * sizeof(int16_t);
    }
    ESP_LOGI(TAG, "%u wavetable(s) loaded, %lu KB, patches %u..%u",
             (unsigned)n, (unsigned long)(bytes_total / 1024u),
             (unsigned)SEQ_PATCH_WAVETABLE_APP_BASE,
             (unsigned)(SEQ_PATCH_WAVETABLE_APP_BASE + n - 1));
}

uint16_t wavetable_bank_preset_for_patch(uint16_t patch)
{
    if (patch >= SEQ_PATCH_WAVETABLE_BASE && patch <= SEQ_PATCH_WAVETABLE_MAX) {
        return (uint16_t)(pcm_wavetable_base + (patch - SEQ_PATCH_WAVETABLE_BASE));
    }
    if (patch >= SEQ_PATCH_WAVETABLE_APP_BASE && patch <= SEQ_PATCH_WAVETABLE_APP_MAX) {
        uint16_t i = (uint16_t)(patch - SEQ_PATCH_WAVETABLE_APP_BASE);
        if (i < wavetable_bank_count() && s_loaded[i]) {
            return (uint16_t)(WT_BANK_PRESET_BASE + i);
        }
    }
#if CONFIG_SYNTH_CUSTOM_WT
    if (patch == SEQ_PATCH_WAVETABLE_CUSTOM) {
        uint16_t p = wt_builder_preset();
        if (p != WT_BUILDER_PRESET_NONE) return p;
    }
#endif
    return pcm_wavetable_base;
}

const char *wavetable_bank_patch_name(uint16_t patch)
{
    if (patch == SEQ_PATCH_WAVETABLE_CUSTOM) return "Wavetable: Custom";
    if (patch < SEQ_PATCH_WAVETABLE_APP_BASE || patch > SEQ_PATCH_WAVETABLE_APP_MAX) return NULL;
    uint16_t i = (uint16_t)(patch - SEQ_PATCH_WAVETABLE_APP_BASE);
    if (i >= wavetable_bank_count()) return NULL;
    return s_names[i];
}

/* One entry per preset number wavetable_bank_preset_for_patch() can return
 * (vendored, bank, builder), so every user is counted; the engine's store
 * (AMY_WAVETABLE_LADDERS) bounds how many of them hold rungs. An entry is
 * free when it has no users and is not retiring. */
#define WT_LADDER_USES ((SEQ_PATCH_WAVETABLE_MAX - SEQ_PATCH_WAVETABLE_BASE + 1) \
                        + SEQ_PATCH_WAVETABLE_APP_SLOTS + 1)
#define WT_LADDER_RETIRE_US 200000

typedef struct {
    uint16_t preset;
    uint8_t  users;
    bool     retiring;
    int64_t  retired_at;   /* esp_timer_get_time() at the last release */
} wt_ladder_use_t;

static wt_ladder_use_t s_uses[WT_LADDER_USES];
static bool s_uses_full_logged;

static wt_ladder_use_t *ladder_use_find(uint16_t preset)
{
    for (int i = 0; i < WT_LADDER_USES; i++) {
        wt_ladder_use_t *e = &s_uses[i];
        if ((e->users > 0 || e->retiring) && e->preset == preset) return e;
    }
    return NULL;
}

void wavetable_bank_ladder_acquire(uint16_t preset)
{
    wt_ladder_use_t *e = ladder_use_find(preset);
    if (e == NULL) {
        for (int i = 0; i < WT_LADDER_USES && e == NULL; i++) {
            if (s_uses[i].users == 0 && !s_uses[i].retiring) e = &s_uses[i];
        }
        if (e == NULL) {
            if (!s_uses_full_logged) {
                ESP_LOGW(TAG, "ladder table full, preset %u plays from its base",
                         (unsigned)preset);
                s_uses_full_logged = true;
            }
            return;
        }
        e->preset = preset;
    }
    if (e->users++ > 0) return;
    if (e->retiring) {
        e->retiring = false;   /* back before the free: the rungs stay */
        return;
    }
    bool built = true;
    for (uint8_t r = 0; r < AMY_WAVETABLE_LADDER_RUNGS; r++) {
        if (pcm_wavetable_ladder_build(preset, r) == 0) built = false;
    }
    if (!built) {
        ESP_LOGW(TAG, "preset %u: ladder incomplete, plays from its base",
                 (unsigned)preset);
    }
}

void wavetable_bank_ladder_release(uint16_t preset)
{
    wt_ladder_use_t *e = ladder_use_find(preset);
    if (e == NULL || e->users == 0) return;
    if (--e->users > 0) return;
    if (preset == WT_BUILDER_PRESET) return;
    e->retiring = true;
    e->retired_at = esp_timer_get_time();
}

void wavetable_bank_service(void)
{
    int64_t now = 0;
    for (int i = 0; i < WT_LADDER_USES; i++) {
        wt_ladder_use_t *e = &s_uses[i];
        if (!e->retiring) continue;
        if (now == 0) now = esp_timer_get_time();
        if (now - e->retired_at <= WT_LADDER_RETIRE_US) continue;
        pcm_wavetable_ladder_free(e->preset);
        e->retiring = false;
    }
}

#else  /* !CONFIG_AMY_WAVETABLE */

uint8_t wavetable_bank_count(void) { return 0; }
void wavetable_bank_init(void) { ESP_LOGI(TAG, "AMY_WAVETABLE off, bank idle"); }
uint16_t wavetable_bank_preset_for_patch(uint16_t patch) { (void)patch; return 0; }
const char *wavetable_bank_patch_name(uint16_t patch) { (void)patch; return NULL; }
void wavetable_bank_ladder_acquire(uint16_t preset) { (void)preset; }
void wavetable_bank_ladder_release(uint16_t preset) { (void)preset; }
void wavetable_bank_service(void) {}

#endif

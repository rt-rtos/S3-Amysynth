#include "lfo_bank.h"
#include "voice_config.h"
#include "amy.h"
#include "amy_helpers.h"
#include "synth_slots.h"
#include "synth_ui.h"
#include "sequencer_core.h"
#include "sequencer.h"
#include "note_div.h"
#include "sdkconfig.h"
#include <stdbool.h>
#include <string.h>

#if CONFIG_SEQ_LFO_SHARED

_Static_assert(AMY_SYNTH_COUNT <= LFO_BANK_NONE,
               "LFO synth numbers must stay below LFO_BANK_NONE");

_Static_assert(NOTE_DIV_PPQ == AMY_SEQUENCER_PPQ, "note_div_ticks() counts sequencer ticks");

enum { CARRIER_OSC, WOBBLE_OSC, LFO_SYNTH_OSC_COUNT };

#define LFO_SYNTH_BUS        0
#define SERVICE_PERIOD_US    (SYNTH_UI_FRAME_MS * 1000u)
#define BAR_WARP_LEAD_MAX_US (2u * SERVICE_PERIOD_US)
#define WARP_NOW             0u

typedef struct {
    bool      used;
    bool      awaiting_free;
    uint16_t  refs;
    seq_lfo_t source;
    bool      warped;
    uint32_t  last_warp_due_ms;
    uint32_t  free_after_ms;
} lfo_bank_entry_t;

static lfo_bank_entry_t s_bank[LFO_SYNTH_COUNT];

static uint32_t s_last_warped_bar_tick;

static uint8_t entry_synth(const lfo_bank_entry_t *entry)
{
    return (uint8_t)(LFO_SYNTH_BASE + (entry - s_bank));
}

static lfo_bank_entry_t *entry_of_synth(uint8_t lfo_synth)
{
    if (lfo_synth < LFO_SYNTH_BASE || lfo_synth >= LFO_SYNTH_BASE + LFO_SYNTH_COUNT) return NULL;
    return &s_bank[lfo_synth - LFO_SYNTH_BASE];
}

static seq_lfo_t source_fields_of(const seq_lfo_t *lfo)
{
    return (seq_lfo_t){
        .enabled      = true,
        .wave         = lfo->wave,
        .rate         = lfo->rate,
        .wobble_rate  = lfo->wobble_rate,
        .wobble_depth = lfo->wobble_depth,
        .wobble_reach = lfo->wobble_reach,
    };
}

static bool same_source(const seq_lfo_t *a, const seq_lfo_t *b)
{
    return a->wave == b->wave && a->rate == b->rate &&
           a->wobble_rate == b->wobble_rate && a->wobble_depth == b->wobble_depth &&
           a->wobble_reach == b->wobble_reach;
}

static bool drifts_off_bar_grid(const seq_lfo_t *source, uint16_t bpm)
{
    bool wobble_swings_rate = source->wobble_depth > 0u &&
                              source->wobble_reach != WOBBLE_REACH_DEPTH;
    if (wobble_swings_rate) return true;
    bool rate_is_capped = note_div_hz(source->rate, (float)bpm) > lfo_rate_to_capped_hz(source->rate, bpm);
    return rate_is_capped;
}

static float bar_grid_phase(uint32_t tick, note_div_t rate)
{
    uint32_t cycle_ticks = note_div_ticks(rate);
    return (float)sequencer_core_loop_pos(tick, cycle_ticks) / (float)cycle_ticks;
}

static void send_carrier_phase(uint8_t lfo_synth, float phase, uint32_t due_ms)
{
    amy_event *event = amy_helpers_event_begin();
    event->synth      = lfo_synth;
    event->osc        = CARRIER_OSC;
    event->phase_warp = phase;
    if (due_ms != WARP_NOW) event->time = due_ms;
    amy_helpers_event_send(event);
}

static void create_lfo_synth(uint8_t lfo_synth, const seq_lfo_t *source, uint16_t bpm)
{
    amy_event *event = amy_helpers_event_begin();
    event->synth          = lfo_synth;
    event->num_voices     = 1;
    event->oscs_per_voice = LFO_SYNTH_OSC_COUNT;
    event->bus            = LFO_SYNTH_BUS;
    event->synth_flags    = SYNTH_FLAGS_FREE_RUN_MOD;
    amy_helpers_event_send(event);
    voice_lfo_source_apply(lfo_synth, CARRIER_OSC, WOBBLE_OSC, source, bpm);
}

static void delete_lfo_synth(uint8_t lfo_synth)
{
    amy_event *event = amy_helpers_event_begin();
    event->synth      = lfo_synth;
    event->num_voices = 0;
    event->bus        = LFO_SYNTH_BUS;
    amy_helpers_event_send(event);
}

static lfo_bank_entry_t *find_entry_with_source(const seq_lfo_t *source)
{
    for (int i = 0; i < LFO_SYNTH_COUNT; i++)
        if (s_bank[i].used && same_source(&s_bank[i].source, source)) return &s_bank[i];
    return NULL;
}

static lfo_bank_entry_t *find_unused_entry(void)
{
    for (int i = 0; i < LFO_SYNTH_COUNT; i++)
        if (!s_bank[i].used) return &s_bank[i];
    return NULL;
}

static void lock_new_carrier_to_bar_grid(lfo_bank_entry_t *entry, uint16_t bpm)
{
    if (!sequencer_core_get_playing() || drifts_off_bar_grid(&entry->source, bpm)) return;
    send_carrier_phase(entry_synth(entry),
                       bar_grid_phase(sequencer_ticks(), entry->source.rate), WARP_NOW);
    entry->warped           = true;
    entry->last_warp_due_ms = amy_sysclock();
}

static uint8_t lfo_bank_acquire(const seq_lfo_t *lfo, uint16_t bpm)
{
    seq_lfo_t source = source_fields_of(lfo);

    lfo_bank_entry_t *shared = find_entry_with_source(&source);
    if (shared) {
        shared->refs++;
        shared->awaiting_free = false;
        return entry_synth(shared);
    }

    lfo_bank_entry_t *created = find_unused_entry();
    if (!created) return LFO_BANK_NONE;
    create_lfo_synth(entry_synth(created), &source, bpm);
    *created = (lfo_bank_entry_t){ .used = true, .refs = 1, .source = source };
    lock_new_carrier_to_bar_grid(created, bpm);
    return entry_synth(created);
}

static void lfo_bank_release(uint8_t lfo_synth)
{
    lfo_bank_entry_t *entry = entry_of_synth(lfo_synth);
    if (!entry || !entry->used || entry->refs == 0u) return;
    if (--entry->refs != 0u) return;

    /* AMY resolves an event's osc on arrival: freed early, a scheduled warp hits the osc's next owner. */
    uint32_t now_ms = amy_sysclock();
    bool warp_still_due = entry->warped && AMY_TIME_GEQ(entry->last_warp_due_ms, now_ms);
    entry->free_after_ms = warp_still_due ? entry->last_warp_due_ms : now_ms;
    entry->awaiting_free = true;
}

static void schedule_warps_for_next_bar(void)
{
    uint32_t next_bar_tick = sequencer_core_next_bar_tick();
    bool transport_playing = next_bar_tick != SEQ_TICK_NOW;
    if (!transport_playing || next_bar_tick == s_last_warped_bar_tick) return;
    uint32_t ticks_to_bar = next_bar_tick - sequencer_ticks();
    if ((uint64_t)ticks_to_bar * amy_global.us_per_tick > BAR_WARP_LEAD_MAX_US) return;

    uint32_t bar_ms = sequencer_core_tick_to_amy_ms(next_bar_tick);
    uint16_t bpm    = sequencer_core_get_bpm();
    for (int i = 0; i < LFO_SYNTH_COUNT; i++) {
        lfo_bank_entry_t *entry = &s_bank[i];
        if (!entry->used || entry->awaiting_free || drifts_off_bar_grid(&entry->source, bpm)) continue;
        send_carrier_phase(entry_synth(entry),
                           bar_grid_phase(next_bar_tick, entry->source.rate), bar_ms);
        entry->warped           = true;
        entry->last_warp_due_ms = bar_ms;
    }
    s_last_warped_bar_tick = next_bar_tick;
}

static void free_released_entries(void)
{
    uint32_t now_ms = amy_sysclock();
    for (int i = 0; i < LFO_SYNTH_COUNT; i++) {
        lfo_bank_entry_t *entry = &s_bank[i];
        if (!entry->used || !entry->awaiting_free || AMY_TIME_GEQ(entry->free_after_ms, now_ms))
            continue;
        delete_lfo_synth(entry_synth(entry));
        *entry = (lfo_bank_entry_t){0};
    }
}

void lfo_bank_init(void)
{
    memset(s_bank, 0, sizeof(s_bank));
}

void lfo_bank_service(void)
{
    schedule_warps_for_next_bar();
    free_released_entries();
}

void lfo_bank_set_bpm(uint16_t bpm)
{
    for (int i = 0; i < LFO_SYNTH_COUNT; i++) {
        if (!s_bank[i].used) continue;
        voice_lfo_source_set_rate(entry_synth(&s_bank[i]), CARRIER_OSC, WOBBLE_OSC,
                                  &s_bank[i].source, bpm);
    }
}

bool lfo_bank_bind(uint8_t modulated_synth, uint8_t mod_slot,
                   const lfo_target_map_t *map, const seq_lfo_t *lfo_or_disconnect,
                   uint16_t bpm, uint8_t *held_lfo_synth)
{
    bool lfo_runs = lfo_or_disconnect && lfo_or_disconnect->enabled && lfo_or_disconnect->targets;
    uint8_t lfo_synth = lfo_runs ? lfo_bank_acquire(lfo_or_disconnect, bpm) : LFO_BANK_NONE;
    if (lfo_synth != LFO_BANK_NONE) {
        voice_lfo_wire(modulated_synth, mod_slot, map, lfo_or_disconnect, lfo_synth);
        lfo_bank_release(*held_lfo_synth);
        *held_lfo_synth = lfo_synth;
        return true;
    }
    voice_lfo_wire(modulated_synth, mod_slot, map, LFO_BANK_DISCONNECT, LFO_BANK_NONE);
    lfo_bank_release_keep_wiring(held_lfo_synth);
    return false;
}

void lfo_bank_release_keep_wiring(uint8_t *held_lfo_synth)
{
    lfo_bank_release(*held_lfo_synth);
    *held_lfo_synth = LFO_BANK_NONE;
}

uint8_t lfo_bank_info(uint8_t index, uint16_t *refs, bool *awaiting_free, seq_lfo_t *source)
{
    if (index >= LFO_SYNTH_COUNT || !s_bank[index].used) return LFO_BANK_NONE;
    if (refs)          *refs          = s_bank[index].refs;
    if (awaiting_free) *awaiting_free = s_bank[index].awaiting_free;
    if (source)        *source        = s_bank[index].source;
    return entry_synth(&s_bank[index]);
}

#else

void lfo_bank_init(void) {}

void lfo_bank_service(void) {}

void lfo_bank_set_bpm(uint16_t bpm) { (void)bpm; }

bool lfo_bank_bind(uint8_t modulated_synth, uint8_t mod_slot,
                   const lfo_target_map_t *map, const seq_lfo_t *lfo_or_disconnect,
                   uint16_t bpm, uint8_t *held_lfo_synth)
{
    (void)modulated_synth; (void)mod_slot; (void)map; (void)lfo_or_disconnect; (void)bpm;
    *held_lfo_synth = LFO_BANK_NONE;
    return false;
}

void lfo_bank_release_keep_wiring(uint8_t *held_lfo_synth) { *held_lfo_synth = LFO_BANK_NONE; }

uint8_t lfo_bank_info(uint8_t index, uint16_t *refs, bool *awaiting_free, seq_lfo_t *source)
{
    (void)index; (void)refs; (void)awaiting_free; (void)source;
    return LFO_BANK_NONE;
}

#endif

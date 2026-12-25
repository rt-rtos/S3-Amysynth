#include "sequencer_core/seq_core_internal.h"
#include "custompatches/drone_core.h"
#include "drop_core.h"
#include "synth_ui.h"

chord_progression_t s_prog;

static prog_gen_params_t s_prog_gen_params;

void seq_prog_params_defaults(seq_prog_params_t *out)
{
    memset(out, 0, sizeof *out);
    out->enabled = false;
    out->count   = 1;
    out->entries[0] = (seq_prog_entry_t){ .root = 0, .chord_type = CHORD_MAJ7,
                                          .duration_bars = 1 };
}

void seq_progression_init(void)
{
    seq_prog_params_t defaults;
    seq_prog_params_defaults(&defaults);
    memset(&s_prog, 0, sizeof s_prog);
    for (uint8_t i = 0; i < PROG_GEN_MAX_ENTRIES; i++) {
        s_prog.entries[i] = defaults.entries[i];
    }
    s_prog.count   = defaults.count;
    s_prog.enabled = defaults.enabled;
    prog_gen_params_defaults(&s_prog_gen_params);
}

volatile bool s_chord_apply_requested = false;
volatile bool s_chord_apply_skips_bar_wait = false;

static volatile uint8_t s_min_melodic_rows = 0;

#define NOT_REQUESTED UINT32_MAX
static uint32_t s_chord_apply_requested_in_bar = NOT_REQUESTED;

#define PROG_SERVICE_PERIOD_US      (SYNTH_UI_FRAME_MS * 1000u)
#define AMY_QUEUE_TRIP_US           15000u
#define WORST_CASE_APPLY_LATENCY_US (PROG_SERVICE_PERIOD_US + AMY_QUEUE_TRIP_US)

static uint32_t apply_lead_ticks_to_catch_downbeat(void)
{
    uint32_t us_per_tick = amy_global.us_per_tick;
    return us_per_tick ? (WORST_CASE_APPLY_LATENCY_US + us_per_tick - 1u) / us_per_tick : 0u;
}

static uint32_t bar_line_tick(uint32_t bar)
{
    return s_first_bar_tick + bar * SEQ_TICKS_PER_BAR;
}

static bool prog_has_chord(void)
{
    return s_prog.enabled && s_prog.count > 0;
}

typedef struct {
    bool         valid;
    uint32_t     sounds_from_tick;
    uint8_t      root;
    chord_type_t chord_type;
} next_chord_change_t;
static volatile next_chord_change_t s_next_change;
static _Atomic uint32_t s_next_change_seqlock;

static bool seqlock_is_mid_write(uint32_t sequence)
{
    return sequence & 1u;
}

static void prog_publish_next_change(bool valid, uint32_t sounds_from_tick, uint8_t root,
                                     chord_type_t chord_type)
{
    uint32_t sequence = atomic_load_explicit(&s_next_change_seqlock, memory_order_relaxed);
    atomic_store_explicit(&s_next_change_seqlock, sequence + 1u, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
    s_next_change.valid            = valid;
    s_next_change.sounds_from_tick = sounds_from_tick;
    s_next_change.root             = root;
    s_next_change.chord_type       = chord_type;
    atomic_store_explicit(&s_next_change_seqlock, sequence + 2u, memory_order_release);
}

bool sequencer_core_progression_chord_due_by(uint32_t fire_tick, uint8_t *root,
                                             chord_type_t *chord_type)
{
    uint32_t sequence = atomic_load_explicit(&s_next_change_seqlock, memory_order_acquire);
    if (seqlock_is_mid_write(sequence)) return false;
    bool         valid            = s_next_change.valid;
    uint32_t     sounds_from_tick = s_next_change.sounds_from_tick;
    uint8_t      next_root        = s_next_change.root;
    chord_type_t next_chord_type  = s_next_change.chord_type;
    atomic_thread_fence(memory_order_acquire);
    bool torn = atomic_load_explicit(&s_next_change_seqlock, memory_order_relaxed) != sequence;
    if (torn) return false;

    if (!valid || (int32_t)(fire_tick - sounds_from_tick) < 0) return false;
    if (root)       *root       = next_root;
    if (chord_type) *chord_type = next_chord_type;
    return true;
}

static uint8_t arp_scale_for_chord(chord_type_t chord_type)
{
    switch (chord_type) {
        case CHORD_MIN:
            return QUANTIZER_SCALE_NATURAL_MINOR;
        case CHORD_MIN7:
        case CHORD_MIN9:
        case CHORD_MIN6:
            return QUANTIZER_SCALE_DORIAN;
        case CHORD_DOM7:
        case CHORD_DOM9:
            return QUANTIZER_SCALE_MIXOLYDIAN;
        case CHORD_SUS2:
        case CHORD_SUS4:
            return QUANTIZER_SCALE_MAJOR_PENTATONIC;
        case CHORD_DIM:
        case CHORD_M7B5:
            return QUANTIZER_SCALE_LOCRIAN;
        case CHORD_AUG:
            return QUANTIZER_SCALE_WHOLE_TONE;
        case CHORD_MAJ:
        case CHORD_MAJ6:
        case CHORD_MAJ7:
        case CHORD_MAJ9:
        default:
            return QUANTIZER_SCALE_MAJOR;
    }
}

static struct {
    bool         valid;
    uint8_t      root;
    uint8_t      scale_index;
    chord_type_t chord_type;
    uint32_t     sounds_from_tick;
} s_prog_applied;

static void prog_notify_chord_followers(void)
{
    arp_core_request_reschedule();
    if (drop_get_quant_mode() == ARP_QUANT_CHORD) drop_core_request_reschedule();
    drone_core_progression_chord_changed();
}

static void apply_current_chord_on_ui_task(uint32_t sounds_from_tick)
{
    if (s_prog.count == 0) return;
    const seq_prog_entry_t *entry = &s_prog.entries[s_prog.current];

    for (uint8_t layer_idx = 0; layer_idx < s_num_layers; layer_idx++) {
        seq_layer_t *layer = &s_layers[layer_idx];
        if (layer->type != SEQ_LAYER_MELODIC) continue;
        layer->chord_mode = true;
        layer->chord_root = entry->root;
        layer->chord_type = entry->chord_type;
    }
    seq_refresh_melodic_layers();

    s_prog_applied.root             = entry->root;
    s_prog_applied.scale_index      = arp_scale_for_chord(entry->chord_type);
    s_prog_applied.chord_type       = entry->chord_type;
    s_prog_applied.sounds_from_tick = sounds_from_tick;
    s_prog_applied.valid            = true;
    prog_notify_chord_followers();
}

static void prog_withdraw_applied_chord(void)
{
    if (!s_prog_applied.valid) return;
    s_prog_applied.valid = false;
    s_prog_applied.sounds_from_tick = SEQ_TICK_NOW;
    prog_notify_chord_followers();
}

bool sequencer_core_progression_applied_scale(uint8_t *root, uint8_t *scale_index)
{
    if (!s_prog_applied.valid) return false;
    if (root)        *root        = s_prog_applied.root;
    if (scale_index) *scale_index = s_prog_applied.scale_index;
    return true;
}

bool sequencer_core_progression_applied_chord(uint8_t *root, chord_type_t *chord_type,
                                              uint32_t *sounds_from_tick)
{
    if (!s_prog_applied.valid) return false;
    if (root)             *root             = s_prog_applied.root;
    if (chord_type)       *chord_type       = s_prog_applied.chord_type;
    if (sounds_from_tick) *sounds_from_tick = s_prog_applied.sounds_from_tick;
    return true;
}

static seq_grown_layers_mask_t grow_melodic_layers_to_min_rows(void)
{
    uint8_t min_rows = s_min_melodic_rows;
    s_min_melodic_rows = 0;
    if (min_rows == 0) return 0;

    seq_grown_layers_mask_t grown_layers_mask = 0;
    for (uint8_t layer_idx = 0; layer_idx < s_num_layers; layer_idx++) {
        const seq_layer_t *layer = &s_layers[layer_idx];
        if (layer->type != SEQ_LAYER_MELODIC || layer->num_tracks >= min_rows) continue;
        if (sequencer_core_set_layer_tracks(layer_idx, min_rows)) {
            grown_layers_mask |= (seq_grown_layers_mask_t)(1u << layer_idx);
        }
    }
    return grown_layers_mask;
}

static seq_grown_layers_mask_t apply_requested_chord_on_ui_task(uint32_t bars_at_landing)
{
    if (!s_chord_apply_requested) {
        s_chord_apply_requested_in_bar = NOT_REQUESTED;
        return 0;
    }

    bool hold_for_bar_line = s_prog.apply_at_bar && s_playing && !s_chord_apply_skips_bar_wait;
    if (hold_for_bar_line) {
        if (s_chord_apply_requested_in_bar == NOT_REQUESTED) {
            s_chord_apply_requested_in_bar = seq_bars_elapsed();
        }
        bool would_land_before_next_bar_line = bars_at_landing == s_chord_apply_requested_in_bar;
        if (would_land_before_next_bar_line) return 0;
    }

    s_chord_apply_requested_in_bar = NOT_REQUESTED;
    s_chord_apply_requested = false;
    s_chord_apply_skips_bar_wait = false;

    seq_grown_layers_mask_t grown_layers_mask = grow_melodic_layers_to_min_rows();
    if (prog_has_chord()) {
        apply_current_chord_on_ui_task(hold_for_bar_line ? bar_line_tick(bars_at_landing)
                                                          : SEQ_TICK_NOW);
    } else {
        seq_refresh_melodic_layers();
        prog_withdraw_applied_chord();
    }
    return grown_layers_mask;
}

static uint32_t current_entry_end_bar(void)
{
    return s_prog.entry_start_bar + s_prog.entries[s_prog.current].duration_bars;
}

static uint8_t following_entry(void)
{
    return (uint8_t)((s_prog.current + 1) % s_prog.count);
}

static void service_entry_advance(uint32_t bars_at_landing)
{
    uint32_t end_bar = current_entry_end_bar();
    if (bars_at_landing < end_bar) return;

    s_prog.current = following_entry();
    s_prog.entry_start_bar = end_bar;
    apply_current_chord_on_ui_task(bar_line_tick(end_bar));

    const seq_prog_entry_t *entry = &s_prog.entries[s_prog.current];
    ESP_LOGI(TAG, "progression -> entry %u (root=%u type=%u)",
             s_prog.current, entry->root, (unsigned)entry->chord_type);
}

seq_grown_layers_mask_t sequencer_core_progression_service(void)
{
    uint32_t bars_at_landing = seq_bars_elapsed_ahead(apply_lead_ticks_to_catch_downbeat());

    seq_grown_layers_mask_t grown_layers_mask = apply_requested_chord_on_ui_task(bars_at_landing);

    if (!prog_has_chord() || !s_playing) {
        prog_publish_next_change(false, 0, 0, CHORD_MAJ);
        return grown_layers_mask;
    }

    service_entry_advance(bars_at_landing);

    const seq_prog_entry_t *next = &s_prog.entries[following_entry()];
    prog_publish_next_change(true, bar_line_tick(current_entry_end_bar()),
                             next->root, next->chord_type);
    return grown_layers_mask;
}

void sequencer_core_progression_grow_rows_at_apply(uint8_t min_rows)
{
    if (min_rows > SEQ_MAX_TRACKS) min_rows = SEQ_MAX_TRACKS;
    s_min_melodic_rows = min_rows;
}

static void restart_current_entry_at_next_bar(void)
{
    s_prog.entry_start_bar = seq_bars_elapsed() + 1;
    if (s_prog.enabled) s_chord_apply_requested = true;
}

void sequencer_core_progression_set_enabled(bool enabled)
{
    s_prog.enabled = enabled;
    if (!enabled) {
        for (uint8_t layer_idx = 0; layer_idx < s_num_layers; layer_idx++) {
            s_layers[layer_idx].chord_mode = false;
        }
        s_chord_apply_requested = true;
    } else if (s_prog.count > 0) {
        s_prog.current = 0;
        restart_current_entry_at_next_bar();
    }
}

bool sequencer_core_progression_get_enabled(void) { return s_prog.enabled; }

void sequencer_core_progression_set_apply_at_bar(bool at_bar)
{
    s_prog.apply_at_bar = at_bar;
}

bool sequencer_core_progression_get_apply_at_bar(void)
{
    return s_prog.apply_at_bar;
}

#define PROG_FALLBACK_DURATION_BARS 4

void sequencer_core_progression_set_entry(uint8_t idx, uint8_t root,
                                          chord_type_t chord_type,
                                          uint8_t duration_bars)
{
    bool would_leave_empty_entries = idx > s_prog.count;
    if (idx >= PROG_GEN_MAX_ENTRIES || would_leave_empty_entries) return;

    seq_prog_entry_t *entry = &s_prog.entries[idx];
    entry->root          = root % SEMITONES_PER_OCTAVE;
    entry->chord_type    = (chord_type < CHORD_TYPE_COUNT) ? chord_type : CHORD_MAJ;
    entry->duration_bars = (duration_bars > 0) ? duration_bars : PROG_FALLBACK_DURATION_BARS;

    if (idx == s_prog.count) s_prog.count++;
    if (s_prog.enabled && idx == s_prog.current) s_chord_apply_requested = true;
}

void sequencer_core_progression_get_entry(uint8_t idx, uint8_t *root,
                                          chord_type_t *chord_type,
                                          uint8_t *duration_bars)
{
    seq_prog_entry_t entry = { .root = 0, .chord_type = CHORD_MAJ, .duration_bars = 1 };
    if (idx < s_prog.count && idx < PROG_GEN_MAX_ENTRIES) entry = s_prog.entries[idx];
    if (root)          *root          = entry.root;
    if (chord_type)    *chord_type    = entry.chord_type;
    if (duration_bars) *duration_bars = entry.duration_bars;
}

void sequencer_core_progression_set_count(uint8_t count)
{
    if (count > PROG_GEN_MAX_ENTRIES) count = PROG_GEN_MAX_ENTRIES;
    s_prog.count = count;
    if (s_prog.current >= s_prog.count && s_prog.count > 0) {
        s_prog.current = 0;
        restart_current_entry_at_next_bar();
    }
}

uint8_t sequencer_core_progression_get_count(void) { return s_prog.count; }
uint8_t sequencer_core_progression_get_current(void) { return s_prog.current; }

uint8_t sequencer_core_progression_bars_in_current(void)
{
    if (!s_playing || !prog_has_chord()) return 0;
    uint32_t bars = seq_bars_elapsed();
    if (bars < s_prog.entry_start_bar) return 0;
    return (uint8_t)(bars - s_prog.entry_start_bar);
}

#define PROG_NEW_ENTRY_MAX_BARS 4

static uint8_t new_entry_bars_matching_position(uint8_t position)
{
    return position <= PROG_NEW_ENTRY_MAX_BARS ? position : PROG_NEW_ENTRY_MAX_BARS;
}

bool sequencer_core_progression_add_entry(void)
{
    if (s_prog.count >= PROG_GEN_MAX_ENTRIES) return false;
    uint8_t new_count = (uint8_t)(s_prog.count + 1);
    s_prog.entries[s_prog.count] = (seq_prog_entry_t){
        .root          = 0,
        .chord_type    = CHORD_MAJ,
        .duration_bars = new_entry_bars_matching_position(new_count),
    };
    s_prog.count = new_count;
    return true;
}

void sequencer_core_progression_delete_entry(uint8_t idx)
{
    if (idx >= s_prog.count || s_prog.count <= 1) return;
    for (uint8_t i = idx; i + 1 < s_prog.count; i++) {
        s_prog.entries[i] = s_prog.entries[i + 1];
    }
    s_prog.count--;

    if (s_prog.current > idx) {
        s_prog.current--;
    } else if (s_prog.current == idx) {
        if (s_prog.current >= s_prog.count) s_prog.current = 0;
        restart_current_entry_at_next_bar();
    }
}

void sequencer_core_progression_set_gen_params(const prog_gen_params_t *params)
{
    if (params == NULL) return;
    s_prog_gen_params = *params;
}

void sequencer_core_progression_get_gen_params(prog_gen_params_t *out)
{
    if (out == NULL) return;
    *out = s_prog_gen_params;
}

void sequencer_core_set_layer_chord(uint8_t layer_idx,
                                    uint8_t root,
                                    chord_type_t chord_type)
{
    if (layer_idx >= s_num_layers) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return;
    layer->chord_mode = true;
    layer->chord_root = root % SEMITONES_PER_OCTAVE;
    layer->chord_type = chord_type;
    s_chord_apply_requested = true;
}

void sequencer_core_clear_layer_chord(uint8_t layer_idx)
{
    if (layer_idx >= s_num_layers) return;
    s_layers[layer_idx].chord_mode = false;
    s_chord_apply_requested = true;
}

void sequencer_core_get_layer_chord(uint8_t layer_idx, bool *chord_mode,
                                    uint8_t *root, chord_type_t *chord_type)
{
    if (layer_idx >= s_num_layers) return;
    const seq_layer_t *layer = &s_layers[layer_idx];
    if (chord_mode) *chord_mode = layer->chord_mode;
    if (root)       *root       = layer->chord_root;
    if (chord_type) *chord_type = layer->chord_type;
}

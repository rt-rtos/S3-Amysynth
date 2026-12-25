#include "sequencer_core/seq_core_internal.h"
#include "seq_clamp.h"
#include "custompatches/clip_player.h"
#include "custompatches/drone_core.h"
#include "drop_core.h"

uint8_t  s_last_playhead_step[SEQ_MAX_LAYERS];
uint8_t  s_track_source_note[SEQ_MAX_LAYERS][SEQ_MAX_TRACKS];
uint32_t s_first_bar_tick = 0;
uint8_t  s_track_last_plain_note[SEQ_MAX_LAYERS][SEQ_MAX_TRACKS];

#define FULL_STEP_GATE_PCT   100u
#define OFFBEAT_DETACH_TICKS 2u

#define DOWNBEAT_ACCENT           0.30f
#define HALF_BEAT_ACCENT          0.16f
#define GHOST_STEP_CUT            0.04f
#define UNACCENTED_VELOCITY       0.62f
#define VELOCITY_SPREAD_PER_TRACK 0.02f
#define MIN_ACCENTED_VELOCITY     0.45f

enum { WITHOUT_AUDITION = false, WITH_AUDITION = true };

static uint32_t bar_line_after(uint32_t tick)
{
    return (tick / SEQ_TICKS_PER_BAR + 1u) * SEQ_TICKS_PER_BAR;
}

static uint32_t bar_line_at_or_after(uint32_t tick)
{
    return ((tick + SEQ_TICKS_PER_BAR - 1) / SEQ_TICKS_PER_BAR) * SEQ_TICKS_PER_BAR;
}

uint32_t seq_bars_elapsed_ahead(uint32_t ahead_ticks)
{
    uint32_t tick = sequencer_ticks() + ahead_ticks;
    if (tick < s_first_bar_tick) return 0;
    return (tick - s_first_bar_tick) / SEQ_TICKS_PER_BAR;
}

uint32_t seq_bars_elapsed(void)
{
    return seq_bars_elapsed_ahead(0);
}

uint32_t sequencer_core_next_bar_tick(void)
{
    if (!s_playing) return SEQ_TICK_NOW;
    return bar_line_after(sequencer_ticks());
}

uint32_t sequencer_core_next_period_tick(uint32_t period_ticks)
{
    if (!s_playing || period_ticks == 0) return SEQ_TICK_NOW;
    uint32_t now = sequencer_ticks();
    return now + period_ticks - sequencer_core_loop_pos(now, period_ticks);
}

uint32_t sequencer_core_tick_to_amy_ms(uint32_t tick)
{
    uint32_t now_ms = amy_sysclock();
    if (tick == SEQ_TICK_NOW) return now_ms;
    int32_t ticks_ahead = (int32_t)(tick - sequencer_ticks());
    if (ticks_ahead <= 0) return now_ms;
    return now_ms + (uint32_t)((uint64_t)ticks_ahead * amy_global.us_per_tick / 1000u);
}

uint32_t sequencer_core_first_bar_tick(void)
{
    return s_first_bar_tick;
}

int32_t sequencer_core_ticks_since_first_bar(void)
{
    return (int32_t)(sequencer_ticks() - s_first_bar_tick);
}

uint32_t sequencer_core_loop_pos(uint32_t tick, uint32_t period_ticks)
{
    if (period_ticks == 0) return 0;
    /* tick can lie before s_first_bar_tick: subtracting first would wrap. */
    return (tick % period_ticks + period_ticks - s_first_bar_tick % period_ticks) % period_ticks;
}

_Atomic uint32_t s_event_block_tick = 0;
_Atomic bool     s_event_block_set  = false;

void sequencer_core_block_events_from(uint32_t first_blocked_tick)
{
    atomic_store_explicit(&s_event_block_tick, first_blocked_tick, memory_order_relaxed);
    atomic_store_explicit(&s_event_block_set, true, memory_order_release);
    sequencer_set_periodic_horizon(first_blocked_tick);
}

void sequencer_core_unblock_events(void)
{
    sequencer_clear_periodic_horizon();
    atomic_store_explicit(&s_event_block_set, false, memory_order_release);
}

static void kill_layer_voices(const seq_layer_t *layer)
{
    for (uint8_t track = 0; track < layer->num_tracks; track++) {
        seq_kill_synth_voices(layer->synth_id[track]);
    }
}

static void kill_layers_arp_and_drop_voices(void)
{
    for (uint8_t i = 0; i < s_num_layers; i++) {
        kill_layer_voices(&s_layers[i]);
    }
    seq_kill_synth_voices(SEQ_ARP_SYNTH);
    seq_kill_synth_voices(DROP_SYNTH);
    seq_kill_synth_voices(DROP_SUB_SYNTH);
}

void sequencer_core_kill_sequenced_voices(void)
{
    kill_layers_arp_and_drop_voices();
    seq_kill_synth_voices(DRONE_SYNTH_MAIN);
    seq_kill_synth_voices(DRONE_SYNTH_SUB);
}

void sequencer_core_mute_all_tracks(void)
{
    for (uint8_t i = 0; i < s_num_layers; i++) {
        uint8_t num_tracks = s_layers[i].num_tracks;
        for (uint8_t track = 0; track < num_tracks; track++) {
            sequencer_core_set_track_mute(i, track, true);
        }
    }
}

_Static_assert(SEQ_MAX_TRACKS <= 8, "a layer's mute mask is one byte, one bit per track");

static uint8_t layer_mute_mask(const seq_layer_t *layer)
{
    uint8_t mask = 0;
    for (uint8_t track = 0; track < layer->num_tracks; track++) {
        if (layer->mute[track]) mask |= (uint8_t)(1u << track);
    }
    return mask;
}

void sequencer_core_get_mute_masks(uint8_t muted_tracks_by_layer[SEQ_MAX_LAYERS])
{
    for (uint8_t i = 0; i < SEQ_MAX_LAYERS; i++) {
        muted_tracks_by_layer[i] = (i < s_num_layers) ? layer_mute_mask(&s_layers[i]) : 0;
    }
}

void sequencer_core_set_mute_masks(const uint8_t muted_tracks_by_layer[SEQ_MAX_LAYERS])
{
    for (uint8_t i = 0; i < s_num_layers; i++) {
        for (uint8_t track = 0; track < s_layers[i].num_tracks; track++) {
            bool muted = (muted_tracks_by_layer[i] & (1u << track)) != 0;
            sequencer_core_set_track_mute(i, track, muted);
        }
    }
}

static uint32_t enabled_progression_bars(void)
{
    if (!sequencer_core_progression_get_enabled()) return 0;
    uint32_t bars = 0;
    uint8_t entry_count = sequencer_core_progression_get_count();
    for (uint8_t i = 0; i < entry_count; i++) {
        uint8_t duration_bars;
        sequencer_core_progression_get_entry(i, NULL, NULL, &duration_bars);
        bars += duration_bars;
    }
    return bars;
}

static uint32_t longest_track_bars(void)
{
    uint32_t longest = 0;
    for (uint8_t i = 0; i < s_num_layers; i++) {
        const seq_layer_t *layer = &s_layers[i];
        uint32_t loop_bars = (layer->num_steps + SEQ_STEPS_PER_BAR - 1u) / SEQ_STEPS_PER_BAR;
        if (loop_bars == 0) loop_bars = 1;
        for (uint8_t track = 0; track < layer->num_tracks; track++) {
            uint32_t track_bars = loop_bars * seq_track_loops_per_play(layer, track);
            if (track_bars > longest) longest = track_bars;
        }
    }
    return longest;
}

uint8_t sequencer_core_pattern_period_bars(void)
{
    uint32_t bars = enabled_progression_bars();
    if (bars == 0) bars = longest_track_bars();
    return SEQ_CLAMP_U8(bars, 1, UINT8_MAX);
}

typedef struct {
    uint32_t on;
    uint32_t off;
} note_tags_t;
_Static_assert(sizeof(note_tags_t) == SEQ_TAGS_PER_NOTE * sizeof(uint32_t),
               "a note takes one sequencer tag for its note-on and one for its note-off");

#define STEP_CELLS_PER_LAYER  (SEQ_MAX_TRACKS * SEQ_MAX_STEPS)
#define FIRST_EXTRA_TONE      1

static inline note_tags_t step_tags(uint8_t layer_idx, uint8_t track, uint8_t step)
{
    uint32_t on = SEQ_STEP_TAG_BASE
                + (uint32_t)layer_idx * (STEP_CELLS_PER_LAYER * SEQ_TAGS_PER_NOTE)
                + (uint32_t)track * SEQ_MAX_STEPS
                + step;
    return (note_tags_t){ .on = on, .off = on + STEP_CELLS_PER_LAYER };
}

static inline note_tags_t audition_tags(uint8_t layer_idx, uint8_t track, uint8_t tone)
{
    uint32_t track_in_all_layers = (uint32_t)layer_idx * SEQ_MAX_TRACKS + track;
    if (tone < FIRST_EXTRA_TONE) {
        uint32_t on = SEQ_AUDITION_TAG_BASE + track_in_all_layers;
        return (note_tags_t){ .on = on, .off = on + SEQ_TRACKS_IN_ALL_LAYERS };
    }
    uint32_t extra_tone = track_in_all_layers * SEQ_CHORD_EXTRA_NOTES
                        + (tone - FIRST_EXTRA_TONE);
    uint32_t on = SEQ_CHORD_AUDITION_TAG_BASE + extra_tone * SEQ_TAGS_PER_NOTE;
    return (note_tags_t){ .on = on, .off = on + 1u };
}

_Static_assert(SEQ_TRIG_EVENT_SLOTS >= SEQ_TRIG_TAG_COUNT + SEQ_CHORD_TAG_COUNT,
               "the one-shot event budget holds one event per one-shot tag");
_Static_assert(SEQ_MAX_RATCHET * 3 * SEQ_TAGS_PER_NOTE <= SEQ_TRIG_MAX_EVENTS_PER_STEP,
               "the one-shot event budget holds every ratchet hit of a 3-tone chord");

void seq_emit_clear_tag(uint32_t tag)
{
    amy_event *e = amy_helpers_event_begin();
    e->ticks[TICKS_TAG]    = tag;
    e->ticks[TICKS_TICK]   = 0;
    e->ticks[TICKS_PERIOD] = 0;
    amy_helpers_event_send(e);
}

static void clear_note_tags(note_tags_t tags)
{
    seq_emit_clear_tag(tags.on);
    seq_emit_clear_tag(tags.off);
}

static void clear_audition_tones_from(uint8_t layer_idx, uint8_t track, uint8_t first_tone)
{
    for (uint8_t tone = first_tone; tone < SEQ_CHORD_MAX_NOTES; tone++) {
        clear_note_tags(audition_tags(layer_idx, track, tone));
    }
}

static void clear_pending_chord_tones(uint8_t layer_idx, uint8_t track)
{
    sequencer_core_trig_cancel_track_chord_tones(layer_idx, track);
    clear_audition_tones_from(layer_idx, track, FIRST_EXTRA_TONE);
}

static int fold_within_half_octave(int semitones)
{
    const int half = SEMITONES_PER_OCTAVE / 2;
    return ((semitones % SEMITONES_PER_OCTAVE) + SEMITONES_PER_OCTAVE + half)
           % SEMITONES_PER_OCTAVE - half;
}

static int semitones_from_first_chord(const seq_layer_t *layer, uint8_t root)
{
    if (!s_prog.enabled || s_prog.count == 0) return 0;
    if (!layer->chord_mode) return 0;
    return (int)root - (int)s_prog.entries[0].root;
}

int seq_track_transpose_semitones(const seq_layer_t *layer, uint8_t track, uint8_t root)
{
    switch ((seq_follow_t)layer->follow[track]) {
        case SEQ_FOLLOW_ROOT:
            return fold_within_half_octave(semitones_from_first_chord(layer, root));
        case SEQ_FOLLOW_OFF:
            return 0;
        case SEQ_FOLLOW_CHORD:
        default:
            return semitones_from_first_chord(layer, root);
    }
}

uint8_t seq_track_fire_notes_for_root(const seq_layer_t *layer, uint8_t track,
                                      uint8_t stored_note, uint8_t root,
                                      uint8_t out[SEQ_CHORD_MAX_NOTES])
{
    if (!SEQ_NOTE_IS_CHORD_SLOT(stored_note)) {
        if (layer->follow[track] == SEQ_FOLLOW_ROOT) {
            int note = (int)stored_note + seq_track_transpose_semitones(layer, track, root);
            out[0] = seq_clamp_layer_note(layer,
                                          (uint8_t)SEQ_CLAMP_INT(note, 0, SEQ_MIDI_NOTE_MAX));
        } else {
            out[0] = stored_note;
        }
        return 1;
    }
    return seq_chords_resolve(SEQ_CHORD_SLOT_OF_NOTE(stored_note),
                              seq_track_transpose_semitones(layer, track, root), out);
}

uint8_t seq_track_fire_notes(const seq_layer_t *layer, uint8_t track,
                             uint8_t stored_note, uint8_t out[SEQ_CHORD_MAX_NOTES])
{
    return seq_track_fire_notes_for_root(layer, track, stored_note, layer->chord_root, out);
}

static float with_metric_accent(float velocity, uint8_t step)
{
    uint8_t step_in_beat = step % SEQ_STEPS_PER_QUARTER;
    if (step_in_beat == 0) return velocity + DOWNBEAT_ACCENT;
    if (step_in_beat == SEQ_STEPS_PER_QUARTER / 2) return velocity + HALF_BEAT_ACCENT;
    return velocity - GHOST_STEP_CUT;
}

static float humanizing_offset(uint8_t step)
{
    static const float offsets[SEQ_STEPS_PER_QUARTER] = { 0.015f, -0.02f, 0.01f, -0.015f };
    return offsets[step % SEQ_STEPS_PER_QUARTER];
}

float seq_step_velocity(const seq_layer_t *layer, uint8_t track, uint8_t step)
{
    if (!CONFIG_SEQ_MELODIC_EXPRESSIVE_DEFAULTS) return 1.0f;

    float track_level = UNACCENTED_VELOCITY + VELOCITY_SPREAD_PER_TRACK * (float)track;
    float accented = with_metric_accent(track_level, step) + humanizing_offset(step);
    accented = SEQ_CLAMP_F32(accented, MIN_ACCENTED_VELOCITY, 1.0f);

    float accent_depth = (float)layer->groove_pct * 0.01f;
    return 1.0f - accent_depth * (1.0f - accented);
}

static seq_solo_change_cb_t s_solo_change_cb = NULL;
static seq_transport_change_cb_t s_transport_change_cb = NULL;

static bool s_arp_solo = false;
static bool s_drop_solo[DROP_VOICE_COUNT];

bool sequencer_core_any_solo(void)
{
    if (s_arp_solo || s_drop_solo[DROP_VOICE_MAIN] || s_drop_solo[DROP_VOICE_SUB]) return true;
    for (uint8_t i = 0; i < s_num_layers; i++) {
        for (uint8_t track = 0; track < s_layers[i].num_tracks; track++) {
            if (s_layers[i].solo[track]) return true;
        }
    }
    return false;
}

bool seq_track_audible(const seq_layer_t *layer, uint8_t track)
{
    if (sequencer_core_any_solo()) {
        return layer->solo[track];
    }
    return !layer->mute[track];
}

uint8_t seq_clamp_layer_note(const seq_layer_t *layer, uint8_t note)
{
    if (layer->type == SEQ_LAYER_DRUM) {
        return SEQ_CLAMP_U8(note, SEQ_DRUM_NOTE_MIN, SEQ_DRUM_NOTE_MAX);
    }
    return SEQ_CLAMP_U8(note, SEQ_MELODIC_NOTE_MIN, SEQ_MELODIC_NOTE_MAX);
}

static uint8_t resolve_track_note(const seq_layer_t *layer, uint8_t source_note)
{
    return seq_resolve_track_note_for_chord(layer, source_note,
                                            layer->chord_root,
                                            layer->chord_type);
}

uint8_t seq_resolve_track_note_for_chord(const seq_layer_t *layer,
                                         uint8_t source_note, uint8_t root,
                                         chord_type_t chord_type)
{
    if (layer->type != SEQ_LAYER_MELODIC) {
        return seq_clamp_layer_note(layer, source_note);
    }

    if (SEQ_NOTE_IS_CHORD_SLOT(source_note)) {
        return source_note;
    }

    if (layer->chord_mode) {
        uint8_t snapped = quantizer_snap_to_chord(source_note, root, chord_type);
        return seq_clamp_layer_note(layer, snapped);
    }

    return seq_resolve_scale_note(layer, source_note);
}

uint8_t seq_resolve_scale_note(const seq_layer_t *layer, uint8_t note)
{
    if (!s_quantizer.enabled) {
        return seq_clamp_layer_note(layer, note);
    }

    const quantizer_scale_t *scale = quantizer_get_scale(s_quantizer.scale_index);
    uint8_t snapped = quantizer_snap_to_scale(note, s_quantizer.root_note, scale);
    return seq_clamp_layer_note(layer, snapped);
}

_Static_assert(SEQ_MAX_TRACKS <= QUANTIZER_VOICE_MAX_ROWS,
               "one quantizer_voice_chord() call voices every track of a layer");

void seq_resolve_layer_notes_off_render_task(uint8_t layer_idx, uint8_t root,
                                             chord_type_t type, uint8_t out_notes[SEQ_MAX_TRACKS])
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    const uint8_t *source_note = s_track_source_note[layer_idx];
    uint8_t num_tracks = layer->num_tracks;
    if (num_tracks > SEQ_MAX_TRACKS) num_tracks = SEQ_MAX_TRACKS;

    if (layer->type != SEQ_LAYER_MELODIC || !layer->chord_mode) {
        for (uint8_t track = 0; track < num_tracks; track++) {
            out_notes[track] = resolve_track_note(layer, source_note[track]);
        }
        return;
    }

    uint8_t voiced_source[SEQ_MAX_TRACKS] = {0};
    uint8_t voiced_note[SEQ_MAX_TRACKS];
    uint8_t voiced_track[SEQ_MAX_TRACKS];
    uint8_t voiced_count = 0;
    for (uint8_t track = 0; track < num_tracks; track++) {
        if (SEQ_NOTE_IS_CHORD_SLOT(source_note[track])) {
            out_notes[track] = source_note[track];
        } else if (layer->follow[track] != SEQ_FOLLOW_CHORD) {
            out_notes[track] = seq_resolve_scale_note(layer, source_note[track]);
        } else {
            voiced_track[voiced_count] = track;
            voiced_source[voiced_count++] = source_note[track];
        }
    }
    quantizer_voice_chord(voiced_source, voiced_count, root, type, voiced_note);
    for (uint8_t i = 0; i < voiced_count; i++) {
        out_notes[voiced_track[i]] = seq_clamp_layer_note(layer, voiced_note[i]);
    }
}

static inline uint32_t loop_pos_to_amy_phase(uint32_t loop_pos, uint32_t period)
{
    return (loop_pos + s_first_bar_tick % period) % period;
}

static inline uint32_t track_period(const seq_layer_t *layer, uint8_t track)
{
    return seq_layer_loop_ticks(layer) * seq_track_loops_per_play(layer, track);
}

static inline uint32_t step_on_pos(const seq_layer_t *layer, uint8_t track,
                                   uint8_t step, uint32_t period)
{
    int32_t on_pos = (int32_t)(SEQ_LOOP_POS_OF_STEP_0 + step * SEQ_TICKS_PER_STEP)
                    + (int32_t)seq_step_swing_ticks(layer, step)
                    + (int32_t)layer->step_nudge[track][step];
    while (on_pos < SEQ_LOOP_POS_OF_STEP_0) on_pos += (int32_t)period;
    uint32_t on_pos_in_period = (uint32_t)on_pos % period;
    if (on_pos_in_period == 0) on_pos_in_period = SEQ_LOOP_POS_OF_STEP_0;
    return on_pos_in_period;
}

static inline uint32_t step_gate_ticks(const seq_layer_t *layer, uint8_t step)
{
    if (layer->gate_pct == SEQ_GATE_HOLD) return UINT32_MAX;
    uint32_t gate_ticks = ((uint32_t)SEQ_TICKS_PER_STEP * layer->gate_pct + 50u) / 100u;
    if (layer->gate_pct <= FULL_STEP_GATE_PCT && layer->type != SEQ_LAYER_DRUM &&
        SEQ_STEP_IS_OFFBEAT(step) && gate_ticks > OFFBEAT_DETACH_TICKS) {
        gate_ticks -= OFFBEAT_DETACH_TICKS;
    }
    if (gate_ticks < 1) gate_ticks = 1;
    return gate_ticks;
}

static uint32_t ticks_to_next_trig(const seq_layer_t *layer, uint8_t track, uint8_t step,
                                   uint32_t period)
{
    uint32_t on_pos = step_on_pos(layer, track, step, period);
    uint32_t nearest = period;
    for (uint8_t other = 0; other < layer->num_steps; other++) {
        if (other == step || !layer->grid[track][other]) continue;
        uint32_t distance = (step_on_pos(layer, track, other, period) + period - on_pos) % period;
        if (distance == 0) distance = period;
        if (distance < nearest) nearest = distance;
    }
    return nearest;
}

uint32_t seq_step_hold_ticks(const seq_layer_t *layer, uint8_t track, uint8_t step)
{
    uint32_t period   = track_period(layer, track);
    uint32_t distance = ticks_to_next_trig(layer, track, step, period);
    uint32_t hold     = step_gate_ticks(layer, step);
    uint32_t max_hold = distance - 1;
    if (hold > max_hold) hold = max_hold;
    if (hold < 1) hold = 1;
    return hold;
}

static bool step_plays_every_period(const seq_layer_t *layer, uint8_t track, uint8_t step)
{
    return s_playing && layer->grid[track][step]
        && seq_track_audible(layer, track)
        && !sequencer_core_step_needs_one_shots(layer, track, step);
}

static uint8_t offset_step_note(const seq_layer_t *layer, uint8_t track, uint8_t step)
{
    uint8_t note     = layer->step_note[track][step];
    int8_t semitones = layer->step_pitch_ofs[track][step];
    if (semitones == 0) return note;
    return (uint8_t)SEQ_CLAMP_INT((int)note + semitones, 0, SEQ_MIDI_NOTE_MAX);
}

static uint32_t step_note_off_pos(uint32_t on_pos, uint32_t hold, uint32_t period)
{
    uint32_t off_pos = (on_pos + hold) % period;
    if (off_pos >= SEQ_LOOP_POS_OF_STEP_0) return off_pos;

    uint32_t last_pos_before_first_step = period - 1;
    bool note_starts_before_last_pos = hold > 1;
    return note_starts_before_last_pos ? last_pos_before_first_step : SEQ_LOOP_POS_OF_STEP_0;
}

static void empty_accumulating_tag(uint32_t tag)
{
    seq_emit_clear_tag(tag);
}

void seq_emit_step_leaving_previous_note_off(uint8_t layer_idx, uint8_t track, uint8_t step)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    note_tags_t tags = step_tags(layer_idx, track, step);

    if (!step_plays_every_period(layer, track, step)) {
        clear_note_tags(tags);
        return;
    }

    uint32_t period   = track_period(layer, track);
    uint32_t hold     = seq_step_hold_ticks(layer, track, step);
    uint32_t on_pos   = step_on_pos(layer, track, step, period);
    uint32_t off_pos  = step_note_off_pos(on_pos, hold, period);
    float    velocity = seq_trimmed_step_velocity(layer, track, step);
    uint8_t  synth    = layer->synth_id[track];
    uint8_t  note     = offset_step_note(layer, track, step);

    empty_accumulating_tag(tags.on);
    amy_helpers_note_send_duty(synth, note, velocity,
                               tags.on, loop_pos_to_amy_phase(on_pos, period), period,
                               seq_step_wavetable_duty(layer, track, step));
    empty_accumulating_tag(tags.off);
    if (!seq_note_off_cuts_sample(layer)) {
        amy_helpers_note_send(synth, note, 0.0f,
                              tags.off, loop_pos_to_amy_phase(off_pos, period), period);
    }
}

void seq_emit_track(uint8_t layer_idx, uint8_t track)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    for (uint8_t step = 0; step < layer->num_steps; step++) {
        seq_emit_step_leaving_previous_note_off(layer_idx, track, step);
    }
}

void seq_resync_layer(uint8_t layer_idx)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    for (uint8_t track = 0; track < layer->num_tracks; track++) {
        seq_emit_track(layer_idx, track);
    }
}

static void clear_track_step_tags(uint8_t layer_idx, uint8_t track)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    for (uint8_t step = 0; step < layer->num_steps; step++) {
        clear_note_tags(step_tags(layer_idx, track, step));
    }
}

void seq_clear_layer_step_tags(uint8_t layer_idx)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    for (uint8_t track = 0; track < layer->num_tracks; track++) {
        clear_track_step_tags(layer_idx, track);
    }
}

void seq_clear_layer_schedule(uint8_t layer_idx)
{
    seq_clear_layer_step_tags(layer_idx);
    sequencer_core_trig_cancel_layer(layer_idx);
}

void seq_clear_track_tags(uint8_t layer_idx, uint8_t track)
{
    clear_track_step_tags(layer_idx, track);
    clear_audition_tones_from(layer_idx, track, 0);
}

static void kill_notes_that_lost_their_note_off(const seq_layer_t *layer, uint8_t track)
{
    seq_kill_synth_voices(layer->synth_id[track]);
}

static uint32_t schedule_audition(uint8_t layer_idx, uint8_t track,
                                  const uint8_t *notes, uint8_t note_count)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    const uint8_t like_step = 0;

    float velocity = seq_step_velocity(layer, track, like_step)
                     * seq_track_amp_trim(layer, track);
    if (velocity > 1.0f) velocity = 1.0f;

    uint32_t tick_on = sequencer_ticks() + SEQ_AUDITION_DELAY_TICKS;
    uint32_t hold    = step_gate_ticks(layer, like_step);
    if (hold > SEQ_TICKS_PER_STEP) hold = SEQ_TICKS_PER_STEP;
    uint32_t tick_off = tick_on + hold;
    float duty = seq_step_wavetable_duty(layer, track, like_step);

    uint8_t synth = layer->synth_id[track];
    bool send_note_offs = !seq_note_off_cuts_sample(layer);
    for (uint8_t tone = 0; tone < note_count; tone++) {
        note_tags_t tags = audition_tags(layer_idx, track, tone);
        amy_helpers_note_send_duty(synth, notes[tone], velocity,
                                   tags.on, tick_on, SEQ_ONE_SHOT, duty);
        if (send_note_offs) {
            amy_helpers_note_send(synth, notes[tone], 0.0f, tags.off, tick_off, SEQ_ONE_SHOT);
        }
    }
    return tick_on;
}

static void audition_track_note(uint8_t layer_idx, uint8_t track, uint8_t resolved_note)
{
    uint8_t tones[SEQ_CHORD_MAX_NOTES];
    uint8_t tone_count = seq_track_fire_notes(&s_layers[layer_idx], track, resolved_note, tones);
    if (tone_count == 0) return;

    uint32_t tick_on = schedule_audition(layer_idx, track, tones, tone_count);
    if (SEQ_NOTE_IS_CHORD_SLOT(resolved_note)) {
        clear_audition_tones_from(layer_idx, track, tone_count);
    }
    ESP_LOGI(TAG, "L%d T%d note -> %d (preview @ tick %lu)",
             layer_idx + 1, track + 1, resolved_note, (unsigned long)tick_on);
}

static void apply_track_note(uint8_t layer_idx, uint8_t track,
                             uint8_t resolved_note, bool audition)
{
    seq_layer_t *layer = &s_layers[layer_idx];
    uint8_t previous_note = layer->track_base_note[track];
    bool changed = previous_note != resolved_note;
    if (!changed && !audition) return;

    if (changed && SEQ_NOTE_IS_CHORD_SLOT(previous_note)) {
        clear_pending_chord_tones(layer_idx, track);
    }

    layer->track_base_note[track] = resolved_note;
    for (uint8_t step = 0; step < layer->num_steps; step++) {
        layer->step_note[track][step] = resolved_note;
    }
    seq_emit_track(layer_idx, track);
    if (layer->type == SEQ_LAYER_MELODIC) {
        kill_notes_that_lost_their_note_off(layer, track);
    }

    if (audition) audition_track_note(layer_idx, track, resolved_note);
}

static void refresh_track_note(uint8_t layer_idx, uint8_t track, bool audition)
{
    if (layer_idx >= s_num_layers) return;
    const seq_layer_t *layer = &s_layers[layer_idx];
    if (track >= layer->num_tracks) return;

    uint8_t resolved[SEQ_MAX_TRACKS];
    seq_resolve_layer_notes_off_render_task(layer_idx, layer->chord_root, layer->chord_type,
                                            resolved);
    apply_track_note(layer_idx, track, resolved[track], audition);

    if (layer->type == SEQ_LAYER_MELODIC && layer->chord_mode) {
        for (uint8_t other = 0; other < layer->num_tracks; other++) {
            if (other == track) continue;
            apply_track_note(layer_idx, other, resolved[other], WITHOUT_AUDITION);
        }
    }
}

void seq_refresh_melodic_layers(void)
{
    for (uint8_t layer_idx = 0; layer_idx < s_num_layers; layer_idx++) {
        const seq_layer_t *layer = &s_layers[layer_idx];
        if (layer->type != SEQ_LAYER_MELODIC) continue;
        for (uint8_t track = 0; track < layer->num_tracks; track++) {
            refresh_track_note(layer_idx, track, WITHOUT_AUDITION);
        }
    }
}

static bool gate_outlasts_step(uint16_t gate_pct)
{
    return gate_pct > FULL_STEP_GATE_PCT;
}

static void cut_long_note_of_removed_step(const seq_layer_t *layer, uint8_t track)
{
    if (gate_outlasts_step(layer->gate_pct)) {
        seq_kill_synth_voices(layer->synth_id[track]);
    }
}

void sequencer_core_set_step(uint8_t layer_idx, uint8_t track,
                             uint8_t step, bool state)
{
    if (layer_idx >= s_num_layers) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (track >= layer->num_tracks || step >= layer->num_steps) return;
    if (layer->grid[track][step] == state) return;
    layer->grid[track][step] = state;
    seq_emit_track(layer_idx, track);
    if (!state) cut_long_note_of_removed_step(layer, track);
}

static void unschedule_second_half(uint8_t layer_idx, uint8_t track)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    bool had_steps = false;
    for (uint8_t step = SEQ_STEPS_DEFAULT; step < SEQ_MAX_STEPS; step++) {
        had_steps |= layer->grid[track][step];
        clear_note_tags(step_tags(layer_idx, track, step));
    }
    if (had_steps) kill_notes_that_lost_their_note_off(layer, track);
}

bool sequencer_core_set_layer_steps(uint8_t layer_idx, uint8_t num_steps)
{
    if (layer_idx >= s_num_layers) return false;
    if (num_steps != SEQ_STEPS_DEFAULT && num_steps != SEQ_MAX_STEPS) return false;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->num_steps == num_steps) return true;

    for (uint8_t track = 0; track < layer->num_tracks; track++) {
        if (num_steps == SEQ_MAX_STEPS) {
            seq_layer_copy_first_half(layer, track);
        } else {
            unschedule_second_half(layer_idx, track);
        }
    }
    layer->num_steps = num_steps;
    seq_resync_layer(layer_idx);
    return true;
}

void sequencer_core_clear_track_pattern(uint8_t layer_idx, uint8_t track)
{
    if (layer_idx >= s_num_layers) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (track >= layer->num_tracks) return;
    seq_layer_clear_track_steps_except_notes(layer, track);
    seq_emit_track(layer_idx, track);
    seq_kill_synth_voices(layer->synth_id[track]);
}

uint8_t sequencer_core_get_current_step(uint8_t layer_idx)
{
    if (layer_idx >= s_num_layers) return 0;
    if (s_playing) {
        s_last_playhead_step[layer_idx] = seq_playhead_step(&s_layers[layer_idx], sequencer_ticks());
    }
    return s_last_playhead_step[layer_idx];
}

#if CONFIG_SEQ_OOM_RESYNC
void sequencer_core_oom_service(void)
{
    static uint32_t s_seen_oom_count = 0;
    static bool     s_resync_pending = false;
    uint32_t oom_count = amy_get_oom_count();
    if (oom_count != s_seen_oom_count) {
        s_seen_oom_count = oom_count;
        s_resync_pending = true;
        return;
    }
    if (!s_resync_pending) return;
    s_resync_pending = false;
    ESP_LOGW(TAG, "AMY oom count %lu settled - resyncing all layers",
             (unsigned long)oom_count);
    for (uint8_t i = 0; i < s_num_layers; i++) {
        seq_resync_layer(i);
    }
    arp_core_request_reschedule();
    drop_core_request_reschedule();
}
#endif

static bool s_silent_preroll_setting = false;
bool s_preroll_is_silent = false;

void sequencer_core_set_silent_preroll(bool silent_preroll)
{
    s_silent_preroll_setting = silent_preroll;
}

bool sequencer_core_get_silent_preroll(void)
{
    return s_silent_preroll_setting;
}

bool sequencer_core_in_silent_preroll(void)
{
    return s_playing && s_preroll_is_silent
        && sequencer_core_ticks_since_first_bar() < 0;
}

static void restart_progression(void)
{
    s_prog.entry_start_bar = 0;
    s_prog.current = 0;
    if (s_prog.enabled) {
        s_chord_apply_skips_bar_wait = true;
        s_chord_apply_requested = true;
    }
}

static void align_first_bar_to_bar_line(void)
{
    s_first_bar_tick = bar_line_at_or_after(sequencer_ticks());
}

static void apply_silent_preroll_setting(void)
{
    s_preroll_is_silent = s_silent_preroll_setting;
    if (s_preroll_is_silent) {
        sequencer_set_periodic_start(s_first_bar_tick);
    } else {
        sequencer_clear_periodic_start();
    }
}

static void start_transport(void)
{
    align_first_bar_to_bar_line();
    apply_silent_preroll_setting();
    restart_progression();
    for (uint8_t i = 0; i < s_num_layers; i++) {
        sequencer_core_trig_forget_layer_history(i);
        seq_resync_layer(i);
    }
    arp_core_request_reschedule();
    drop_core_request_reschedule();
    clip_player_on_transport(true);
}

static void stop_and_silence(void)
{
    arp_core_cancel_schedule();
    drop_core_cancel_schedule();
    for (uint8_t i = 0; i < s_num_layers; i++) {
        s_last_playhead_step[i] = seq_playhead_step(&s_layers[i], sequencer_ticks());
        seq_clear_layer_schedule(i);
    }
    kill_layers_arp_and_drop_voices();
    clip_player_on_transport(false);
}

void sequencer_core_set_playing(bool playing)
{
    if (s_playing == playing) return;
    seq_shut_out_layer_readers();
    s_playing = playing;
    if (playing) {
        start_transport();
    } else {
        stop_and_silence();
    }
    seq_let_in_layer_readers();
    if (s_transport_change_cb) s_transport_change_cb(s_playing);
}

bool sequencer_core_get_playing(void)
{
    return s_playing;
}

void sequencer_core_set_transport_change_cb(seq_transport_change_cb_t cb)
{
    s_transport_change_cb = cb;
}

static bool is_defined_chord(uint8_t note)
{
    return SEQ_NOTE_IS_CHORD_SLOT(note) && seq_chords_is_defined(SEQ_CHORD_SLOT_OF_NOTE(note));
}

void sequencer_core_set_track_midi_note(uint8_t layer_idx, uint8_t track,
                                        uint8_t midi_note)
{
    if (!seq_track_exists(layer_idx, track)) return;
    const seq_layer_t *layer = &s_layers[layer_idx];

    bool assigns_chord = layer->type == SEQ_LAYER_MELODIC && is_defined_chord(midi_note);
    if (!assigns_chord) {
        midi_note = seq_clamp_layer_note(layer, midi_note);
        s_track_last_plain_note[layer_idx][track] = midi_note;
    }

    s_track_source_note[layer_idx][track] = midi_note;
    refresh_track_note(layer_idx, track, WITH_AUDITION);

    if (layer->type == SEQ_LAYER_MELODIC && seq_layer_needs_voice_rebuild(layer_idx)) {
        seq_rebuild_layer(layer_idx);
    }
}

uint8_t sequencer_core_get_track_resolved_note(uint8_t layer_idx, uint8_t track)
{
    if (!seq_track_exists(layer_idx, track)) return 0;
    return s_layers[layer_idx].track_base_note[track];
}

uint8_t sequencer_core_get_track_source_note(uint8_t layer_idx, uint8_t track)
{
    if (!seq_track_exists(layer_idx, track)) return 0;
    return s_track_source_note[layer_idx][track];
}

static void fall_back_to_last_plain_note(uint8_t layer_idx, uint8_t track)
{
    uint8_t note = s_track_last_plain_note[layer_idx][track];
    bool never_set = note == 0;
    if (never_set) note = SEQ_MIDI_NOTE_C4;
    s_track_source_note[layer_idx][track] =
        seq_clamp_layer_note(&s_layers[layer_idx], note);
}

void sequencer_core_chord_slot_changed(uint8_t chord_slot)
{
    if (chord_slot >= SEQ_CHORD_SLOTS) return;
    uint8_t chord_note = SEQ_NOTE_OF_CHORD_SLOT(chord_slot);
    bool deleted = !seq_chords_is_defined(chord_slot);

    for (uint8_t i = 0; i < s_num_layers; i++) {
        const seq_layer_t *layer = &s_layers[i];
        if (layer->type != SEQ_LAYER_MELODIC) continue;
        bool chord_in_use = false;
        for (uint8_t track = 0; track < layer->num_tracks; track++) {
            if (s_track_source_note[i][track] != chord_note) continue;
            chord_in_use = true;
            clear_pending_chord_tones(i, track);
            if (deleted) fall_back_to_last_plain_note(i, track);
            refresh_track_note(i, track, WITHOUT_AUDITION);
        }
        if (chord_in_use && seq_layer_needs_voice_rebuild(i)) {
            seq_rebuild_layer(i);
        }
    }
}

void sequencer_core_audition_chord(uint8_t layer_idx, uint8_t track,
                                   const seq_chord_t *chord)
{
    if (!seq_track_exists(layer_idx, track) || chord == NULL) return;
    if (s_layers[layer_idx].type != SEQ_LAYER_MELODIC) return;

    uint8_t tones[SEQ_CHORD_MAX_NOTES];
    uint8_t tone_count = 0;
    for (uint8_t i = 0; i < SEQ_CHORD_MAX_NOTES; i++) {
        bool empty = chord->notes[i] == 0;
        if (empty) continue;
        tones[tone_count++] = sequencer_core_clamp_melodic_note(chord->notes[i]);
    }
    if (tone_count == 0) {
        clear_audition_tones_from(layer_idx, track, FIRST_EXTRA_TONE);
        return;
    }
    clear_audition_tones_from(layer_idx, track, tone_count);
    schedule_audition(layer_idx, track, tones, tone_count);
}

static inline uint32_t not_before_step_0(uint32_t loop_pos)
{
    return loop_pos < SEQ_LOOP_POS_OF_STEP_0 ? SEQ_LOOP_POS_OF_STEP_0 : loop_pos;
}

static inline note_tags_t arp_note_tags(uint32_t tag_pair_base)
{
    return (note_tags_t){ .on = tag_pair_base, .off = tag_pair_base + 1 };
}

void sequencer_core_arp_emit_note(uint32_t tag_pair_base, uint8_t midi_note,
                                  float velocity, uint32_t on_pos,
                                  uint32_t gate_ticks, uint32_t period_ticks)
{
    if (!s_playing) return;

    note_tags_t tags = arp_note_tags(tag_pair_base);
    if (tags.off > SEQ_ARP_TAG_MAX) {
        ESP_LOGE(TAG, "arp tag %u out of range (max %u) - dropped",
                 (unsigned)tag_pair_base, (unsigned)SEQ_ARP_TAG_MAX);
        return;
    }

    if (period_ticks == 0) return;
    uint32_t off_pos = not_before_step_0((on_pos + gate_ticks) % period_ticks);
    on_pos = not_before_step_0(on_pos);

    amy_helpers_note_send(SEQ_ARP_SYNTH, midi_note, velocity,
                          tags.on, loop_pos_to_amy_phase(on_pos, period_ticks), period_ticks);
    amy_helpers_note_send(SEQ_ARP_SYNTH, midi_note, 0.0f,
                          tags.off, loop_pos_to_amy_phase(off_pos, period_ticks), period_ticks);
}

void sequencer_core_arp_clear_note(uint32_t tag_pair_base)
{
    clear_note_tags(arp_note_tags(tag_pair_base));
}

enum { DROP_OFF_TAG_OFFSET = 0, DROP_ON_TAG_OFFSET = 1 };
_Static_assert(DROP_OFF_TAG_OFFSET < DROP_ON_TAG_OFFSET,
               "AMY fires one tick's events in tag order: note-off before the next note-on");

static inline note_tags_t drop_note_tags(uint32_t tag_pair_base)
{
    return (note_tags_t){ .off = tag_pair_base + DROP_OFF_TAG_OFFSET,
                          .on  = tag_pair_base + DROP_ON_TAG_OFFSET };
}

void sequencer_core_drop_emit_note(uint8_t synth, uint32_t tag_pair_base,
                                   uint8_t midi_note, float velocity,
                                   uint32_t on_pos, uint32_t gate_ticks,
                                   uint32_t period_ticks)
{
    if (!s_playing) return;
    if (synth != DROP_SYNTH && synth != DROP_SUB_SYNTH) return;
    note_tags_t tags = drop_note_tags(tag_pair_base);
    if (tags.off < SEQ_DROP_TAG_BASE || tags.on > SEQ_DROP_TAG_MAX) {
        ESP_LOGE(TAG, "drop tag %u out of range (%u..%u) - dropped",
                 (unsigned)tag_pair_base, (unsigned)SEQ_DROP_TAG_BASE,
                 (unsigned)SEQ_DROP_TAG_MAX);
        return;
    }
    if (period_ticks == 0) return;
    on_pos %= period_ticks;
    uint32_t off_pos = not_before_step_0((on_pos + gate_ticks) % period_ticks);
    on_pos = not_before_step_0(on_pos);

    amy_helpers_note_send(synth, midi_note, velocity,
                          tags.on, loop_pos_to_amy_phase(on_pos, period_ticks), period_ticks);
    amy_helpers_note_send(synth, midi_note, 0.0f,
                          tags.off, loop_pos_to_amy_phase(off_pos, period_ticks), period_ticks);
}

void sequencer_core_drop_clear_note(uint32_t tag_pair_base)
{
    note_tags_t tags = drop_note_tags(tag_pair_base);
    seq_emit_clear_tag(tags.off);
    seq_emit_clear_tag(tags.on);
}

void sequencer_core_set_track_loops_per_play(uint8_t layer_idx, uint8_t track,
                                             seq_loops_per_play_t loops_per_play)
{
    if (!seq_track_exists(layer_idx, track)) return;
    s_layers[layer_idx].loops_per_play[track] = (uint8_t)loops_per_play;
    seq_emit_track(layer_idx, track);
}

seq_loops_per_play_t sequencer_core_get_track_loops_per_play(uint8_t layer_idx,
                                                             uint8_t track)
{
    if (!seq_track_exists(layer_idx, track)) return SEQ_PLAY_1_IN_1;
    uint8_t loops_per_play = s_layers[layer_idx].loops_per_play[track];
    switch (loops_per_play) {
        case SEQ_PLAY_1_IN_2:
        case SEQ_PLAY_1_IN_4:
        case SEQ_PLAY_1_IN_8:
            return (seq_loops_per_play_t)loops_per_play;
        default:
            return SEQ_PLAY_1_IN_1;
    }
}

void sequencer_core_set_layer_swing_pct(uint8_t layer_idx, uint8_t swing_pct)
{
    if (layer_idx >= s_num_layers) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    uint8_t clamped = SEQ_CLAMP_U8(swing_pct, 0, SEQ_SWING_PCT_MAX);
    if (layer->swing_pct == clamped) return;
    layer->swing_pct = clamped;
    seq_resync_layer(layer_idx);
}

uint8_t sequencer_core_get_layer_swing_pct(uint8_t layer_idx)
{
    if (layer_idx >= s_num_layers) return 0;
    return s_layers[layer_idx].swing_pct;
}

void sequencer_core_set_layer_gate_pct(uint8_t layer_idx, uint16_t gate_pct_or_hold)
{
    if (layer_idx >= s_num_layers) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    uint16_t clamped = (gate_pct_or_hold == SEQ_GATE_HOLD)
                       ? SEQ_GATE_HOLD
                       : SEQ_CLAMP_U16(gate_pct_or_hold, SEQ_GATE_PCT_MIN, SEQ_GATE_PCT_MAX);
    uint16_t previous = layer->gate_pct;
    if (previous == clamped) return;
    layer->gate_pct = clamped;
    seq_resync_layer(layer_idx);
    if (gate_outlasts_step(previous) && clamped < previous) {
        kill_layer_voices(layer);
    }
}

uint16_t sequencer_core_get_layer_gate_pct(uint8_t layer_idx)
{
    if (layer_idx >= s_num_layers) return 0;
    return s_layers[layer_idx].gate_pct;
}

void sequencer_core_set_melodic_portamento_ms(uint8_t layer_idx, uint16_t ms)
{
    if (layer_idx >= s_num_layers) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return;
    uint16_t clamped = SEQ_CLAMP_U16(ms, 0, SEQ_MELODIC_PORTAMENTO_MAX_MS);
    if (layer->portamento_ms == clamped) return;
    layer->portamento_ms = clamped;
    sequencer_core_push_melodic_portamento(layer_idx);
}

uint16_t sequencer_core_get_melodic_portamento_ms(uint8_t layer_idx)
{
    if (layer_idx >= s_num_layers) return 0;
    return s_layers[layer_idx].portamento_ms;
}

void sequencer_core_set_melodic_groove_pct(uint8_t layer_idx, uint8_t groove_pct)
{
    if (layer_idx >= s_num_layers) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return;
    uint8_t clamped = SEQ_CLAMP_U8(groove_pct, 0, 100);
    if (layer->groove_pct == clamped) return;
    layer->groove_pct = clamped;
    seq_resync_layer(layer_idx);
}

uint8_t sequencer_core_get_melodic_groove_pct(uint8_t layer_idx)
{
    if (layer_idx >= s_num_layers) return 0;
    return s_layers[layer_idx].groove_pct;
}

static void kill_track_if_inaudible(const seq_layer_t *layer, uint8_t track)
{
    if (!seq_track_audible(layer, track)) {
        seq_kill_synth_voices(layer->synth_id[track]);
    }
}

void sequencer_core_set_track_mute(uint8_t layer_idx, uint8_t track, bool mute)
{
    if (!seq_track_exists(layer_idx, track)) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->mute[track] == mute) return;
    layer->mute[track] = mute;
    seq_emit_track(layer_idx, track);
    kill_track_if_inaudible(layer, track);
}

bool sequencer_core_get_track_mute(uint8_t layer_idx, uint8_t track)
{
    if (!seq_track_exists(layer_idx, track)) return false;
    return s_layers[layer_idx].mute[track];
}

static void switch_steps_between_periodic_and_one_shot(uint8_t layer_idx, uint8_t track)
{
    seq_emit_track(layer_idx, track);
}

void sequencer_core_set_track_follow(uint8_t layer_idx, uint8_t track,
                                     seq_follow_t mode)
{
    if (!seq_track_exists(layer_idx, track)) return;
    if ((unsigned)mode >= SEQ_FOLLOW_COUNT) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return;
    if (layer->follow[track] == (uint8_t)mode) return;
    layer->follow[track] = (uint8_t)mode;
    refresh_track_note(layer_idx, track, WITHOUT_AUDITION);
    if (track < layer->num_tracks) switch_steps_between_periodic_and_one_shot(layer_idx, track);
}

seq_follow_t sequencer_core_get_track_follow(uint8_t layer_idx, uint8_t track)
{
    if (!seq_track_exists(layer_idx, track)) return SEQ_FOLLOW_CHORD;
    return (seq_follow_t)s_layers[layer_idx].follow[track];
}

void sequencer_core_apply_solo_flags(void)
{
    for (uint8_t i = 0; i < s_num_layers; i++) {
        const seq_layer_t *layer = &s_layers[i];
        seq_resync_layer(i);
        for (uint8_t track = 0; track < layer->num_tracks; track++) {
            kill_track_if_inaudible(layer, track);
        }
    }
    if (s_solo_change_cb) s_solo_change_cb(sequencer_core_any_solo());
}

void sequencer_core_set_track_solo(uint8_t layer_idx, uint8_t track, bool solo)
{
    if (!seq_track_exists(layer_idx, track)) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->solo[track] == solo) return;
    layer->solo[track] = solo;
    sequencer_core_apply_solo_flags();
}

void sequencer_core_set_arp_solo(bool solo)
{
    if (s_arp_solo == solo) return;
    s_arp_solo = solo;
    sequencer_core_apply_solo_flags();
}

bool sequencer_core_get_arp_solo(void)
{
    return s_arp_solo;
}

void sequencer_core_set_drop_solo(uint8_t drop_voice, bool solo)
{
    if (drop_voice >= DROP_VOICE_COUNT || s_drop_solo[drop_voice] == solo) return;
    s_drop_solo[drop_voice] = solo;
    sequencer_core_apply_solo_flags();
}

bool sequencer_core_get_drop_solo(uint8_t drop_voice)
{
    return drop_voice < DROP_VOICE_COUNT && s_drop_solo[drop_voice];
}

void sequencer_core_clear_all_solos(void)
{
    bool any_cleared = s_arp_solo || s_drop_solo[DROP_VOICE_MAIN] || s_drop_solo[DROP_VOICE_SUB];
    s_arp_solo = false;
    s_drop_solo[DROP_VOICE_MAIN] = false;
    s_drop_solo[DROP_VOICE_SUB]  = false;
    for (uint8_t i = 0; i < s_num_layers; i++) {
        for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
            any_cleared |= s_layers[i].solo[track];
            s_layers[i].solo[track] = false;
        }
    }
    if (any_cleared) sequencer_core_apply_solo_flags();
}

void sequencer_core_set_solo_change_cb(seq_solo_change_cb_t cb)
{
    s_solo_change_cb = cb;
}

bool sequencer_core_get_track_solo(uint8_t layer_idx, uint8_t track)
{
    if (!seq_track_exists(layer_idx, track)) return false;
    return s_layers[layer_idx].solo[track];
}

#include "sequencer_core/seq_core_internal.h"
#include "seq_clamp.h"
#include "xorshift32.h"

#define LAST_STEP_NONE           0xFFu
#define TRANSFORM_SPAN_SEMITONES 12
#define TRANSFORM_RAMP_LOOPS     (TRANSFORM_SPAN_SEMITONES + 1u)
#define PCT_TO_UNIT              0.01f
#define NOTE_OFF_VELOCITY        0.0f
#define RATCHET_HIT_UNUSED       0u

static int32_t s_layer_loop_index[SEQ_MAX_LAYERS];
static uint8_t s_layer_last_evaluated_step[SEQ_MAX_LAYERS];
bool s_track_prev_step_passed[SEQ_MAX_LAYERS][SEQ_MAX_TRACKS];

static uint32_t s_trig_rng_state = 0xA53C9E17u;

static inline uint8_t trig_random_below_100(void)
{
    uint32_t random = xorshift32_next(&s_trig_rng_state);
    return (uint8_t)(random % 100u);
}

static inline uint32_t layer_loop_in_cycle(uint8_t layer_idx, uint32_t cycle_loops)
{
    int32_t remainder = s_layer_loop_index[layer_idx] % (int32_t)cycle_loops;
    return (uint32_t)(remainder < 0 ? remainder + (int32_t)cycle_loops : remainder);
}

enum { FIRST_TONE, FIRST_EXTRA_TONE };
enum { NOTE_ON_TAG, NOTE_OFF_TAG };

static inline uint32_t first_tag_of_tone(uint8_t layer_idx, uint8_t track, uint8_t tone)
{
    uint32_t track_index = (uint32_t)layer_idx * SEQ_MAX_TRACKS + track;
    if (tone == FIRST_TONE) return SEQ_TRIG_TAG_BASE + track_index * SEQ_TAGS_PER_NOTE;

    uint32_t extra_tone_index = track_index * SEQ_CHORD_EXTRA_NOTES
                              + (uint32_t)(tone - FIRST_EXTRA_TONE);
    return SEQ_CHORD_TAG_BASE + extra_tone_index * SEQ_TAGS_PER_NOTE;
}

static inline uint32_t tone_pending_ons_tag(uint8_t layer_idx, uint8_t track, uint8_t tone)
{
    return first_tag_of_tone(layer_idx, track, tone) + NOTE_ON_TAG;
}

static inline uint32_t tone_pending_offs_tag(uint8_t layer_idx, uint8_t track, uint8_t tone)
{
    return first_tag_of_tone(layer_idx, track, tone) + NOTE_OFF_TAG;
}

static void cancel_pending_tones_from(uint8_t layer_idx, uint8_t track, uint8_t first_tone)
{
    for (uint8_t tone = first_tone; tone < SEQ_CHORD_MAX_NOTES; tone++) {
        seq_emit_clear_tag(tone_pending_ons_tag(layer_idx, track, tone));
        seq_emit_clear_tag(tone_pending_offs_tag(layer_idx, track, tone));
    }
}

void sequencer_core_trig_cancel_track_chord_tones(uint8_t layer_idx, uint8_t track)
{
    if (layer_idx >= SEQ_MAX_LAYERS || track >= SEQ_MAX_TRACKS) return;
    cancel_pending_tones_from(layer_idx, track, FIRST_EXTRA_TONE);
}

void sequencer_core_trig_cancel_track(uint8_t layer_idx, uint8_t track)
{
    if (layer_idx >= SEQ_MAX_LAYERS || track >= SEQ_MAX_TRACKS) return;
    cancel_pending_tones_from(layer_idx, track, FIRST_TONE);
}

void sequencer_core_trig_cancel_layer(uint8_t layer_idx)
{
    if (layer_idx >= SEQ_MAX_LAYERS) return;
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
        cancel_pending_tones_from(layer_idx, track, FIRST_TONE);
    }
}

void sequencer_core_trig_forget_layer_history(uint8_t layer_idx)
{
    if (layer_idx >= SEQ_MAX_LAYERS) return;
    s_layer_loop_index[layer_idx] = 0;
    s_layer_last_evaluated_step[layer_idx] = LAST_STEP_NONE;
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
        s_track_prev_step_passed[layer_idx][track] = false;
    }
}

void sequencer_core_trig_forget_all_history(void)
{
    for (uint8_t layer_idx = 0; layer_idx < SEQ_MAX_LAYERS; layer_idx++) {
        sequencer_core_trig_forget_layer_history(layer_idx);
    }
}

static inline bool ratchet_hit_is_used(uint8_t hit)
{
    return (hit & SEQ_RATCHET_HIT_USED) != 0;
}

static inline bool track_follows_chord_root(const seq_layer_t *layer, uint8_t track)
{
    return layer->type == SEQ_LAYER_MELODIC && layer->follow[track] == SEQ_FOLLOW_ROOT;
}

bool sequencer_core_step_needs_one_shots(const seq_layer_t *layer, uint8_t track, uint8_t step)
{
    if (track >= SEQ_MAX_TRACKS || step >= SEQ_MAX_STEPS) return false;
    return layer->step_prob[track][step]              != SEQ_STEP_PROB_ALWAYS_PCT
        || layer->step_ratchet[track][step]           != SEQ_STEP_SINGLE_HIT
        || ratchet_hit_is_used(layer->step_ratchet_hit[track][step][0])
        || layer->step_every_n_loops[track][step]     > SEQ_STEP_EVERY_LOOP
        || layer->step_needs_prev_passed[track][step] != 0
        || layer->step_transform[track][step]         != (uint8_t)SEQ_STEP_TRANSFORM_NONE
        || SEQ_NOTE_IS_CHORD_SLOT(layer->step_note[track][step])
        || track_follows_chord_root(layer, track);
}

bool sequencer_core_ratchet_hits_valid(const seq_ratchet_hit_t *hits, uint8_t hit_count)
{
    if (!hits || hit_count < 1 || hit_count > SEQ_MAX_RATCHET) return false;
    for (uint8_t i = 0; i < hit_count; i++) {
        if (!ratchet_hit_is_used(hits[i])) return false;
        uint8_t tick_in_step = SEQ_RATCHET_HIT_TICK(hits[i]);
        if (tick_in_step >= SEQ_TICKS_PER_STEP) return false;
        if (i > 0 &&
            tick_in_step < SEQ_RATCHET_HIT_TICK(hits[i - 1]) + SEQ_RATCHET_HIT_MIN_GAP_TICKS) {
            return false;
        }
        int8_t semitones = SEQ_RATCHET_HIT_PITCH(hits[i]);
        if (semitones < -SEQ_RATCHET_HIT_PITCH_MAX || semitones > SEQ_RATCHET_HIT_PITCH_MAX) {
            return false;
        }
    }
    return true;
}

static void make_even_ratchet_hits(uint8_t hit_count, seq_ratchet_hit_t hits[SEQ_MAX_RATCHET])
{
    for (uint8_t i = 0; i < SEQ_MAX_RATCHET; i++) {
        hits[i] = i < hit_count
                ? SEQ_RATCHET_HIT_MAKE((unsigned)i * SEQ_TICKS_PER_STEP / hit_count, 0)
                : RATCHET_HIT_UNUSED;
    }
}

static uint8_t resolve_ratchet_hits(const seq_layer_t *layer, uint8_t track,
                                    uint8_t step, seq_ratchet_hit_t out[SEQ_MAX_RATCHET])
{
    const seq_ratchet_hit_t *custom_hits = layer->step_ratchet_hit[track][step];
    if (!ratchet_hit_is_used(custom_hits[0])) {
        uint8_t even_count = SEQ_CLAMP_U8(layer->step_ratchet[track][step], 1, SEQ_MAX_RATCHET);
        make_even_ratchet_hits(even_count, out);
        return even_count;
    }
    uint8_t custom_count = 0;
    while (custom_count < SEQ_MAX_RATCHET && ratchet_hit_is_used(custom_hits[custom_count])) {
        out[custom_count] = custom_hits[custom_count];
        custom_count++;
    }
    for (uint8_t i = custom_count; i < SEQ_MAX_RATCHET; i++) out[i] = RATCHET_HIT_UNUSED;
    return custom_count;
}

static uint8_t ratchet_hits_within_event_budget(uint8_t hit_count, uint8_t tone_count)
{
    if (tone_count == 0) return 0;
    uint32_t events_per_hit = SEQ_TAGS_PER_NOTE * tone_count;
    uint8_t affordable_hits = (uint8_t)(SEQ_TRIG_MAX_EVENTS_PER_STEP / events_per_hit);
    return hit_count < affordable_hits ? hit_count : affordable_hits;
}

static bool draw_transform_semitones(uint8_t layer_idx, const seq_layer_t *layer,
                                     uint8_t track, uint8_t step, int *semitones)
{
    switch ((seq_step_transform_t)layer->step_transform[track][step]) {
        case SEQ_STEP_TRANSFORM_RANDOM:
            *semitones = (int)(trig_random_below_100() % (2u * TRANSFORM_SPAN_SEMITONES + 1u))
                         - TRANSFORM_SPAN_SEMITONES;
            return true;
        case SEQ_STEP_TRANSFORM_RAMP_UP:
            *semitones = (int)layer_loop_in_cycle(layer_idx, TRANSFORM_RAMP_LOOPS);
            return true;
        case SEQ_STEP_TRANSFORM_RAMP_DOWN:
            *semitones = -(int)layer_loop_in_cycle(layer_idx, TRANSFORM_RAMP_LOOPS);
            return true;
        case SEQ_STEP_TRANSFORM_NONE:
        default:
            return false;
    }
}

static inline uint8_t clamp_midi_note(int note)
{
    return (uint8_t)SEQ_CLAMP_INT(note, 0, SEQ_MIDI_NOTE_MAX);
}

static inline uint8_t shift_note(uint8_t note, int semitones)
{
    return semitones ? clamp_midi_note((int)note + semitones) : note;
}

static uint8_t snap_transformed_note(const seq_layer_t *layer, uint8_t track, uint8_t step,
                                     uint8_t note, uint8_t chord_root, chord_type_t chord_type)
{
    if (layer->step_quant_bypass[track][step] || track_follows_chord_root(layer, track))
        return seq_clamp_layer_note(layer, note);
    if (layer->type == SEQ_LAYER_MELODIC && layer->follow[track] == SEQ_FOLLOW_OFF)
        return seq_resolve_scale_note(layer, note);
    return seq_resolve_track_note_for_chord(layer, note, chord_root, chord_type);
}

static uint8_t resolve_fire_tones(uint8_t layer_idx, const seq_layer_t *layer,
                                  uint8_t track, uint8_t step, uint32_t fire_tick,
                                  uint8_t tones[SEQ_CHORD_MAX_NOTES])
{
    uint8_t chord_root = layer->chord_root;
    chord_type_t chord_type = layer->chord_type;
    bool chord_changes_before_fire =
        layer->type == SEQ_LAYER_MELODIC && layer->chord_mode &&
        sequencer_core_progression_chord_due_by(fire_tick, &chord_root, &chord_type);

    uint8_t stored_note = layer->step_note[track][step];
    if (chord_changes_before_fire && !SEQ_NOTE_IS_CHORD_SLOT(stored_note)) {
        uint8_t row_notes[SEQ_MAX_TRACKS];
        seq_resolve_layer_notes_off_render_task(layer_idx, chord_root, chord_type, row_notes);
        stored_note = row_notes[track];
    }
    uint8_t tone_count = seq_track_fire_notes_for_root(layer, track, stored_note, chord_root, tones);
    if (tone_count == 0) return 0;

    int transform_semitones;
    if (draw_transform_semitones(layer_idx, layer, track, step, &transform_semitones)) {
        if (SEQ_NOTE_IS_CHORD_SLOT(stored_note)) {
            for (uint8_t tone = 0; tone < tone_count; tone++) {
                tones[tone] = sequencer_core_clamp_melodic_note((int32_t)tones[tone]
                                                                + transform_semitones);
            }
        } else {
            tones[0] = snap_transformed_note(layer, track, step,
                                             clamp_midi_note((int)tones[0] + transform_semitones),
                                             chord_root, chord_type);
        }
    }

    int8_t unsnapped_semitones = layer->step_pitch_ofs[track][step];
    for (uint8_t tone = 0; tone < tone_count; tone++) {
        tones[tone] = shift_note(tones[tone], unsnapped_semitones);
    }
    return tone_count;
}

__attribute__((always_inline))
static inline int32_t step_fire_tick(const seq_layer_t *layer, uint8_t track, uint8_t step,
                                     uint32_t grid_tick)
{
    const int32_t delay_of_steps_amy_loops = SEQ_LOOP_POS_OF_STEP_0;
    return (int32_t)grid_tick + delay_of_steps_amy_loops
         + (int32_t)seq_step_swing_ticks(layer, step)
         + (int32_t)layer->step_nudge[track][step];
}

static uint32_t ratchet_hit_gate_ticks(const seq_layer_t *layer, uint8_t track, uint8_t step,
                                       const seq_ratchet_hit_t *hits, uint8_t hit_count, uint8_t hit_idx)
{
    uint32_t tick_in_step = SEQ_RATCHET_HIT_TICK(hits[hit_idx]);
    if (hit_count == 1) {
        uint32_t step_hold = seq_step_hold_ticks(layer, track, step);
        return step_hold > tick_in_step ? step_hold - tick_in_step : 1u;
    }
    bool is_last_hit = hit_idx + 1u >= hit_count;
    uint32_t next_hit_or_step = is_last_hit ? SEQ_TICKS_PER_STEP
                                            : SEQ_RATCHET_HIT_TICK(hits[hit_idx + 1]);
    return next_hit_or_step - tick_in_step - 1u;
}

static float ratchet_taper_gain(int8_t taper_pct_per_hit, uint8_t hit_idx)
{
    float gain = 1.0f - (float)taper_pct_per_hit * PCT_TO_UNIT * (float)hit_idx;
    return SEQ_CLAMP_F32(gain, 0.0f, 1.0f);
}

void trig_fire_step_on_pump_task(uint8_t layer_idx, const seq_layer_t *layer,
                                 uint8_t track, uint8_t step, uint32_t grid_tick)
{
    seq_ratchet_hit_t hits[SEQ_MAX_RATCHET];
    uint8_t hit_count = resolve_ratchet_hits(layer, track, step, hits);
    float step_velocity = seq_trimmed_step_velocity(layer, track, step);
    uint32_t fire_tick = (uint32_t)step_fire_tick(layer, track, step, grid_tick);

    uint8_t tones[SEQ_CHORD_MAX_NOTES];
    uint8_t tone_count = resolve_fire_tones(layer_idx, layer, track, step, fire_tick, tones);
    if (tone_count == 0) return;

    uint8_t synth = layer->synth_id[track];
    bool send_note_offs = !seq_note_off_cuts_sample(layer);
    int8_t taper_pct_per_hit = layer->step_ratchet_taper[track][step];
    float wavetable_duty = seq_step_wavetable_duty(layer, track, step);
    uint8_t playable_hits = ratchet_hits_within_event_budget(hit_count, tone_count);

    for (uint8_t hit_idx = 0; hit_idx < playable_hits; hit_idx++) {
        float velocity = step_velocity * ratchet_taper_gain(taper_pct_per_hit, hit_idx);
        uint32_t on_tick  = fire_tick + SEQ_RATCHET_HIT_TICK(hits[hit_idx]);
        uint32_t off_tick = on_tick + ratchet_hit_gate_ticks(layer, track, step,
                                                             hits, hit_count, hit_idx);
        int hit_semitones = SEQ_RATCHET_HIT_PITCH(hits[hit_idx]);

        for (uint8_t tone = 0; tone < tone_count; tone++) {
            float note = (float)shift_note(tones[tone], hit_semitones);
            amy_helpers_note_send_duty(synth, note, velocity,
                                       tone_pending_ons_tag(layer_idx, track, tone),
                                       on_tick, SEQ_ONE_SHOT, wavetable_duty);
            if (send_note_offs)
                amy_helpers_note_send(synth, note, NOTE_OFF_VELOCITY,
                                      tone_pending_offs_tag(layer_idx, track, tone),
                                      off_tick, SEQ_ONE_SHOT);
        }
    }
}

static inline bool previous_step_passed(uint8_t layer_idx, uint8_t track)
{
    return s_track_prev_step_passed[layer_idx][track];
}

static inline void record_step_passed_even_if_silent(uint8_t layer_idx, uint8_t track,
                                                     bool step_passed)
{
    s_track_prev_step_passed[layer_idx][track] = step_passed;
}

static bool step_conditions_met(uint8_t layer_idx, const seq_layer_t *layer,
                                uint8_t track, uint8_t step)
{
    uint8_t every_n_loops = layer->step_every_n_loops[track][step];
    if (every_n_loops > 1 && layer_loop_in_cycle(layer_idx, every_n_loops) != 0) return false;
    if (layer->step_needs_prev_passed[track][step] && !previous_step_passed(layer_idx, track)) return false;
    return true;
}

static bool roll_probability(uint8_t prob_pct)
{
    if (prob_pct >= SEQ_STEP_PROB_ALWAYS_PCT) return true;
    if (prob_pct == 0) return false;
    return trig_random_below_100() < prob_pct;
}

static inline uint32_t step_start_tick(uint32_t tick, uint32_t loop_ticks)
{
    _Static_assert(SEQ_TICKS_PER_BAR % SEQ_TICKS_PER_STEP == 0,
                   "loops start on a bar line, which must also be a step line");
    uint32_t ticks_into_step = tick % loop_ticks % SEQ_TICKS_PER_STEP;
    return tick - ticks_into_step;
}

static inline bool loop_is_repeat_start(const seq_layer_t *layer, uint8_t track,
                                        uint32_t tick, uint32_t loop_ticks)
{
    uint32_t period = loop_ticks * seq_track_loops_per_play(layer, track);
    return sequencer_core_loop_pos(tick, period) < loop_ticks;
}

static inline bool tick_is_in_silent_preroll(int32_t tick)
{
    return s_preroll_is_silent && tick - (int32_t)s_first_bar_tick < 0;
}

static void evaluate_steps_ahead(void)
{
    uint32_t eval_tick = sequencer_ticks() + SEQ_TRIG_LOOKAHEAD_TICKS;

    for (uint8_t layer_idx = 0; layer_idx < s_num_layers; layer_idx++) {
        const seq_layer_t *layer = &s_layers[layer_idx];
        uint32_t loop_ticks = seq_layer_loop_ticks(layer);
        if (loop_ticks == 0) continue;
        uint8_t step = seq_playhead_step(layer, eval_tick);
        if (step == s_layer_last_evaluated_step[layer_idx]) continue;

        int32_t ticks_since_baseline = (int32_t)(eval_tick - s_first_bar_tick);
        int32_t loop_index = ticks_since_baseline / (int32_t)loop_ticks;
        bool rounded_up = ticks_since_baseline < 0
                       && loop_index * (int32_t)loop_ticks != ticks_since_baseline;
        if (rounded_up) loop_index--;

        s_layer_loop_index[layer_idx] = loop_index;
        s_layer_last_evaluated_step[layer_idx] = step;
        uint32_t grid_tick = step_start_tick(eval_tick, loop_ticks);

        for (uint8_t track = 0; track < layer->num_tracks; track++) {
            bool step_on = layer->grid[track][step];
            bool amy_loops_step = !sequencer_core_step_needs_one_shots(layer, track, step);
            bool step_passed;

            if (!step_on) {
                step_passed = false;
            } else if (amy_loops_step) {
                step_passed = true;
            } else {
                step_passed = step_conditions_met(layer_idx, layer, track, step)
                           && roll_probability(layer->step_prob[track][step]);
                bool repeat_starts = loop_is_repeat_start(layer, track, eval_tick, loop_ticks);
                int32_t fire_tick = step_fire_tick(layer, track, step, grid_tick);
                bool held_back = seq_event_is_blocked((uint32_t)fire_tick)
                              || tick_is_in_silent_preroll(fire_tick);
                if (step_passed && repeat_starts && !held_back
                    && seq_track_audible(layer, track)) {
                    sequencer_core_trig_enqueue(layer_idx, track, step, grid_tick);
                }
            }
            record_step_passed_even_if_silent(layer_idx, track, step_passed);
        }
    }
}

void sequencer_core_on_render_tick(void)
{
    /* s_playing changes only while readers are shut out, so the second test is the one that holds; the first
     * spares a stopped transport the reader count. */
    if (!s_playing || !seq_layer_reader_enter()) return;
    if (s_playing) evaluate_steps_ahead();
    seq_layer_reader_leave();
}

static inline seq_layer_t *layer_with_step(uint8_t layer_idx, uint8_t track, uint8_t step)
{
    if (layer_idx >= s_num_layers) return NULL;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (track >= layer->num_tracks || step >= layer->num_steps) return NULL;
    return layer;
}

void sequencer_core_set_step_prob(uint8_t layer_idx, uint8_t track, uint8_t step,
                                  uint8_t prob_pct)
{
    seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return;
    layer->step_prob[track][step] = SEQ_CLAMP_U8(prob_pct, 0, SEQ_STEP_PROB_ALWAYS_PCT);
    seq_emit_step_leaving_previous_note_off(layer_idx, track, step);
}

uint8_t sequencer_core_get_step_prob(uint8_t layer_idx, uint8_t track, uint8_t step)
{
    const seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return SEQ_STEP_PROB_ALWAYS_PCT;
    return layer->step_prob[track][step];
}

uint8_t sequencer_core_get_step_ratchet(uint8_t layer_idx, uint8_t track, uint8_t step)
{
    const seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return 1;
    return layer->step_ratchet[track][step];
}

bool sequencer_core_set_step_ratchet_hits(uint8_t layer_idx, uint8_t track, uint8_t step,
                                          const seq_ratchet_hit_t *hits, uint8_t hit_count)
{
    seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return false;
    if (!sequencer_core_ratchet_hits_valid(hits, hit_count)) return false;
    seq_ratchet_hit_t even_hits[SEQ_MAX_RATCHET];
    make_even_ratchet_hits(hit_count, even_hits);
    seq_ratchet_hit_t *custom_hits = layer->step_ratchet_hit[track][step];
    if (memcmp(hits, even_hits, hit_count) == 0) {
        memset(custom_hits, RATCHET_HIT_UNUSED, SEQ_MAX_RATCHET);
    } else {
        memcpy(custom_hits, hits, hit_count);
        memset(custom_hits + hit_count, RATCHET_HIT_UNUSED, SEQ_MAX_RATCHET - hit_count);
    }
    layer->step_ratchet[track][step] = hit_count;
    seq_emit_step_leaving_previous_note_off(layer_idx, track, step);
    return true;
}

uint8_t sequencer_core_get_step_ratchet_hits(uint8_t layer_idx, uint8_t track, uint8_t step,
                                             seq_ratchet_hit_t out[SEQ_MAX_RATCHET])
{
    const seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (layer) return resolve_ratchet_hits(layer, track, step, out);
    make_even_ratchet_hits(1, out);
    return 1;
}

uint8_t sequencer_core_get_step_ratchet_playable(uint8_t layer_idx, uint8_t track, uint8_t step)
{
    const seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return 1;
    seq_ratchet_hit_t hits[SEQ_MAX_RATCHET];
    uint8_t tones[SEQ_CHORD_MAX_NOTES];
    uint8_t hit_count = resolve_ratchet_hits(layer, track, step, hits);
    uint8_t tone_count = seq_track_fire_notes(layer, track, layer->step_note[track][step], tones);
    return ratchet_hits_within_event_budget(hit_count, tone_count);
}

void sequencer_core_set_step_pitch_ofs(uint8_t layer_idx, uint8_t track, uint8_t step,
                                       int8_t semitones)
{
    seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return;
    semitones = (int8_t)SEQ_CLAMP_INT(semitones, -SEQ_STEP_PITCH_OFS_MAX, SEQ_STEP_PITCH_OFS_MAX);
    if (layer->step_pitch_ofs[track][step] == semitones) return;
    layer->step_pitch_ofs[track][step] = semitones;
    seq_emit_step_leaving_previous_note_off(layer_idx, track, step);
    bool old_pitch_may_be_sounding = layer->type == SEQ_LAYER_MELODIC;
    if (old_pitch_may_be_sounding) seq_kill_synth_voices(layer->synth_id[track]);
}

int8_t sequencer_core_get_step_pitch_ofs(uint8_t layer_idx, uint8_t track, uint8_t step)
{
    const seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return 0;
    return layer->step_pitch_ofs[track][step];
}

void sequencer_core_set_step_velocity_adj(uint8_t layer_idx, uint8_t track, uint8_t step,
                                          int8_t percentage_points)
{
    seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return;
    percentage_points = (int8_t)SEQ_CLAMP_INT(percentage_points,
                                              -SEQ_STEP_VEL_ADJ_PCT_MAX, SEQ_STEP_VEL_ADJ_PCT_MAX);
    if (layer->step_velocity_adj[track][step] == percentage_points) return;
    layer->step_velocity_adj[track][step] = percentage_points;
    seq_emit_step_leaving_previous_note_off(layer_idx, track, step);
}

int8_t sequencer_core_get_step_velocity_adj(uint8_t layer_idx, uint8_t track, uint8_t step)
{
    const seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return 0;
    return layer->step_velocity_adj[track][step];
}

static inline void reemit_step_and_neighbour_note_offs(uint8_t layer_idx, uint8_t track)
{
    seq_emit_track(layer_idx, track);
}

void sequencer_core_set_step_nudge(uint8_t layer_idx, uint8_t track, uint8_t step,
                                   int8_t ticks)
{
    seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return;
    ticks = (int8_t)SEQ_CLAMP_INT(ticks, -SEQ_STEP_NUDGE_TICKS_MAX, SEQ_STEP_NUDGE_TICKS_MAX);
    if (layer->step_nudge[track][step] == ticks) return;
    layer->step_nudge[track][step] = ticks;
    reemit_step_and_neighbour_note_offs(layer_idx, track);
}

int8_t sequencer_core_get_step_nudge(uint8_t layer_idx, uint8_t track, uint8_t step)
{
    const seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return 0;
    return layer->step_nudge[track][step];
}

void sequencer_core_set_step_wt_frame(uint8_t layer_idx, uint8_t track, uint8_t step,
                                      uint8_t frame)
{
    seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return;
    frame = SEQ_CLAMP_U8(frame, SEQ_WT_FRAME_UNSET, SEQ_WT_FRAME_LAST);
    if (layer->step_wt_frame[track][step] == frame) return;
    layer->step_wt_frame[track][step] = frame;
    seq_emit_track(layer_idx, track);
}

uint8_t sequencer_core_get_step_wt_frame(uint8_t layer_idx, uint8_t track, uint8_t step)
{
    const seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return SEQ_WT_FRAME_UNSET;
    return layer->step_wt_frame[track][step];
}

void sequencer_core_set_step_ratchet_taper(uint8_t layer_idx, uint8_t track, uint8_t step,
                                           int8_t taper_pct_per_hit)
{
    seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return;
    taper_pct_per_hit = (int8_t)SEQ_CLAMP_INT(taper_pct_per_hit,
                                              -SEQ_STEP_TAPER_PCT_MAX, SEQ_STEP_TAPER_PCT_MAX);
    if (layer->step_ratchet_taper[track][step] == taper_pct_per_hit) return;
    layer->step_ratchet_taper[track][step] = taper_pct_per_hit;
    seq_emit_step_leaving_previous_note_off(layer_idx, track, step);
}

int8_t sequencer_core_get_step_ratchet_taper(uint8_t layer_idx, uint8_t track, uint8_t step)
{
    const seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return 0;
    return layer->step_ratchet_taper[track][step];
}

void sequencer_core_set_step_every_n_loops(uint8_t layer_idx, uint8_t track, uint8_t step,
                                           uint8_t every_n_loops)
{
    seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return;
    layer->step_every_n_loops[track][step] = SEQ_CLAMP_U8(every_n_loops, 1, SEQ_STEP_EVERY_N_LOOPS_MAX);
    seq_emit_step_leaving_previous_note_off(layer_idx, track, step);
}

uint8_t sequencer_core_get_step_every_n_loops(uint8_t layer_idx, uint8_t track, uint8_t step)
{
    const seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return 1;
    uint8_t every_n_loops = layer->step_every_n_loops[track][step];
    return every_n_loops < 1 ? 1 : every_n_loops;
}

void sequencer_core_set_step_needs_prev_passed(uint8_t layer_idx, uint8_t track, uint8_t step,
                                               bool needs_prev_passed)
{
    seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return;
    layer->step_needs_prev_passed[track][step] = needs_prev_passed ? 1u : 0u;
    seq_emit_step_leaving_previous_note_off(layer_idx, track, step);
}

bool sequencer_core_get_step_needs_prev_passed(uint8_t layer_idx, uint8_t track, uint8_t step)
{
    const seq_layer_t *layer = layer_with_step(layer_idx, track, step);
    if (!layer) return false;
    return layer->step_needs_prev_passed[track][step] != 0;
}

#include "custompatches/drone_common.h"
#include "quantizer.h"
#include "seq_clamp.h"
#include "sequencer_core.h"
#include "seq_core_config.h"
#include "synth_slots.h"
#include "custompatches/fm_voice.h"
#include "custompatches/additive_voice.h"
#include "amy.h"
#include "amy_helpers.h"

#include <string.h>

#define MIDI_NOTE_MAX      127
#define SUB_MIDI_NOTE_MIN  12
#define SUB_MIDI_NOTE_MAX  108
#define SEMITONES_IN_FIFTH 7

#define VELOCITY_NOTE_ON  1.0f
#define VELOCITY_NOTE_OFF 0.0f

static const drone_note_set_t NO_NOTES = { .sub_or_none = DRONE_NO_NOTE };

static uint16_t max_oscs_per_app_built_voice(uint16_t patch)
{
    if (sequencer_core_is_fm_patch(patch))
        return FM_OSCS_PER_VOICE;
    if (sequencer_core_is_additive_patch(patch))
        return ADDITIVE_MAX_OSCS_PER_VOICE;
    return 0;
}

uint8_t drone_voice_count_for_patch(uint16_t patch)
{
    uint16_t voices = sequencer_core_clamp_patch_voices(patch, DRONE_CHORD_MAX_NOTES);
    uint16_t oscs_per_voice = max_oscs_per_app_built_voice(patch);
    if (oscs_per_voice != 0u) {
        uint16_t voices_in_budget = SEQ_TRACK_OSC_BUDGET / oscs_per_voice;
        if (voices > voices_in_budget) voices = voices_in_budget;
    }
    return (uint8_t)((voices > 0u) ? voices : 1u);
}

static void order_tones_by_importance(const int8_t *intervals, uint8_t tone_count,
                                      uint8_t order[DRONE_CHORD_MAX_NOTES])
{
    uint8_t root = 0;
    uint8_t top  = (uint8_t)(tone_count - 1u);
    uint8_t fifth_or_top = top;
    for (uint8_t tone = 1; tone < tone_count; tone++) {
        if (intervals[tone] == SEMITONES_IN_FIFTH) { fifth_or_top = tone; break; }
    }

    const uint8_t most_important[] = { root, fifth_or_top, top };
    bool placed[DRONE_CHORD_MAX_NOTES] = { false };
    uint8_t count = 0;
    for (uint8_t i = 0; i < sizeof(most_important); i++) {
        uint8_t tone = most_important[i];
        if (placed[tone]) continue;
        order[count++] = tone;
        placed[tone] = true;
    }
    for (uint8_t tone = 0; tone < tone_count; tone++) {
        if (!placed[tone]) order[count++] = tone;
    }
}

static uint8_t drone_chord_notes(uint8_t root, chord_type_t chord, uint8_t max_notes,
                                 uint8_t out[DRONE_CHORD_MAX_NOTES])
{
    const int8_t *intervals = quantizer_chord_intervals(chord);
    uint8_t tone_count = quantizer_chord_tone_count(chord);
    if (tone_count > DRONE_CHORD_MAX_NOTES) tone_count = DRONE_CHORD_MAX_NOTES;
    if (tone_count == 0u) {
        out[0] = root;
        return 1;
    }

    uint8_t tones[DRONE_CHORD_MAX_NOTES];
    for (uint8_t tone = 0; tone < tone_count; tone++) tones[tone] = tone;
    uint8_t note_count = tone_count;
    if (tone_count > max_notes) {
        order_tones_by_importance(intervals, tone_count, tones);
        note_count = max_notes;
    }

    for (uint8_t i = 0; i < note_count; i++) {
        out[i] = (uint8_t)SEQ_CLAMP_INT((int)root + (int)intervals[tones[i]], 0, MIDI_NOTE_MAX);
    }
    return note_count;
}

static drone_note_set_t drone_notes_of_voicing(const drone_voicing_t *voicing)
{
    drone_note_set_t notes = NO_NOTES;
    if (!voicing->audible) return notes;
    notes.main_count = drone_chord_notes(voicing->root, voicing->chord,
                                         voicing->max_chord_notes, notes.main);
    if (voicing->sub_enabled) {
        notes.sub_or_none = (int16_t)SEQ_CLAMP_INT((int)voicing->root + (int)voicing->sub_interval,
                                                   SUB_MIDI_NOTE_MIN, SUB_MIDI_NOTE_MAX);
    }
    return notes;
}

static bool main_plays_note(const drone_note_set_t *set, uint8_t note)
{
    for (uint8_t i = 0; i < set->main_count; i++) {
        if (set->main[i] == note) return true;
    }
    return false;
}

static void drone_send_note_in_order(drone_notes_t *notes, uint8_t synth, uint8_t midi_note,
                                     float velocity, uint32_t land_ms)
{
    if (AMY_TIME_GEQ(land_ms, notes->latest_event_ms)) notes->latest_event_ms = land_ms;
    amy_event *e = amy_helpers_event_begin();
    e->synth     = synth;
    e->midi_note = (float)midi_note;
    e->velocity  = velocity;
    e->time      = notes->latest_event_ms;
    amy_helpers_event_send(e);
}

static void drone_send_notes_only_in(const drone_note_set_t *set, const drone_note_set_t *other,
                                     drone_notes_t *notes, float velocity, uint32_t land_ms)
{
    for (uint8_t i = 0; i < set->main_count; i++) {
        if (!main_plays_note(other, set->main[i]))
            drone_send_note_in_order(notes, DRONE_SYNTH_MAIN, set->main[i], velocity, land_ms);
    }
    if (set->sub_or_none != DRONE_NO_NOTE && set->sub_or_none != other->sub_or_none)
        drone_send_note_in_order(notes, DRONE_SYNTH_SUB, (uint8_t)set->sub_or_none, velocity,
                                 land_ms);
}

static void drone_notes_replace(drone_notes_t *notes, const drone_note_set_t *target,
                                uint32_t land_ms)
{
    drone_send_notes_only_in(&notes->sounding, target, notes, VELOCITY_NOTE_OFF, land_ms);
    drone_send_notes_only_in(target, &notes->sounding, notes, VELOCITY_NOTE_ON, land_ms);
    notes->sounding = *target;
}

void drone_notes_init(drone_notes_t *notes)
{
    *notes = (drone_notes_t){ .sounding = NO_NOTES };
}

void drone_notes_change_to(drone_notes_t *notes, const drone_voicing_t *voicing,
                           uint32_t land_ms)
{
    drone_note_set_t target = drone_notes_of_voicing(voicing);
    drone_notes_replace(notes, &target, land_ms);
}

void drone_notes_release_all(drone_notes_t *notes, uint32_t land_ms)
{
    drone_notes_replace(notes, &NO_NOTES, land_ms);
}

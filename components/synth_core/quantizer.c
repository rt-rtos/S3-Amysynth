#include "quantizer.h"
#include <stdlib.h>
#include <string.h>

#define MIDI_NOTE_MAX 127

static const quantizer_scale_t s_scales[QUANTIZER_SCALE_COUNT] = {
    [QUANTIZER_SCALE_CHROMATIC] =
        { .name = "Chromatic", .intervals = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}, .size = 12 },
    [QUANTIZER_SCALE_MAJOR] =
        { .name = "Major (Ionian)", .intervals = {0, 2, 4, 5, 7, 9, 11}, .size = 7 },
    [QUANTIZER_SCALE_NATURAL_MINOR] =
        { .name = "Natural Minor", .intervals = {0, 2, 3, 5, 7, 8, 10}, .size = 7 },
    [QUANTIZER_SCALE_DORIAN] =
        { .name = "Dorian", .intervals = {0, 2, 3, 5, 7, 9, 10}, .size = 7 },
    [QUANTIZER_SCALE_PHRYGIAN] =
        { .name = "Phrygian", .intervals = {0, 1, 3, 5, 7, 8, 10}, .size = 7 },
    [QUANTIZER_SCALE_LYDIAN] =
        { .name = "Lydian", .intervals = {0, 2, 4, 6, 7, 9, 11}, .size = 7 },
    [QUANTIZER_SCALE_MIXOLYDIAN] =
        { .name = "Mixolydian", .intervals = {0, 2, 4, 5, 7, 9, 10}, .size = 7 },
    [QUANTIZER_SCALE_MINOR_PENTATONIC] =
        { .name = "Minor Pentatonic", .intervals = {0, 3, 5, 7, 10}, .size = 5 },
    [QUANTIZER_SCALE_MAJOR_PENTATONIC] =
        { .name = "Major Pentatonic", .intervals = {0, 2, 4, 7, 9}, .size = 5 },
    [QUANTIZER_SCALE_HARMONIC_MINOR] =
        { .name = "Harmonic Minor", .intervals = {0, 2, 3, 5, 7, 8, 11}, .size = 7 },
    [QUANTIZER_SCALE_LOCRIAN] =
        { .name = "Locrian", .intervals = {0, 1, 3, 5, 6, 8, 10}, .size = 7 },
    [QUANTIZER_SCALE_WHOLE_TONE] =
        { .name = "Whole Tone", .intervals = {0, 2, 4, 6, 8, 10}, .size = 6 },
};

const quantizer_scale_t *quantizer_get_scale(uint8_t scale_index)
{
    if (scale_index >= QUANTIZER_SCALE_COUNT) {
        return &s_scales[QUANTIZER_SCALE_CHROMATIC];
    }
    return &s_scales[scale_index];
}

typedef struct {
    int32_t note;
    int32_t distance;
} nearest_note_t;

static void keep_nearest_lower_on_tie(nearest_note_t *nearest, int32_t target, int32_t candidate)
{
    if (candidate < 0 || candidate > MIDI_NOTE_MAX) return;

    int32_t distance = abs(candidate - target);
    bool tie = distance == nearest->distance;
    if (distance < nearest->distance || (tie && candidate < nearest->note)) {
        nearest->note     = candidate;
        nearest->distance = distance;
    }
}

static int32_t floor_div(int32_t numerator, int32_t denominator)
{
    int32_t quotient  = numerator / denominator;
    int32_t remainder = numerator % denominator;
    bool truncated_up = remainder != 0 && ((remainder < 0) != (denominator < 0));
    return truncated_up ? quotient - 1 : quotient;
}

uint8_t quantizer_snap_to_scale(uint8_t midi_note, uint8_t root_note,
                                const quantizer_scale_t *scale)
{
    if (scale == NULL || scale->size == 0) return midi_note;

    nearest_note_t nearest = { .note = midi_note, .distance = INT32_MAX };
    int32_t own_octave = floor_div((int32_t)midi_note - root_note, SEMITONES_PER_OCTAVE);

    for (int32_t octave = own_octave - 1; octave <= own_octave + 1; octave++) {
        int32_t octave_root = root_note + octave * SEMITONES_PER_OCTAVE;
        for (uint8_t degree = 0; degree < scale->size; degree++) {
            keep_nearest_lower_on_tie(&nearest, midi_note,
                                      octave_root + scale->intervals[degree]);
        }
    }
    return (uint8_t)nearest.note;
}

#define END CHORD_INTERVALS_END

static const int8_t s_chord_intervals[CHORD_TYPE_COUNT][CHORD_TONES_MAX + 1] = {
    [CHORD_MAJ]       = {  0,  4,  7, END, END, END },
    [CHORD_MIN]       = {  0,  3,  7, END, END, END },
    [CHORD_MAJ7]      = {  0,  4,  7, 11, END, END },
    [CHORD_MIN7]      = {  0,  3,  7, 10, END, END },
    [CHORD_DOM7]      = {  0,  4,  7, 10, END, END },
    [CHORD_SUS2]      = {  0,  2,  7, END, END, END },
    [CHORD_SUS4]      = {  0,  5,  7, END, END, END },
    [CHORD_DIM]       = {  0,  3,  6, END, END, END },
    [CHORD_AUG]       = {  0,  4,  8, END, END, END },
    [CHORD_MIN9]      = {  0,  3,  7, 10, 14, END },
    [CHORD_MAJ9]      = {  0,  4,  7, 11, 14, END },
    [CHORD_MAJ6]      = {  0,  4,  7,  9, END, END },
    [CHORD_MIN6]      = {  0,  3,  7,  9, END, END },
    [CHORD_DOM9]      = {  0,  4,  7, 10, 14, END },
    [CHORD_ROOT_ONLY] = {  0, END, END, END, END, END },
    [CHORD_M7B5]      = {  0,  3,  6, 10, END, END },
};

#undef END

const int8_t *quantizer_chord_intervals(chord_type_t chord_type)
{
    if ((unsigned)chord_type >= CHORD_TYPE_COUNT) return NULL;
    return s_chord_intervals[chord_type];
}

uint8_t quantizer_chord_tone_count(chord_type_t chord_type)
{
    const int8_t *intervals = quantizer_chord_intervals(chord_type);
    if (intervals == NULL) return 0;
    uint8_t count = 0;
    while (count < CHORD_TONES_MAX && intervals[count] != CHORD_INTERVALS_END) count++;
    return count;
}

#define LOWEST_CHORD_OCTAVE  (-1)
#define HIGHEST_CHORD_OCTAVE (MIDI_NOTE_MAX / SEMITONES_PER_OCTAVE)

uint8_t quantizer_snap_to_chord(uint8_t midi_note, uint8_t root_pitch_class,
                                chord_type_t chord_type)
{
    uint8_t tone_count = quantizer_chord_tone_count(chord_type);
    if (tone_count == 0) return midi_note;
    const int8_t *intervals = quantizer_chord_intervals(chord_type);

    nearest_note_t nearest = { .note = midi_note, .distance = INT32_MAX };
    for (int32_t octave = LOWEST_CHORD_OCTAVE; octave <= HIGHEST_CHORD_OCTAVE; octave++) {
        int32_t octave_root = octave * SEMITONES_PER_OCTAVE
                            + root_pitch_class % SEMITONES_PER_OCTAVE;
        for (uint8_t tone = 0; tone < tone_count; tone++) {
            keep_nearest_lower_on_tie(&nearest, midi_note, octave_root + intervals[tone]);
        }
    }
    return (uint8_t)nearest.note;
}

typedef enum {
    ROLE_ROOT,
    ROLE_THIRD_OR_SUSPENSION,
    ROLE_PERFECT_FIFTH,
    ROLE_ALTERED_FIFTH,
    ROLE_SIXTH_OR_SEVENTH,
    ROLE_EXTENSION
} chord_tone_role_t;

typedef struct {
    uint8_t missing;
    uint8_t per_extra_row;
} tone_penalty_t;

static const tone_penalty_t s_role_penalties[] = {
    [ROLE_ROOT]                = { .missing = 32, .per_extra_row = 0 },
    [ROLE_THIRD_OR_SUSPENSION] = { .missing = 40, .per_extra_row = 6 },
    [ROLE_PERFECT_FIFTH]       = { .missing = 12, .per_extra_row = 1 },
    [ROLE_ALTERED_FIFTH]       = { .missing = 30, .per_extra_row = 6 },
    [ROLE_SIXTH_OR_SEVENTH]    = { .missing = 36, .per_extra_row = 6 },
    [ROLE_EXTENSION]           = { .missing = 24, .per_extra_row = 6 },
};

#define SAME_NOTE_PENALTY 8

static chord_tone_role_t chord_tone_role(int8_t interval, bool chord_has_third)
{
    switch (interval) {
        case INTERVAL_UNISON:
            return ROLE_ROOT;
        case INTERVAL_MINOR_THIRD:
        case INTERVAL_MAJOR_THIRD:
            return ROLE_THIRD_OR_SUSPENSION;
        case INTERVAL_MAJOR_SECOND:
        case INTERVAL_PERFECT_FOURTH:
            return chord_has_third ? ROLE_EXTENSION : ROLE_THIRD_OR_SUSPENSION;
        case INTERVAL_PERFECT_FIFTH:
            return ROLE_PERFECT_FIFTH;
        case INTERVAL_DIMINISHED_FIFTH:
        case INTERVAL_AUGMENTED_FIFTH:
            return ROLE_ALTERED_FIFTH;
        case INTERVAL_MAJOR_SIXTH:
        case INTERVAL_MINOR_SEVENTH:
        case INTERVAL_MAJOR_SEVENTH:
            return ROLE_SIXTH_OR_SEVENTH;
        default:
            return ROLE_EXTENSION;
    }
}

typedef struct {
    uint8_t note;
    uint8_t distance;
} tone_option_t;

typedef struct {
    uint8_t        row_count;
    uint8_t        tone_count;
    tone_option_t  options[QUANTIZER_VOICE_MAX_ROWS][CHORD_TONES_MAX];
    tone_penalty_t penalties[CHORD_TONES_MAX];
} voicing_choices_t;

static tone_option_t nearest_octave_of_tone(int32_t source_note, int32_t pitch_class)
{
    int32_t semitones_down = (source_note - pitch_class + SEMITONES_PER_OCTAVE)
                           % SEMITONES_PER_OCTAVE;
    int32_t semitones_up   = SEMITONES_PER_OCTAVE - semitones_down;
    int32_t below = source_note - semitones_down;
    int32_t above = source_note + semitones_up;

    bool take_below = (semitones_down <= semitones_up && below >= 0) || above > MIDI_NOTE_MAX;
    return take_below
        ? (tone_option_t){ .note = (uint8_t)below, .distance = (uint8_t)semitones_down }
        : (tone_option_t){ .note = (uint8_t)above, .distance = (uint8_t)semitones_up };
}

static void collect_tone_penalties(voicing_choices_t *choices, const int8_t *intervals)
{
    bool chord_has_third = false;
    for (uint8_t tone = 0; tone < choices->tone_count; tone++) {
        if (intervals[tone] == INTERVAL_MINOR_THIRD || intervals[tone] == INTERVAL_MAJOR_THIRD) {
            chord_has_third = true;
        }
    }
    for (uint8_t tone = 0; tone < choices->tone_count; tone++) {
        choices->penalties[tone] =
            s_role_penalties[chord_tone_role(intervals[tone], chord_has_third)];
    }
}

static void collect_tone_options(voicing_choices_t *choices, const uint8_t *source_notes,
                                 const int8_t *intervals, uint8_t root_pitch_class)
{
    for (uint8_t row = 0; row < choices->row_count; row++) {
        uint8_t source_note = source_notes[row] > MIDI_NOTE_MAX ? MIDI_NOTE_MAX : source_notes[row];
        for (uint8_t tone = 0; tone < choices->tone_count; tone++) {
            int32_t pitch_class = (root_pitch_class + intervals[tone]) % SEMITONES_PER_OCTAVE;
            choices->options[row][tone] = nearest_octave_of_tone(source_note, pitch_class);
        }
    }
}

static bool lower_row_has_note(const voicing_choices_t *choices, const uint8_t *tone_of_row,
                               uint8_t row)
{
    uint8_t note = choices->options[row][tone_of_row[row]].note;
    for (uint8_t other = 0; other < row; other++) {
        if (choices->options[other][tone_of_row[other]].note == note) return true;
    }
    return false;
}

static int32_t voicing_cost(const voicing_choices_t *choices, const uint8_t *tone_of_row)
{
    int32_t cost = 0;
    uint8_t rows_on_tone[CHORD_TONES_MAX] = {0};
    for (uint8_t row = 0; row < choices->row_count; row++) {
        cost += choices->options[row][tone_of_row[row]].distance;
        if (lower_row_has_note(choices, tone_of_row, row)) cost += SAME_NOTE_PENALTY;
        rows_on_tone[tone_of_row[row]]++;
    }
    for (uint8_t tone = 0; tone < choices->tone_count; tone++) {
        const tone_penalty_t *penalty = &choices->penalties[tone];
        cost += rows_on_tone[tone] == 0
              ? penalty->missing
              : (rows_on_tone[tone] - 1) * penalty->per_extra_row;
    }
    return cost;
}

static bool advance_to_next_voicing(const voicing_choices_t *choices, uint8_t *tone_of_row)
{
    for (int row = choices->row_count - 1; row >= 0; row--) {
        if (++tone_of_row[row] < choices->tone_count) return true;
        tone_of_row[row] = 0;
    }
    return false;
}

_Static_assert(QUANTIZER_VOICE_MAX_ROWS <= 5 && CHORD_TONES_MAX <= 5,
               "quantizer_voice_chord tries tones^rows voicings, 3125 at 5 by 5");

void quantizer_voice_chord(const uint8_t *source_notes, uint8_t row_count,
                           uint8_t root_pitch_class, chord_type_t chord_type,
                           uint8_t *voiced_notes)
{
    if (source_notes == NULL || voiced_notes == NULL || row_count == 0) return;

    uint8_t tone_count = quantizer_chord_tone_count(chord_type);
    if (tone_count == 0 || row_count > QUANTIZER_VOICE_MAX_ROWS) {
        for (uint8_t row = 0; row < row_count; row++) {
            voiced_notes[row] = quantizer_snap_to_chord(source_notes[row], root_pitch_class,
                                                        chord_type);
        }
        return;
    }

    const int8_t *intervals = quantizer_chord_intervals(chord_type);
    voicing_choices_t choices = { .row_count = row_count, .tone_count = tone_count };
    collect_tone_penalties(&choices, intervals);
    collect_tone_options(&choices, source_notes, intervals, root_pitch_class);

    uint8_t tone_of_row[QUANTIZER_VOICE_MAX_ROWS] = {0};
    uint8_t cheapest[QUANTIZER_VOICE_MAX_ROWS] = {0};
    int32_t lowest_cost = INT32_MAX;
    do {
        int32_t cost = voicing_cost(&choices, tone_of_row);
        if (cost < lowest_cost) {
            lowest_cost = cost;
            memcpy(cheapest, tone_of_row, sizeof cheapest);
        }
    } while (advance_to_next_voicing(&choices, tone_of_row));

    for (uint8_t row = 0; row < row_count; row++) {
        voiced_notes[row] = choices.options[row][cheapest[row]].note;
    }
}

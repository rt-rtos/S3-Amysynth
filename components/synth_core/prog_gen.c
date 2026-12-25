#include "prog_gen.h"
#include "quantizer.h"
#include "seq_clamp.h"
#include "xorshift32.h"
#include <stdbool.h>
#include <string.h>

enum { I, II, III, IV, V, VI, VII, DEGREES_PER_SCALE };

typedef struct {
    uint8_t seven_note_parent;
    uint8_t family;
} scale_harmony_t;

static const scale_harmony_t s_scale_harmony[] = {
    [QUANTIZER_SCALE_CHROMATIC]        = { QUANTIZER_SCALE_MAJOR,          PROG_GEN_FAMILY_MAJOR },
    [QUANTIZER_SCALE_MAJOR]            = { QUANTIZER_SCALE_MAJOR,          PROG_GEN_FAMILY_MAJOR },
    [QUANTIZER_SCALE_NATURAL_MINOR]    = { QUANTIZER_SCALE_NATURAL_MINOR,  PROG_GEN_FAMILY_MINOR },
    [QUANTIZER_SCALE_DORIAN]           = { QUANTIZER_SCALE_DORIAN,         PROG_GEN_FAMILY_MINOR },
    [QUANTIZER_SCALE_PHRYGIAN]         = { QUANTIZER_SCALE_PHRYGIAN,       PROG_GEN_FAMILY_MINOR },
    [QUANTIZER_SCALE_LYDIAN]           = { QUANTIZER_SCALE_LYDIAN,         PROG_GEN_FAMILY_MAJOR },
    [QUANTIZER_SCALE_MIXOLYDIAN]       = { QUANTIZER_SCALE_MIXOLYDIAN,     PROG_GEN_FAMILY_MAJOR },
    [QUANTIZER_SCALE_MINOR_PENTATONIC] = { QUANTIZER_SCALE_NATURAL_MINOR,  PROG_GEN_FAMILY_MINOR },
    [QUANTIZER_SCALE_MAJOR_PENTATONIC] = { QUANTIZER_SCALE_MAJOR,          PROG_GEN_FAMILY_MAJOR },
    [QUANTIZER_SCALE_HARMONIC_MINOR]   = { QUANTIZER_SCALE_HARMONIC_MINOR, PROG_GEN_FAMILY_MINOR },
    [QUANTIZER_SCALE_LOCRIAN]          = { QUANTIZER_SCALE_LOCRIAN,        PROG_GEN_FAMILY_MINOR },
    [QUANTIZER_SCALE_WHOLE_TONE]       = { QUANTIZER_SCALE_MAJOR,          PROG_GEN_FAMILY_MAJOR },
};
_Static_assert(sizeof(s_scale_harmony) / sizeof(s_scale_harmony[0]) == QUANTIZER_SCALE_COUNT,
               "every quantizer scale needs a parent and a family");

static const scale_harmony_t *scale_harmony(uint8_t scale_index)
{
    return &s_scale_harmony[scale_index < QUANTIZER_SCALE_COUNT ? scale_index
                                                                : QUANTIZER_SCALE_MAJOR];
}

typedef struct {
    const char name[7];
    uint8_t    step_count;
    uint8_t    degrees[PROG_GEN_MAX_ENTRIES];
} prog_gen_style_t;

static const prog_gen_style_t s_styles_major[] = {
    [0] = { "Axis",   4, { I, V, VI, IV } },
    [1] = { "DooWop", 4, { I, VI, IV, V } },
    [2] = { "Puff",   4, { I, III, IV, V } },
    [3] = { "Hopsc",  4, { IV, V, VI, I } },
    [4] = { "Canon",  8, { I, V, VI, III, IV, I, IV, V } },
    [5] = { "Plagal", 4, { I, IV, VI, V } },
};

static const prog_gen_style_t s_styles_minor[] = {
    [0] = { "AxisM",  4, { I, VI, III, VII } },
    [1] = { "Shuttl", 4, { I, VII, VI, VII } },
    [2] = { "AeoCad", 4, { VI, VII, I, I } },
    [3] = { "PuffM",  4, { I, III, IV, V } },
    [4] = { "Andalu", 4, { I, VII, VI, V } },
    [5] = { "Climb",  4, { I, IV, V, I } },
    [6] = { "Dorian", 4, { I, IV, I, IV } },
};

typedef struct {
    const prog_gen_style_t *styles;
    uint8_t                 count;
} style_bank_t;

static const style_bank_t s_style_banks[] = {
    [PROG_GEN_FAMILY_MAJOR] = { s_styles_major, sizeof(s_styles_major) / sizeof(s_styles_major[0]) },
    [PROG_GEN_FAMILY_MINOR] = { s_styles_minor, sizeof(s_styles_minor) / sizeof(s_styles_minor[0]) },
};

static const style_bank_t *style_bank(prog_gen_family_t family)
{
    return &s_style_banks[family == PROG_GEN_FAMILY_MINOR ? PROG_GEN_FAMILY_MINOR
                                                          : PROG_GEN_FAMILY_MAJOR];
}

static const uint8_t s_weight_family_from_to[][DEGREES_PER_SCALE][DEGREES_PER_SCALE] = {
    [PROG_GEN_FAMILY_MAJOR] = {
        [I]   = { 0, 3, 1, 6, 7, 4, 1 },
        [II]  = { 2, 0, 0, 1, 8, 1, 2 },
        [III] = { 1, 2, 0, 4, 1, 6, 0 },
        [IV]  = { 5, 3, 0, 0, 7, 1, 1 },
        [V]   = { 9, 0, 1, 2, 0, 4, 0 },
        [VI]  = { 2, 4, 1, 5, 3, 0, 0 },
        [VII] = { 7, 0, 2, 0, 1, 1, 0 },
    },
    [PROG_GEN_FAMILY_MINOR] = {
        [I]   = { 0, 1, 3, 5, 3, 5, 5 },
        [II]  = { 2, 0, 0, 1, 6, 0, 2 },
        [III] = { 2, 1, 0, 3, 0, 5, 4 },
        [IV]  = { 5, 0, 1, 0, 5, 2, 3 },
        [V]   = { 8, 0, 1, 1, 0, 3, 0 },
        [VI]  = { 2, 2, 3, 3, 1, 0, 5 },
        [VII] = { 6, 0, 4, 1, 0, 3, 0 },
    },
};

typedef enum {
    HARMONIC_TONIC = 0,
    HARMONIC_PREDOMINANT,
    HARMONIC_DOMINANT
} harmonic_function_t;

static const uint8_t s_degree_function[DEGREES_PER_SCALE] = {
    [I]   = HARMONIC_TONIC,
    [II]  = HARMONIC_PREDOMINANT,
    [III] = HARMONIC_TONIC,
    [IV]  = HARMONIC_PREDOMINANT,
    [V]   = HARMONIC_DOMINANT,
    [VI]  = HARMONIC_TONIC,
    [VII] = HARMONIC_DOMINANT,
};

prog_gen_family_t prog_gen_family_for_scale(uint8_t scale_index)
{
    return (prog_gen_family_t)scale_harmony(scale_index)->family;
}

uint8_t prog_gen_style_count(prog_gen_family_t family)
{
    return style_bank(family)->count;
}

const char *prog_gen_style_name(prog_gen_family_t family, uint8_t style)
{
    if (family != PROG_GEN_FAMILY_MAJOR && family != PROG_GEN_FAMILY_MINOR) return "?";
    const style_bank_t *bank = style_bank(family);
    if (style >= bank->count) return "?";
    return bank->styles[style].name;
}

static uint8_t semitones_between(const uint8_t *scale, uint8_t from_degree, uint8_t degrees_up)
{
    uint8_t from = scale[from_degree];
    uint8_t to   = scale[(from_degree + degrees_up) % DEGREES_PER_SCALE];
    return (uint8_t)((to - from + SEMITONES_PER_OCTAVE) % SEMITONES_PER_OCTAVE);
}

static chord_type_t triad_type(uint8_t third, uint8_t fifth)
{
    if (third == INTERVAL_MINOR_THIRD && fifth == INTERVAL_PERFECT_FIFTH)    return CHORD_MIN;
    if (third == INTERVAL_MINOR_THIRD && fifth == INTERVAL_DIMINISHED_FIFTH) return CHORD_DIM;
    if (third == INTERVAL_MAJOR_THIRD && fifth == INTERVAL_AUGMENTED_FIFTH)  return CHORD_AUG;
    return CHORD_MAJ;
}

static chord_type_t with_seventh(chord_type_t triad, uint8_t seventh)
{
    if (triad == CHORD_MAJ && seventh == INTERVAL_MAJOR_SEVENTH) return CHORD_MAJ7;
    if (triad == CHORD_MAJ && seventh == INTERVAL_MINOR_SEVENTH) return CHORD_DOM7;
    if (triad == CHORD_MIN && seventh == INTERVAL_MINOR_SEVENTH) return CHORD_MIN7;
    if (triad == CHORD_DIM && seventh == INTERVAL_MINOR_SEVENTH) return CHORD_M7B5;
    return triad;
}

static chord_type_t with_major_ninth(chord_type_t chord)
{
    switch (chord) {
        case CHORD_MAJ7: return CHORD_MAJ9;
        case CHORD_MIN7: return CHORD_MIN9;
        case CHORD_DOM7: return CHORD_DOM9;
        default:         return chord;
    }
}

chord_type_t prog_gen_chord_for_degree(uint8_t scale_index, uint8_t degree,
                                       prog_gen_ext_t ext, uint8_t *semitones_above_tonic_out)
{
    const uint8_t *scale = quantizer_get_scale(scale_harmony(scale_index)->seven_note_parent)->intervals;
    degree %= DEGREES_PER_SCALE;

    uint8_t third   = semitones_between(scale, degree, 2);
    uint8_t fifth   = semitones_between(scale, degree, 4);
    uint8_t seventh = semitones_between(scale, degree, 6);
    uint8_t second  = semitones_between(scale, degree, 1);
    bool    has_major_ninth = second == INTERVAL_MAJOR_SECOND;

    chord_type_t chord = triad_type(third, fifth);
    if (ext == PROG_GEN_EXT_7TH || ext == PROG_GEN_EXT_9TH) chord = with_seventh(chord, seventh);
    if (ext == PROG_GEN_EXT_9TH && has_major_ninth)         chord = with_major_ninth(chord);

    if (semitones_above_tonic_out != NULL) *semitones_above_tonic_out = scale[degree];
    return chord;
}

#define GOLDEN_RATIO_HASH_32 2654435761u

static uint32_t xorshift32_seeded(uint16_t seed)
{
    uint32_t hashed = seed * GOLDEN_RATIO_HASH_32;
    uint32_t nonzero = hashed | 1u;
    return nonzero;
}

static uint32_t xorshift32_draw(uint32_t *state)
{
    return xorshift32_next(state) >> 8;
}

static uint8_t replace_degree(uint8_t degree, uint8_t previous_degree, prog_gen_family_t family,
                              bool keep_function, uint32_t *rng)
{
    uint8_t weights[DEGREES_PER_SCALE] = {0};
    uint32_t total_weight = 0;
    for (uint8_t candidate = I; candidate < DEGREES_PER_SCALE; candidate++) {
        bool same_function = s_degree_function[candidate] == s_degree_function[degree];
        if (candidate == degree || (keep_function && !same_function)) continue;
        weights[candidate] = s_weight_family_from_to[family][previous_degree][candidate];
        total_weight += weights[candidate];
    }
    if (total_weight == 0) return degree;

    uint32_t remaining = xorshift32_draw(rng) % total_weight;
    uint8_t chosen = I;
    while (remaining >= weights[chosen]) remaining -= weights[chosen++];
    return chosen;
}

#define MAX_VARIATION                 3
#define REPLACE_PERCENT_PER_VARIATION 25u

static void vary_all_but_first(uint8_t *degrees, uint8_t count, prog_gen_family_t family,
                               uint8_t variation, uint16_t seed)
{
    if (variation == 0) return;
    uint32_t rng = xorshift32_seeded(seed);
    for (uint8_t i = 1; i < count; i++) {
        bool replace = xorshift32_draw(&rng) % 100u < REPLACE_PERCENT_PER_VARIATION * variation;
        if (!replace) continue;
        bool is_cadence = i == count - 1;
        degrees[i] = replace_degree(degrees[i], degrees[i - 1], family, is_cadence, &rng);
    }
}

void prog_gen_params_defaults(prog_gen_params_t *out)
{
    *out = (prog_gen_params_t){
        .style = 0, .chord_count = 4, .bars_per_chord = 1,
        .extension = PROG_GEN_EXT_TRIAD, .variation = 0, .seed = 0
    };
}

static uint8_t round_down_to_1_2_or_4(uint8_t bars)
{
    return bars >= 4 ? 4 : bars >= 2 ? 2 : 1;
}

uint8_t prog_gen_generate(const prog_gen_params_t *params, uint8_t key_pitch_class,
                          uint8_t scale_index, prog_gen_entry_t out[PROG_GEN_MAX_ENTRIES])
{
    if (params == NULL || out == NULL) return 0;

    uint8_t count           = SEQ_CLAMP_U8(params->chord_count, 1, PROG_GEN_MAX_ENTRIES);
    uint8_t bars_per_chord  = round_down_to_1_2_or_4(params->bars_per_chord);
    uint8_t variation       = SEQ_CLAMP_U8(params->variation, 0, MAX_VARIATION);

    prog_gen_family_t family = prog_gen_family_for_scale(scale_index);
    const style_bank_t *bank = style_bank(family);
    const prog_gen_style_t *style = &bank->styles[SEQ_CLAMP_U8(params->style, 0, bank->count - 1)];

    uint8_t degrees[PROG_GEN_MAX_ENTRIES];
    for (uint8_t i = 0; i < count; i++) {
        degrees[i] = style->degrees[i % style->step_count];
    }
    vary_all_but_first(degrees, count, family, variation, params->seed);

    for (uint8_t i = 0; i < count; i++) {
        uint8_t semitones_above_key;
        out[i].chord_type    = prog_gen_chord_for_degree(scale_index, degrees[i],
                                                         (prog_gen_ext_t)params->extension,
                                                         &semitones_above_key);
        out[i].root          = (uint8_t)((key_pitch_class + semitones_above_key)
                                         % SEMITONES_PER_OCTAVE);
        out[i].duration_bars = bars_per_chord;
    }
    return count;
}

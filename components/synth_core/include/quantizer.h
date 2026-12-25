#pragma once

#include "chord_types.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    QUANTIZER_SCALE_CHROMATIC        = 0,
    QUANTIZER_SCALE_MAJOR            = 1,
    QUANTIZER_SCALE_NATURAL_MINOR    = 2,
    QUANTIZER_SCALE_DORIAN           = 3,
    QUANTIZER_SCALE_PHRYGIAN         = 4,
    QUANTIZER_SCALE_LYDIAN           = 5,
    QUANTIZER_SCALE_MIXOLYDIAN       = 6,
    QUANTIZER_SCALE_MINOR_PENTATONIC = 7,
    QUANTIZER_SCALE_MAJOR_PENTATONIC = 8,
    QUANTIZER_SCALE_HARMONIC_MINOR   = 9,
    QUANTIZER_SCALE_LOCRIAN          = 10,
    QUANTIZER_SCALE_WHOLE_TONE       = 11,
    QUANTIZER_SCALE_COUNT
} quantizer_scale_index_t;

typedef struct {
    const char *name;
    uint8_t intervals[SEMITONES_PER_OCTAVE];
    uint8_t size;
} quantizer_scale_t;

typedef struct {
    uint8_t root_note;
    uint8_t scale_index;
    bool    enabled;
} quantizer_state_t;

const quantizer_scale_t *quantizer_get_scale(uint8_t scale_index);

uint8_t quantizer_snap_to_scale(uint8_t midi_note, uint8_t root_note,
                                const quantizer_scale_t *scale);

uint8_t quantizer_snap_to_chord(uint8_t midi_note, uint8_t root_pitch_class,
                                chord_type_t chord_type);

#define CHORD_TONES_MAX     5
#define CHORD_INTERVALS_END (-1)

const int8_t *quantizer_chord_intervals(chord_type_t chord_type);

uint8_t quantizer_chord_tone_count(chord_type_t chord_type);

#define QUANTIZER_VOICE_MAX_ROWS 5

void quantizer_voice_chord(const uint8_t *source_notes, uint8_t row_count,
                           uint8_t root_pitch_class, chord_type_t chord_type,
                           uint8_t *voiced_notes);

#ifdef __cplusplus
}
#endif

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SEMITONES_PER_OCTAVE 12

enum {
    INTERVAL_UNISON           = 0,
    INTERVAL_MAJOR_SECOND     = 2,
    INTERVAL_MINOR_THIRD      = 3,
    INTERVAL_MAJOR_THIRD      = 4,
    INTERVAL_PERFECT_FOURTH   = 5,
    INTERVAL_DIMINISHED_FIFTH = 6,
    INTERVAL_PERFECT_FIFTH    = 7,
    INTERVAL_AUGMENTED_FIFTH  = 8,
    INTERVAL_MAJOR_SIXTH      = 9,
    INTERVAL_MINOR_SEVENTH    = 10,
    INTERVAL_MAJOR_SEVENTH    = 11
};

typedef enum {
    CHORD_MAJ       = 0,
    CHORD_MIN       = 1,
    CHORD_MAJ7      = 2,
    CHORD_MIN7      = 3,
    CHORD_DOM7      = 4,
    CHORD_SUS2      = 5,
    CHORD_SUS4      = 6,
    CHORD_DIM       = 7,
    CHORD_AUG       = 8,
    CHORD_MIN9      = 9,
    CHORD_MAJ9      = 10,
    CHORD_MAJ6      = 11,
    CHORD_MIN6      = 12,
    CHORD_DOM9      = 13,
    CHORD_ROOT_ONLY = 14,
    CHORD_M7B5      = 15,
    CHORD_TYPE_COUNT
} chord_type_t;

#define CHORD_MULTI_NOTE_COUNT  ((uint8_t)(CHORD_TYPE_COUNT - 1))

static const chord_type_t chord_type_menu_order[CHORD_TYPE_COUNT] = {
    CHORD_MAJ, CHORD_MIN, CHORD_MAJ7, CHORD_MIN7, CHORD_DOM7, CHORD_SUS2,
    CHORD_SUS4, CHORD_DIM, CHORD_AUG, CHORD_MIN9, CHORD_MAJ9, CHORD_MAJ6,
    CHORD_MIN6, CHORD_DOM9, CHORD_M7B5,
    [CHORD_MULTI_NOTE_COUNT] = CHORD_ROOT_ONLY
};

static inline int chord_type_order_index(chord_type_t type)
{
    for (int i = 0; i < CHORD_TYPE_COUNT; i++)
        if (chord_type_menu_order[i] == type) return i;
    return -1;
}

static inline int chord_order_index_wrapped(int index, int steps, int count)
{
    return (index + steps % count + count) % count;
}

static inline chord_type_t chord_type_next_multi_note(chord_type_t type, int steps)
{
    int index = chord_type_order_index(type);
    if (index < 0 || index >= CHORD_MULTI_NOTE_COUNT) return chord_type_menu_order[0];
    return chord_type_menu_order[chord_order_index_wrapped(index, steps, CHORD_MULTI_NOTE_COUNT)];
}

static inline chord_type_t chord_type_next(chord_type_t type, int steps)
{
    int index = chord_type_order_index(type);
    if (index < 0) return chord_type_menu_order[0];
    return chord_type_menu_order[chord_order_index_wrapped(index, steps, CHORD_TYPE_COUNT)];
}

static inline const char *chord_type_name(chord_type_t type)
{
    static const char *const names[CHORD_TYPE_COUNT] = {
        [CHORD_MAJ]       = "Maj",
        [CHORD_MIN]       = "Min",
        [CHORD_MAJ7]      = "Maj7",
        [CHORD_MIN7]      = "Min7",
        [CHORD_DOM7]      = "7",
        [CHORD_SUS2]      = "Sus2",
        [CHORD_SUS4]      = "Sus4",
        [CHORD_DIM]       = "Dim",
        [CHORD_AUG]       = "Aug",
        [CHORD_MIN9]      = "Min9",
        [CHORD_MAJ9]      = "Maj9",
        [CHORD_MAJ6]      = "6",
        [CHORD_MIN6]      = "Min6",
        [CHORD_DOM9]      = "9",
        [CHORD_ROOT_ONLY] = "--",
        [CHORD_M7B5]      = "m7b5"
    };
    return ((unsigned)type < CHORD_TYPE_COUNT) ? names[type] : "?";
}

static inline const char *chord_root_name(uint8_t root)
{
    static const char *const names[SEMITONES_PER_OCTAVE] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    return names[root % SEMITONES_PER_OCTAVE];
}

#ifdef __cplusplus
}
#endif

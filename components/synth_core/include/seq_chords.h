#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SEQ_CHORD_SLOTS                  8
#define SEQ_CHORD_MAX_NOTES              5
#define SEQ_CHORD_MAX_NOTES_DX7_CAN_PLAY 4
#define SEQ_CHORD_BASE                   200u

#define SEQ_NOTE_IS_CHORD_SLOT(note) ((uint8_t)(note) >= SEQ_CHORD_BASE && \
                                      (uint8_t)(note) <  SEQ_CHORD_BASE + SEQ_CHORD_SLOTS)
#define SEQ_CHORD_SLOT_OF_NOTE(note) ((uint8_t)((note) - SEQ_CHORD_BASE))
#define SEQ_NOTE_OF_CHORD_SLOT(slot) ((uint8_t)(SEQ_CHORD_BASE + (slot)))

typedef struct {
    uint8_t notes[SEQ_CHORD_MAX_NOTES];
    uint8_t count;
} seq_chord_t;

bool    seq_chords_get(uint8_t slot, seq_chord_t *out);
void    seq_chords_set(uint8_t slot, const seq_chord_t *chord);
void    seq_chords_clear(uint8_t slot);
uint8_t seq_chords_count(uint8_t slot);
bool    seq_chords_is_defined(uint8_t slot);
uint8_t seq_chords_defined_count(void);

void    seq_chords_params_defaults(seq_chord_t out[SEQ_CHORD_SLOTS]);

void    seq_chords_load_without_refresh(const seq_chord_t table[SEQ_CHORD_SLOTS]);

uint8_t seq_chords_resolve(uint8_t slot, int transpose_semitones,
                           uint8_t notes_out[SEQ_CHORD_MAX_NOTES]);

uint8_t seq_chords_selector_step(uint8_t note_or_chord, int direction);

#ifdef __cplusplus
}
#endif

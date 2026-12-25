#include "sequencer_core/seq_core_internal.h"
#include "seq_chords.h"

_Static_assert(SEQ_CHORD_BASE > SEQ_MELODIC_NOTE_MAX &&
               SEQ_CHORD_BASE + SEQ_CHORD_SLOTS - 1 <= UINT8_MAX,
               "chord slots share a uint8_t with the playable notes");

#define DX7_PATCH_OSCS_PER_VOICE 8
_Static_assert(SEQ_CHORD_MAX_NOTES_DX7_CAN_PLAY <= SEQ_TRACK_OSC_BUDGET / DX7_PATCH_OSCS_PER_VOICE,
               "a DX7 track must afford a voice for every note of a selectable chord");

#define EMPTY_NOTE 0

static seq_chord_t s_chords[SEQ_CHORD_SLOTS];

bool seq_chords_get(uint8_t slot, seq_chord_t *out)
{
    if (slot >= SEQ_CHORD_SLOTS || out == NULL) return false;
    *out = s_chords[slot];
    return true;
}

static void insertion_sort_ascending(uint8_t *notes, uint8_t count)
{
    for (int sorted = 1; sorted < count; sorted++) {
        uint8_t note = notes[sorted];
        int gap = sorted;
        while (gap > 0 && notes[gap - 1] > note) {
            notes[gap] = notes[gap - 1];
            gap--;
        }
        notes[gap] = note;
    }
}

static seq_chord_t compacted_clamped_sorted(const seq_chord_t *raw)
{
    seq_chord_t chord = {0};
    for (uint8_t i = 0; i < SEQ_CHORD_MAX_NOTES; i++) {
        if (raw->notes[i] == EMPTY_NOTE) continue;
        chord.notes[chord.count++] = sequencer_core_clamp_melodic_note(raw->notes[i]);
    }
    insertion_sort_ascending(chord.notes, chord.count);
    return chord;
}

void seq_chords_set(uint8_t slot, const seq_chord_t *chord)
{
    if (slot >= SEQ_CHORD_SLOTS || chord == NULL) return;

    s_chords[slot] = compacted_clamped_sorted(chord);
    ESP_LOGI(TAG, "chord CH%u -> %u tone(s)", slot + 1u, s_chords[slot].count);

    sequencer_core_chord_slot_changed(slot);
}

void seq_chords_load_without_refresh(const seq_chord_t table[SEQ_CHORD_SLOTS])
{
    for (uint8_t slot = 0; slot < SEQ_CHORD_SLOTS; slot++) {
        s_chords[slot] = compacted_clamped_sorted(&table[slot]);
    }
}

void seq_chords_clear(uint8_t slot)
{
    if (slot >= SEQ_CHORD_SLOTS) return;
    memset(&s_chords[slot], 0, sizeof(s_chords[slot]));
    sequencer_core_chord_slot_changed(slot);
}

uint8_t seq_chords_count(uint8_t slot)
{
    if (slot >= SEQ_CHORD_SLOTS) return 0;
    return s_chords[slot].count;
}

bool seq_chords_is_defined(uint8_t slot)
{
    return seq_chords_count(slot) > 0;
}

uint8_t seq_chords_defined_count(void)
{
    uint8_t defined = 0;
    for (uint8_t slot = 0; slot < SEQ_CHORD_SLOTS; slot++) {
        if (s_chords[slot].count > 0) defined++;
    }
    return defined;
}

void seq_chords_params_defaults(seq_chord_t out[SEQ_CHORD_SLOTS])
{
    memset(out, 0, SEQ_CHORD_SLOTS * sizeof(out[0]));
}

uint8_t seq_chords_resolve(uint8_t slot, int transpose_semitones,
                           uint8_t notes_out[SEQ_CHORD_MAX_NOTES])
{
    if (slot >= SEQ_CHORD_SLOTS) return 0;
    const seq_chord_t *chord = &s_chords[slot];
    for (uint8_t i = 0; i < chord->count; i++) {
        notes_out[i] = sequencer_core_clamp_melodic_note((int32_t)chord->notes[i]
                                                         + transpose_semitones);
    }
    return chord->count;
}

uint8_t seq_chords_selector_step(uint8_t note_or_chord, int direction)
{
    bool up   = direction >= 0;
    int  step = up ? 1 : -1;

    int next_slot;
    if (SEQ_NOTE_IS_CHORD_SLOT(note_or_chord)) {
        next_slot = SEQ_CHORD_SLOT_OF_NOTE(note_or_chord) + step;
    } else {
        int next_note = sequencer_core_clamp_melodic_note(note_or_chord) + step;
        if (next_note >= SEQ_MELODIC_NOTE_MIN && next_note <= SEQ_MELODIC_NOTE_MAX) {
            return (uint8_t)next_note;
        }
        next_slot = up ? 0 : SEQ_CHORD_SLOTS - 1;
    }

    for (; next_slot >= 0 && next_slot < SEQ_CHORD_SLOTS; next_slot += step) {
        if (seq_chords_is_defined((uint8_t)next_slot)) return SEQ_NOTE_OF_CHORD_SLOT(next_slot);
    }
    return up ? SEQ_MELODIC_NOTE_MIN : SEQ_MELODIC_NOTE_MAX;
}

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "chord_types.h"
#include "custompatches/drone_core.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DRONE_ROOT_MIN          24
#define DRONE_ROOT_MAX          72
#define DRONE_SUB_INTERVAL_MIN  (-36)
#define DRONE_SUB_INTERVAL_MAX  (-1)
#define DRONE_GATE_FRACTION_MIN 0.05f
#define DRONE_GATE_FRACTION_MAX 0.95f
#define DRONE_SWING_PCT_MAX     66

#define DRONE_FILTER_DEFAULT_CUTOFF_HZ 1100.0f
#define DRONE_FILTER_DEFAULT_Q         1.5f

#define DRONE_NO_NOTE (-1)

typedef struct {
    uint8_t main[DRONE_CHORD_MAX_NOTES];
    uint8_t main_count;
    int16_t sub_or_none;
} drone_note_set_t;

typedef struct {
    drone_note_set_t sounding;
    uint32_t         latest_event_ms;
} drone_notes_t;

typedef struct {
    bool         audible;
    uint8_t      root;
    chord_type_t chord;
    uint8_t      max_chord_notes;
    bool         sub_enabled;
    int8_t       sub_interval;
} drone_voicing_t;

uint8_t drone_voice_count_for_patch(uint16_t patch);

void drone_notes_init(drone_notes_t *notes);
void drone_notes_change_to(drone_notes_t *notes, const drone_voicing_t *voicing,
                           uint32_t land_ms);
void drone_notes_release_all(drone_notes_t *notes, uint32_t land_ms);

#ifdef __cplusplus
}
#endif

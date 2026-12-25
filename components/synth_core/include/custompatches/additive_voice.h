#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ADDITIVE_MAX_PARTIALS       12
#define ADDITIVE_MAX_OSCS_PER_VOICE (1 + ADDITIVE_MAX_PARTIALS)

typedef struct {
    uint8_t num_partials;
    float   ratio[ADDITIVE_MAX_PARTIALS];
    float   level[ADDITIVE_MAX_PARTIALS];
    float   release_ms[ADDITIVE_MAX_PARTIALS];
} additive_voice_t;

extern additive_voice_t additive_custom_voice;

void additive_voice_default(additive_voice_t *voice);

void additive_voice_configure_track(uint8_t synth_id, uint16_t num_voices,
                                    const additive_voice_t *voice);

void additive_voice_push_ratios_and_levels(uint8_t synth_id, const additive_voice_t *voice);

#ifdef __cplusplus
}
#endif

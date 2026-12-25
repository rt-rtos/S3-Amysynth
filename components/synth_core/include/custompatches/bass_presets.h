#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void bass_preset_configure_track(uint8_t synth_id, uint16_t patch,
                                 uint16_t num_voices);

float bass_preset_osc_level(uint16_t patch, uint8_t osc);

#ifdef __cplusplus
}
#endif

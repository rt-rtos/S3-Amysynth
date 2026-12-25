#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void additive_preset_configure_track(uint8_t synth_id, uint16_t patch,
                                     uint16_t num_voices);

#ifdef __cplusplus
}
#endif

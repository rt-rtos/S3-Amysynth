#pragma once

#include <stdint.h>

void  synth_level_init(void);
void  synth_level_set_lfo_headroom_gain(uint8_t synth, uint8_t mod_slot, float gain);
void  synth_level_set_mix(uint8_t synth, float gain);
void  synth_level_set_software_lfo(uint8_t synth, float gain);
void  synth_level_send(uint8_t synth);

void  synth_level_store_transport(float gain);

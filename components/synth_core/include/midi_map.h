#pragma once

#include <stdint.h>

void midi_map_cc(uint8_t channel, uint8_t cc, uint8_t value);
void midi_map_pitch_bend(uint8_t channel, uint16_t value14);
void midi_map_program(uint8_t channel, uint8_t program);
void midi_map_channel_pressure(uint8_t channel, uint8_t value);

void midi_map_service(void);

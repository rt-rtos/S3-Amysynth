#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "seq_model.h"
#include "lfo_targets.h"

#define LFO_BANK_NONE       0xFFu
#define LFO_BANK_DISCONNECT ((const seq_lfo_t *)NULL)

void lfo_bank_init(void);

void lfo_bank_service(void);

void lfo_bank_set_bpm(uint16_t bpm);

bool lfo_bank_bind(uint8_t modulated_synth, uint8_t mod_slot,
                   const lfo_target_map_t *map, const seq_lfo_t *lfo_or_disconnect,
                   uint16_t bpm, uint8_t *held_lfo_synth);

void lfo_bank_release_keep_wiring(uint8_t *held_lfo_synth);

uint8_t lfo_bank_info(uint8_t index, uint16_t *refs, bool *awaiting_free, seq_lfo_t *source);

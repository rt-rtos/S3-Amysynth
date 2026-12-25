#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "ctl_param.h"
#include "mixer.h"

#define MIXER_QUICK_SLOT_COUNT 3

bool        mixer_quick_has(mix_src_t src, uint8_t slot);
const char *mixer_quick_label(mix_src_t src, uint8_t slot);
void        mixer_quick_text(mix_src_t src, uint8_t slot, char out[CTL_PARAM_TEXT_SIZE]);
void        mixer_quick_step(mix_src_t src, uint8_t slot, int detents);

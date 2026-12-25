#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t filter_amp_pan_dist_osc_mask;
    uint16_t pitch_osc_mask;
    uint16_t scan_osc_mask;
} lfo_target_map_t;

bool lfo_targets_of_patch(uint16_t patch, lfo_target_map_t *out_or_null);

bool lfo_targets_patch_has_own_lfo(uint16_t patch);

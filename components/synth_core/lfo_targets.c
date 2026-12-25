#include "lfo_targets.h"
#include "sequencer_core.h"

#define OSC_BIT(osc) ((uint16_t)(1u << (osc)))
#define NO_OSCS      0u

enum {
    JUNO_HEAD_OSC,
    JUNO_PATCH_LFO_OSC,
    JUNO_PULSE_OSC,
    JUNO_SAW_OSC,
    JUNO_SUB_PULSE_OSC,
    JUNO_NOISE_OSC,
};

enum { ALGO_CONTROL_OSC };

enum { BASS_FIRST_OSC, BASS_SECOND_OSC };

enum { ADDITIVE_PARENT_OSC };

static const lfo_target_map_t JUNO_TARGETS = {
    .filter_amp_pan_dist_osc_mask = OSC_BIT(JUNO_HEAD_OSC),
    .pitch_osc_mask = OSC_BIT(JUNO_PULSE_OSC) | OSC_BIT(JUNO_SAW_OSC) | OSC_BIT(JUNO_SUB_PULSE_OSC),
    .scan_osc_mask  = OSC_BIT(JUNO_PULSE_OSC) | OSC_BIT(JUNO_SUB_PULSE_OSC),
};

static const lfo_target_map_t ALGO_TARGETS = {
    .filter_amp_pan_dist_osc_mask = OSC_BIT(ALGO_CONTROL_OSC),
    .pitch_osc_mask = OSC_BIT(ALGO_CONTROL_OSC),
    .scan_osc_mask  = NO_OSCS,
};

static const lfo_target_map_t BASS_TARGETS = {
    .filter_amp_pan_dist_osc_mask = OSC_BIT(BASS_FIRST_OSC) | OSC_BIT(BASS_SECOND_OSC),
    .pitch_osc_mask = OSC_BIT(BASS_FIRST_OSC) | OSC_BIT(BASS_SECOND_OSC),
    .scan_osc_mask  = OSC_BIT(BASS_FIRST_OSC) | OSC_BIT(BASS_SECOND_OSC),
};

static const lfo_target_map_t ADDITIVE_TARGETS = {
    .filter_amp_pan_dist_osc_mask = OSC_BIT(ADDITIVE_PARENT_OSC),
    .pitch_osc_mask = OSC_BIT(ADDITIVE_PARENT_OSC),
    .scan_osc_mask  = NO_OSCS,
};

static bool is_dx7_bank_patch(uint16_t patch)
{
    return patch >= SEQ_PATCH_DX7_BASE && patch <= SEQ_PATCH_DX7_MAX;
}

bool lfo_targets_of_patch(uint16_t patch, lfo_target_map_t *out_or_null)
{
    const lfo_target_map_t *targets;
    if (sequencer_core_is_juno_patch(patch))                                targets = &JUNO_TARGETS;
    else if (is_dx7_bank_patch(patch) || sequencer_core_is_fm_patch(patch)) targets = &ALGO_TARGETS;
    else if (sequencer_core_is_bass_patch(patch))                           targets = &BASS_TARGETS;
    else if (sequencer_core_is_additive_patch(patch))                       targets = &ADDITIVE_TARGETS;
    else return false;

    if (out_or_null) *out_or_null = *targets;
    return true;
}

bool lfo_targets_patch_has_own_lfo(uint16_t patch)
{
    return sequencer_core_is_juno_patch(patch) || is_dx7_bank_patch(patch);
}

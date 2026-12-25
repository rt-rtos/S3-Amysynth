#include "custompatches/fm_presets.h"
#include "custompatches/fm_voice.h"
#include "sequencer_core.h"

typedef struct {
    float ratio;
    float level;
} fm_preset_op_t;

static const fm_preset_op_t s_bass[FM_NUM_OPS] = {
    [FM_OP6] = {  1.0f, 0.00f },
    [FM_OP5] = {  1.0f, 0.00f },
    [FM_OP4] = {  1.0f, 0.00f },
    [FM_OP3] = {  1.0f, 0.00f },
    [FM_OP2] = {  1.0f, 0.35f },
    [FM_OP1] = {  1.0f, 1.00f },
};

static const fm_preset_op_t s_epiano[FM_NUM_OPS] = {
    [FM_OP6] = {  1.0f, 0.00f },
    [FM_OP5] = { 14.0f, 0.20f },
    [FM_OP4] = {  1.0f, 0.40f },
    [FM_OP3] = {  1.0f, 0.80f },
    [FM_OP2] = {  1.0f, 0.30f },
    [FM_OP1] = {  1.0f, 0.60f },
};

static const fm_preset_op_t s_bell[FM_NUM_OPS] = {
    [FM_OP6] = {  1.0f, 0.00f },
    [FM_OP5] = {  3.5f, 0.50f },
    [FM_OP4] = {  1.4f, 0.40f },
    [FM_OP3] = {  1.0f, 0.70f },
    [FM_OP2] = {  7.0f, 0.35f },
    [FM_OP1] = {  1.0f, 0.60f },
};

static const fm_preset_op_t s_lead[FM_NUM_OPS] = {
    [FM_OP6] = {  1.0f, 0.00f },
    [FM_OP5] = {  1.0f, 0.00f },
    [FM_OP4] = {  1.0f, 0.00f },
    [FM_OP3] = {  1.0f, 0.00f },
    [FM_OP2] = {  2.0f, 0.60f },
    [FM_OP1] = {  1.0f, 1.00f },
};

static const fm_preset_op_t *fm_preset_ops(uint16_t patch)
{
    switch (patch) {
        case SEQ_PATCH_FM_BASS:   return s_bass;
        case SEQ_PATCH_FM_EPIANO: return s_epiano;
        case SEQ_PATCH_FM_BELL:   return s_bell;
        case SEQ_PATCH_FM_LEAD:   return s_lead;
        default:                  return NULL;
    }
}

void fm_preset_configure_track(uint8_t synth_id, uint16_t patch,
                               uint16_t num_voices)
{
    fm_voice_t voice;
    fm_voice_default(&voice);
    const fm_preset_op_t *preset_ops = fm_preset_ops(patch);
    if (preset_ops) {
        voice.algorithm = FM_ALGO_OF_PRESETS;
        for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
            voice.op_ratio[op] = preset_ops[op].ratio;
            voice.op_level[op] = preset_ops[op].level;
        }
    }
    fm_voice_configure_track(synth_id, num_voices, &voice);
}

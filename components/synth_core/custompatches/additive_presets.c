#include "custompatches/additive_presets.h"
#include "custompatches/additive_voice.h"
#include "sequencer_core.h"

static const additive_voice_t s_bell = {
    .num_partials = 6,
    .ratio      = {    1.0f,   2.76f,   5.40f,  8.93f, 13.34f, 18.64f },
    .level      = {    1.0f,   0.70f,   0.45f,  0.30f,  0.18f,  0.10f },
    .release_ms = { 2500.0f, 1800.0f, 1200.0f, 800.0f, 500.0f, 300.0f },
};

void additive_preset_configure_track(uint8_t synth_id, uint16_t patch,
                                     uint16_t num_voices)
{
    if (patch == SEQ_PATCH_ADDITIVE_BELL) {
        additive_voice_configure_track(synth_id, num_voices, &s_bell);
        return;
    }
    additive_voice_t organ;
    additive_voice_default(&organ);
    additive_voice_configure_track(synth_id, num_voices, &organ);
}

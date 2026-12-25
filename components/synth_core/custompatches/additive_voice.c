#include "custompatches/additive_voice.h"
#include "amy.h"
#include "amy_helpers.h"
#include "seq_clamp.h"

#define ADDITIVE_CONTROL_OSC        0
#define ADDITIVE_DEFAULT_PARTIALS   8

#define ADDITIVE_CONTROL_ATTACK_MS  5
#define ADDITIVE_CONTROL_DECAY_MS   400
#define ADDITIVE_CONTROL_SUSTAIN    0.7f
#define ADDITIVE_CONTROL_RELEASE_MS 250
#define ADDITIVE_PARTIAL_ATTACK_MS  3

enum { ADDITIVE_CONTROL_BP_ATTACK, ADDITIVE_CONTROL_BP_DECAY, ADDITIVE_CONTROL_BP_RELEASE };
enum { ADDITIVE_PARTIAL_BP_ATTACK, ADDITIVE_PARTIAL_BP_RELEASE };

#define ADDITIVE_RATIO_MIN 0.01f

_Static_assert(ADDITIVE_DEFAULT_PARTIALS <= ADDITIVE_MAX_PARTIALS, "default voice exceeds the partial arrays");

additive_voice_t additive_custom_voice;

static uint16_t additive_partial_osc(uint8_t partial)
{
    return (uint16_t)(ADDITIVE_CONTROL_OSC + 1 + partial);
}

static uint8_t additive_active_partials(const additive_voice_t *voice)
{
    return SEQ_CLAMP_U8(voice->num_partials, 1, ADDITIVE_MAX_PARTIALS);
}

static float additive_ratio_to_freq_coef_hz(float ratio)
{
    bool ratio_usable = ratio > ADDITIVE_RATIO_MIN;
    return ratio_usable ? ZERO_LOGFREQ_IN_HZ * ratio : ZERO_LOGFREQ_IN_HZ;
}

void additive_voice_default(additive_voice_t *voice)
{
    if (!voice) return;
    voice->num_partials = ADDITIVE_DEFAULT_PARTIALS;
    for (uint8_t i = 0; i < ADDITIVE_MAX_PARTIALS; i++) {
        bool active = i < ADDITIVE_DEFAULT_PARTIALS;
        float harmonic = (float)(i + 1);
        voice->ratio[i]      = active ? harmonic : 1.0f;
        voice->level[i]      = active ? 1.0f / harmonic : 0.0f;
        voice->release_ms[i] = 0.0f;
    }
}

static void additive_set_eg0_breakpoint(amy_event *e, uint8_t index, uint32_t time_ms, float value)
{
    e->eg0_times[index]  = time_ms;
    e->eg0_values[index] = value;
}

static void additive_voice_allocate(uint8_t synth_id, uint16_t num_voices, uint8_t num_partials)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth          = synth_id;
    e->num_voices     = num_voices;
    e->oscs_per_voice = (uint8_t)(1 + num_partials);
    amy_helpers_event_send(e);
}

static void additive_set_partial_count(amy_event *e, uint8_t num_partials)
{
    e->preset = num_partials;
}

static void additive_send_control_osc(uint8_t synth_id, uint8_t num_partials)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth                 = synth_id;
    e->osc                   = ADDITIVE_CONTROL_OSC;
    e->wave                  = BYO_PARTIALS;
    additive_set_partial_count(e, num_partials);
    e->freq_coefs[COEF_NOTE] = 1.0f;
    e->amp_coefs[COEF_CONST] = 1.0f;
    e->amp_coefs[COEF_VEL]   = 1.0f;
    e->amp_coefs[COEF_EG0]   = 1.0f;
    e->eg_type[0]            = ENVELOPE_NORMAL;
    additive_set_eg0_breakpoint(e, ADDITIVE_CONTROL_BP_ATTACK, ADDITIVE_CONTROL_ATTACK_MS, 1.0f);
    additive_set_eg0_breakpoint(e, ADDITIVE_CONTROL_BP_DECAY, ADDITIVE_CONTROL_DECAY_MS, ADDITIVE_CONTROL_SUSTAIN);
    additive_set_eg0_breakpoint(e, ADDITIVE_CONTROL_BP_RELEASE, ADDITIVE_CONTROL_RELEASE_MS, 0.0f);
    amy_helpers_event_send(e);
}

static void additive_send_partial_osc(uint8_t synth_id, const additive_voice_t *voice, uint8_t partial)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth                  = synth_id;
    e->osc                    = additive_partial_osc(partial);
    e->wave                   = PARTIAL;
    e->freq_coefs[COEF_NOTE]  = 1.0f;
    e->freq_coefs[COEF_CONST] = additive_ratio_to_freq_coef_hz(voice->ratio[partial]);
    e->amp_coefs[COEF_CONST]  = voice->level[partial];
    e->amp_coefs[COEF_VEL]    = 1.0f;
    bool has_own_release = voice->release_ms[partial] > 0.0f;
    if (has_own_release) {
        e->amp_coefs[COEF_EG0] = 1.0f;
        e->eg_type[0]          = ENVELOPE_NORMAL;
        additive_set_eg0_breakpoint(e, ADDITIVE_PARTIAL_BP_ATTACK, ADDITIVE_PARTIAL_ATTACK_MS, 1.0f);
        additive_set_eg0_breakpoint(e, ADDITIVE_PARTIAL_BP_RELEASE, (uint32_t)voice->release_ms[partial], 0.0f);
    }
    amy_helpers_event_send(e);
}

void additive_voice_configure_track(uint8_t synth_id, uint16_t num_voices,
                                    const additive_voice_t *voice)
{
    if (!voice) return;
    uint8_t num_partials = additive_active_partials(voice);
    additive_voice_allocate(synth_id, num_voices, num_partials);
    additive_send_control_osc(synth_id, num_partials);
    for (uint8_t partial = 0; partial < num_partials; partial++) {
        additive_send_partial_osc(synth_id, voice, partial);
    }
}

void additive_voice_push_ratios_and_levels(uint8_t synth_id, const additive_voice_t *voice)
{
    if (!voice) return;
    uint8_t num_partials = additive_active_partials(voice);
    for (uint8_t partial = 0; partial < num_partials; partial++) {
        amy_event *e = amy_helpers_event_begin();
        e->synth                  = synth_id;
        e->osc                    = additive_partial_osc(partial);
        e->freq_coefs[COEF_CONST] = additive_ratio_to_freq_coef_hz(voice->ratio[partial]);
        e->amp_coefs[COEF_CONST]  = voice->level[partial];
        amy_helpers_event_send(e);
    }
}

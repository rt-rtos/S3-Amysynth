#include "custompatches/bass_presets.h"
#include "sequencer_core.h"
#include "amy.h"
#include "amy_helpers.h"
#include "voice_config.h"

enum { HEAD_OSC, TAIL_OSC, AUDIBLE_OSCS };

#define BASS_PRESET_COUNT  (SEQ_PATCH_BASS_MAX - SEQ_PATCH_BASS_BASE + 1)
#define BASS_INDEX(patch)  ((patch) - SEQ_PATCH_BASS_BASE)

static const float s_osc_level[BASS_PRESET_COUNT][AUDIBLE_OSCS] = {
    [BASS_INDEX(SEQ_PATCH_BASS_1)] = { [HEAD_OSC] = 0.8f, [TAIL_OSC] = 1.0f },
    [BASS_INDEX(SEQ_PATCH_BASS_2)] = { [HEAD_OSC] = 1.0f, [TAIL_OSC] = 0.7f },
    [BASS_INDEX(SEQ_PATCH_BASS_3)] = { [HEAD_OSC] = 1.0f, [TAIL_OSC] = 0.7f },
};

float bass_preset_osc_level(uint16_t patch, uint8_t osc)
{
    if (!sequencer_core_is_bass_patch(patch) || osc >= AUDIBLE_OSCS)
        return 1.0f;
    return s_osc_level[BASS_INDEX(patch)][osc];
}

typedef struct {
    uint32_t attack_ms;
    uint32_t decay_ms;
    float    sustain;
    uint32_t release_ms;
} adsr_t;

static amy_event *begin_bass_osc(uint8_t synth, uint16_t patch, uint8_t osc, uint16_t wave,
                                 adsr_t amp_env)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth = synth;
    e->osc   = osc;
    e->wave  = wave;
    if (osc == HEAD_OSC) e->chained_osc = TAIL_OSC;
    e->freq_coefs[COEF_NOTE] = 1.0f;
    e->amp_coefs[COEF_CONST] = bass_preset_osc_level(patch, osc);
    e->amp_coefs[COEF_VEL]   = 1.0f;
    e->amp_coefs[COEF_EG0]   = 1.0f;
    e->eg_type[0]    = ENVELOPE_NORMAL;
    e->eg0_times[0]  = amp_env.attack_ms;   e->eg0_values[0] = 1.0f;
    e->eg0_times[1]  = amp_env.decay_ms;    e->eg0_values[1] = amp_env.sustain;
    e->eg0_times[2]  = amp_env.release_ms;  e->eg0_values[2] = 0.0f;
    return e;
}

static void transpose(amy_event *e, float frequency_ratio)
{
    e->freq_coefs[COEF_CONST] = ZERO_LOGFREQ_IN_HZ * frequency_ratio;
}

typedef struct {
    float  rest_hz;
    float  sweep_octaves;
    float  resonance;
    adsr_t sweep_env;
} swept_lowpass_t;

static void add_swept_lowpass(amy_event *e, const swept_lowpass_t *lowpass)
{
    const adsr_t sweep_env = lowpass->sweep_env;
    e->filter_type                   = FILTER_LPF24;
    e->resonance                     = lowpass->resonance;
    e->filter_freq_coefs[COEF_CONST] = lowpass->rest_hz;
    e->filter_freq_coefs[COEF_EG1]   = lowpass->sweep_octaves;
    e->eg_type[1]    = ENVELOPE_NORMAL;
    e->eg1_times[0]  = sweep_env.attack_ms;   e->eg1_values[0] = 1.0f;
    e->eg1_times[1]  = sweep_env.decay_ms;    e->eg1_values[1] = sweep_env.sustain;
    e->eg1_times[2]  = sweep_env.release_ms;  e->eg1_values[2] = 0.0f;
}

static void add_swept_lowpass_to_whole_voice(amy_event *head, const swept_lowpass_t *lowpass)
{
    add_swept_lowpass(head, lowpass);
}

static void add_swept_lowpass_to_tail_only(amy_event *tail, const swept_lowpass_t *lowpass)
{
    add_swept_lowpass(tail, lowpass);
}

static void configure_detuned_bass(uint8_t synth)
{
    const adsr_t amp_env = { .attack_ms = 5, .decay_ms = 250, .sustain = 0.4f, .release_ms = 150 };
    const swept_lowpass_t lowpass = {
        .rest_hz = 120.0f, .sweep_octaves = 4.06f, .resonance = 0.5f,
        .sweep_env = { .attack_ms = 5, .decay_ms = 450, .sustain = 0.15f, .release_ms = 200 },
    };
    const float detune_ratio = 1.005f;

    amy_event *saw = begin_bass_osc(synth, SEQ_PATCH_BASS_1, HEAD_OSC, SAW_DOWN, amp_env);
    transpose(saw, detune_ratio);
    amy_helpers_event_send(saw);

    amy_event *pulse = begin_bass_osc(synth, SEQ_PATCH_BASS_1, TAIL_OSC, PULSE, amp_env);
    add_swept_lowpass_to_tail_only(pulse, &lowpass);
    amy_helpers_event_send(pulse);
}

static void configure_acid_bass(uint8_t synth)
{
    const adsr_t sine_env = { .attack_ms = 10, .decay_ms = 180, .sustain = 0.5f, .release_ms = 100 };
    const adsr_t saw_env  = { .attack_ms = 5,  .decay_ms = 120, .sustain = 0.2f, .release_ms = 100 };
    const swept_lowpass_t lowpass = {
        .rest_hz = 80.0f, .sweep_octaves = 4.5f, .resonance = 1.5f,
        .sweep_env = { .attack_ms = 5, .decay_ms = 350, .sustain = 0.1f, .release_ms = 180 },
    };

    amy_event *sine = begin_bass_osc(synth, SEQ_PATCH_BASS_2, HEAD_OSC, SINE, sine_env);
    add_swept_lowpass_to_whole_voice(sine, &lowpass);
    amy_helpers_event_send(sine);

    amy_event *saw = begin_bass_osc(synth, SEQ_PATCH_BASS_2, TAIL_OSC, SAW_DOWN, saw_env);
    amy_helpers_event_send(saw);
}

static void configure_sub_octave_bass(uint8_t synth)
{
    const adsr_t pulse_env = { .attack_ms = 5, .decay_ms = 200, .sustain = 0.7f, .release_ms = 150 };
    const adsr_t sub_env   = { .attack_ms = 2, .decay_ms = 100, .sustain = 0.5f, .release_ms = 120 };
    const float  octave_down = 0.5f;

    amy_event *pulse = begin_bass_osc(synth, SEQ_PATCH_BASS_3, HEAD_OSC, PULSE, pulse_env);
    amy_helpers_event_send(pulse);

    amy_event *sub = begin_bass_osc(synth, SEQ_PATCH_BASS_3, TAIL_OSC, SAW_DOWN, sub_env);
    transpose(sub, octave_down);
    amy_helpers_event_send(sub);
}

void bass_preset_configure_track(uint8_t synth_id, uint16_t patch,
                                 uint16_t num_voices)
{
    const uint8_t oscs_per_voice = AUDIBLE_OSCS + VOICE_NATIVE_LFO_OSCS;
    voice_reset_pool(synth_id, num_voices, oscs_per_voice);
    voice_silence_oscs(synth_id, AUDIBLE_OSCS, oscs_per_voice);

    switch (patch) {
        case SEQ_PATCH_BASS_1: configure_detuned_bass(synth_id);    break;
        case SEQ_PATCH_BASS_2: configure_acid_bass(synth_id);       break;
        case SEQ_PATCH_BASS_3: configure_sub_octave_bass(synth_id); break;
        default: break;
    }
}

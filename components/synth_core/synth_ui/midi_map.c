#include "midi_map.h"
#include "synth_ui/synth_ui_internal.h"
#include "mixer.h"
#include "sequencer_core.h"
#include "arp_core.h"
#include "custompatches/drone_core.h"
#include "ctl_param.h"
#include "param_range.h"
#include "voice_config.h"
#include "sdkconfig.h"
#if CONFIG_SYNTH_WIRELESS
#include "live_play.h"
#endif
#if CONFIG_SYNTH_BLE_MIDI_LOG
#include "esp_log.h"
#endif
#include <math.h>
#include <stdbool.h>

#if CONFIG_SYNTH_BLE_MIDI_LOG
static const char *TAG = "midi_map";
#define LOG_APPLIED(...) ESP_LOGI(TAG, __VA_ARGS__)
#else
#define LOG_APPLIED(...) ((void)0)
#endif

#define MIDI_CHANNEL_COUNT 16
#define MIDI_CHANNEL_MASK  0x0F
#define MIDI_DATA_MASK     0x7F
#define MIDI_DATA_MAX      127
#define CC_COUNT           128
#define CC_SWITCH_ON_MIN   64
#define PROGRAMS_PER_BANK  128u

enum {
    CC_GLIDE_TIME    = 5,
    CC_VOLUME        = 7,
    CC_BANK_LSB      = 32,
    CC_SUSTAIN_PEDAL = 64,
    CC_RESONANCE     = 71,
    CC_RELEASE_TIME  = 72,
    CC_ATTACK_TIME   = 73,
    CC_CUTOFF        = 74,
    CC_DECAY_TIME    = 75,
    CC_ALL_SOUND_OFF = 120,
    CC_ALL_NOTES_OFF = 123,
};

#define WIRE_CHANNEL(shown_channel) ((shown_channel) - 1)

enum {
    CHANNEL_LIVE         = WIRE_CHANNEL(1),
    CHANNEL_ARP          = WIRE_CHANNEL(2),
    CHANNEL_DRONE        = WIRE_CHANNEL(3),
    CHANNEL_FIRST_LAYER  = WIRE_CHANNEL(4),
    CHANNEL_LAST_LAYER   = CHANNEL_FIRST_LAYER + SEQ_MAX_LAYERS - 1,
    CHANNEL_DRUMS        = WIRE_CHANNEL(10),
    CHANNEL_MIXER_CURSOR = WIRE_CHANNEL(16),
};
_Static_assert(CHANNEL_LAST_LAYER < CHANNEL_DRUMS, "layer channels overlap the drum channel");

#define DIRTY_BITS_PER_WORD 32u
#define CC_DIRTY_WORDS      (CC_COUNT / DIRTY_BITS_PER_WORD)

static uint8_t  s_latched_cc[MIDI_CHANNEL_COUNT][CC_COUNT];
static uint8_t  s_latched_program[MIDI_CHANNEL_COUNT];
static uint32_t s_dirty_ccs[MIDI_CHANNEL_COUNT][CC_DIRTY_WORDS];
static uint32_t s_dirty_programs;
_Static_assert(MIDI_CHANNEL_COUNT <= DIRTY_BITS_PER_WORD, "one bit per channel");

static void publish_dirty_bit(uint32_t *word, unsigned bit)
{
    __atomic_fetch_or(word, 1u << bit, __ATOMIC_RELEASE);
}

static uint32_t take_dirty_bits(uint32_t *word)
{
    return __atomic_exchange_n(word, 0u, __ATOMIC_ACQUIRE);
}

#if CONFIG_SYNTH_WIRELESS
static bool handled_as_live_note_control(uint8_t cc, uint8_t value)
{
    switch (cc) {
        case CC_SUSTAIN_PEDAL:
            live_play_sustain(value >= CC_SWITCH_ON_MIN);
            return true;
        case CC_ALL_SOUND_OFF:
        case CC_ALL_NOTES_OFF:
            live_play_all_notes_off();
            return true;
        default:
            return false;
    }
}
#endif

/* BLE host task: only latch here, the setters belong to midi_map_service() on the UI task. */
void midi_map_cc(uint8_t channel, uint8_t cc, uint8_t value)
{
    channel &= MIDI_CHANNEL_MASK;
    cc &= MIDI_DATA_MASK;
#if CONFIG_SYNTH_WIRELESS
    if (channel == CHANNEL_LIVE && handled_as_live_note_control(cc, value)) return;
#endif
    s_latched_cc[channel][cc] = value & MIDI_DATA_MASK;
    publish_dirty_bit(&s_dirty_ccs[channel][cc / DIRTY_BITS_PER_WORD], cc % DIRTY_BITS_PER_WORD);
}

void midi_map_program(uint8_t channel, uint8_t program)
{
    channel &= MIDI_CHANNEL_MASK;
    s_latched_program[channel] = program & MIDI_DATA_MASK;
    publish_dirty_bit(&s_dirty_programs, channel);
}

void midi_map_pitch_bend(uint8_t channel, uint16_t value14)
{
    (void)channel;
    (void)value14;
}

void midi_map_channel_pressure(uint8_t channel, uint8_t value)
{
    (void)channel;
    (void)value;
}

static bool layer_target(uint8_t layer, mix_src_t *out)
{
    *out = (mix_src_t){ .kind = MIX_SRC_LAYER, .layer = layer };
    return layer < sequencer_core_get_num_layers();
}

static bool first_drum_layer_target(mix_src_t *out)
{
    uint8_t layers = sequencer_core_get_num_layers();
    for (uint8_t layer = 0; layer < layers; layer++) {
        if (sequencer_core_get_layer_type(layer) == SEQ_LAYER_DRUM) return layer_target(layer, out);
    }
    return false;
}

static bool live_target(mix_src_t *out)
{
#if CONFIG_SYNTH_WIRELESS
    *out = (mix_src_t){ .kind = MIX_SRC_LIVE };
    return live_play_is_ready();
#else
    (void)out;
    return false;
#endif
}

static bool row_takes_midi_control(uint8_t row_kind)
{
    return row_kind != MIX_SRC_TRACK && row_kind != MIX_SRC_CLIP;
}

static bool mixer_cursor_target(mix_src_t *out)
{
    char unused_row_name[MIXER_ROW_NAME_SIZE];
    if (!synth_ui_mixer_cursor_row(out, unused_row_name)) return false;
#if CONFIG_SYNTH_WIRELESS
    if (out->kind == MIX_SRC_LIVE) return live_play_is_ready();
#endif
    return row_takes_midi_control(out->kind);
}

static bool target_of_channel(uint8_t channel, mix_src_t *out)
{
    if (channel >= CHANNEL_FIRST_LAYER && channel <= CHANNEL_LAST_LAYER)
        return layer_target((uint8_t)(channel - CHANNEL_FIRST_LAYER), out);
    switch (channel) {
        case CHANNEL_LIVE:
            return live_target(out);
        case CHANNEL_ARP:
            *out = (mix_src_t){ .kind = MIX_SRC_ARP };
            return true;
        case CHANNEL_DRONE:
            *out = (mix_src_t){ .kind = MIX_SRC_DRONE };
            return true;
        case CHANNEL_DRUMS:
            return first_drum_layer_target(out);
        case CHANNEL_MIXER_CURSOR:
            return mixer_cursor_target(out);
        default:
            return false;
    }
}

static bool is_melodic_layer(mix_src_t target)
{
    return target.kind == MIX_SRC_LAYER && target.layer < sequencer_core_get_num_layers()
        && sequencer_core_get_layer_type(target.layer) == SEQ_LAYER_MELODIC;
}

static bool apply_glide(mix_src_t target, uint16_t ms)
{
    switch (target.kind) {
        case MIX_SRC_LAYER:
            if (!is_melodic_layer(target)) return false;
            sequencer_core_set_melodic_portamento_ms(target.layer, ms);
            return true;
        case MIX_SRC_ARP:
            arp_set_portamento_ms(ms);
            return true;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:
            live_play_set_glide_ms(ms);
            return true;
#endif
        default:
            return false;
    }
}

static bool apply_patch(mix_src_t target, uint16_t patch)
{
    if (patch > SEQ_PATCH_MAX || sequencer_core_patch_unavailable(patch)) return false;
    switch (target.kind) {
        case MIX_SRC_LAYER:
            if (!is_melodic_layer(target)) return false;
            sequencer_core_set_layer_patch(target.layer, patch);
            return true;
        case MIX_SRC_ARP:
            arp_set_patch(patch);
            return true;
        case MIX_SRC_DRONE:
            drone_set_patch(patch);
            return true;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:
            live_play_set_patch(patch);
            return true;
#endif
        default:
            return false;
    }
}

static const char *apply_cc_and_name_param(mix_src_t target, uint8_t cc, uint8_t value)
{
    float norm = (float)value / (float)MIDI_DATA_MAX;
    switch (cc) {
        case CC_CUTOFF:
            return ctl_param_set_norm(target, CTL_CUTOFF, norm) ? "cutoff" : NULL;
        case CC_RESONANCE:
            return ctl_param_set_norm(target, CTL_Q, norm) ? "resonance" : NULL;
        case CC_ATTACK_TIME:
            return ctl_param_set_norm(target, CTL_EG0_ATTACK, norm) ? "attack" : NULL;
        case CC_DECAY_TIME:
            return ctl_param_set_norm(target, CTL_EG0_DECAY, norm) ? "decay" : NULL;
        case CC_RELEASE_TIME:
            return ctl_param_set_norm(target, CTL_EG0_RELEASE, norm) ? "release" : NULL;
        case CC_GLIDE_TIME: {
            uint16_t ms = (uint16_t)lroundf(param_range_from_norm(&PARAM_RANGE_GLIDE_MS, norm));
            return apply_glide(target, ms) ? "glide" : NULL;
        }
        case CC_VOLUME:
            mixer_set_pos(target, (uint8_t)lroundf(param_range_from_norm(&PARAM_RANGE_MIX_POS, norm)));
            return "level";
        default:
            return NULL;
    }
}

static void apply_latched_cc(uint8_t channel, mix_src_t target, uint8_t cc)
{
    if (target.kind == MIX_SRC_MASTER && cc != CC_VOLUME) return;
    const char *param = apply_cc_and_name_param(target, cc, s_latched_cc[channel][cc]);
    if (param) LOG_APPLIED("ch %u cc %u -> %s", channel + 1u, cc, param);
}

static void apply_latched_program(uint8_t channel, mix_src_t target)
{
    uint8_t  bank    = s_latched_cc[channel][CC_BANK_LSB];
    uint8_t  program = s_latched_program[channel];
    uint16_t patch   = (uint16_t)(bank * PROGRAMS_PER_BANK + program);
    if (apply_patch(target, patch))
        LOG_APPLIED("ch %u program %u -> patch %u", channel + 1u, program, patch);
}

void midi_map_service(void)
{
    uint32_t dirty_programs = take_dirty_bits(&s_dirty_programs);

    for (uint8_t channel = 0; channel < MIDI_CHANNEL_COUNT; channel++) {
        uint32_t dirty_ccs[CC_DIRTY_WORDS];
        bool any_cc_dirty = false;
        for (unsigned word = 0; word < CC_DIRTY_WORDS; word++) {
            dirty_ccs[word] = take_dirty_bits(&s_dirty_ccs[channel][word]);
            any_cc_dirty |= dirty_ccs[word] != 0;
        }
        bool program_dirty = (dirty_programs >> channel) & 1u;
        if (!any_cc_dirty && !program_dirty) continue;

        mix_src_t target;
        if (!target_of_channel(channel, &target)) continue;

        for (unsigned word = 0; word < CC_DIRTY_WORDS; word++) {
            for (uint32_t bits = dirty_ccs[word]; bits; bits &= bits - 1u) {
                unsigned bit = (unsigned)__builtin_ctz(bits);
                apply_latched_cc(channel, target, (uint8_t)(word * DIRTY_BITS_PER_WORD + bit));
            }
        }
        if (program_dirty) apply_latched_program(channel, target);
    }
}

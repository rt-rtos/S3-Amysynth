#include "synth_level.h"
#include "synth_slots.h"
#include "amy.h"
#include "amy_helpers.h"

static float s_lfo_headroom_gain[SYNTH_SLOT_COUNT][NUM_MOD_SOURCES];
static float s_mixer_gain[SYNTH_SLOT_COUNT];
static float s_software_lfo_gain[SYNTH_SLOT_COUNT];
static float s_transport_gain = 1.0f;

static float product_of_gains(uint8_t synth)
{
    float gain = s_lfo_headroom_gain[synth][0] * s_lfo_headroom_gain[synth][1]
               * s_mixer_gain[synth] * s_software_lfo_gain[synth];
    bool follows_transport = synth != LIVE_SYNTH;
    return follows_transport ? gain * s_transport_gain : gain;
}

/* Send even an unchanged level: loading a patch resets AMY's copy to 1. */
static void send_level(uint8_t synth)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth       = synth;
    e->synth_level = product_of_gains(synth);
    amy_helpers_event_send(e);
}

void synth_level_init(void)
{
    for (uint16_t synth = 0; synth < SYNTH_SLOT_COUNT; synth++) {
        s_lfo_headroom_gain[synth][0] = 1.0f;
        s_lfo_headroom_gain[synth][1] = 1.0f;
        s_mixer_gain[synth]           = 1.0f;
        s_software_lfo_gain[synth]    = 1.0f;
    }
    s_transport_gain = 1.0f;
}

void synth_level_set_lfo_headroom_gain(uint8_t synth, uint8_t mod_slot, float gain)
{
    if (synth >= SYNTH_SLOT_COUNT || mod_slot >= NUM_MOD_SOURCES) return;
    s_lfo_headroom_gain[synth][mod_slot] = gain;
    send_level(synth);
}

void synth_level_set_mix(uint8_t synth, float gain)
{
    if (synth >= SYNTH_SLOT_COUNT) return;
    s_mixer_gain[synth] = gain;
    send_level(synth);
}

void synth_level_set_software_lfo(uint8_t synth, float gain)
{
    if (synth >= SYNTH_SLOT_COUNT) return;
    s_software_lfo_gain[synth] = gain;
    send_level(synth);
}

void synth_level_store_transport(float gain)
{
    s_transport_gain = gain;
}

void synth_level_send(uint8_t synth)
{
    if (synth >= SYNTH_SLOT_COUNT) return;
    send_level(synth);
}

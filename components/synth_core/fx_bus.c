#include "fx_bus.h"
#include "synth_slots.h"

static bool s_group_split[FX_GROUP_COUNT];
static bool s_clips_loaded;

_Static_assert(CLIP_SLOT_COUNT <= FX_GROUP_FIXED_SYNTHS_MAX,
               "fx_group_fixed_synths() would overflow its output");
_Static_assert(SEQ_MAX_TRACKS <= FX_GROUP_FIXED_SYNTHS_MAX,
               "fx_group_fixed_synths() would overflow its output");

fx_group_t fx_group_of_synth(uint8_t synth)
{
    if (synth >= CLIP_SYNTH_BASE && synth < CLIP_SYNTH_BASE + CLIP_SLOT_COUNT)
        return FX_GROUP_CLIPS;
    if (synth == DRONE_SYNTH_MAIN || synth == DRONE_SYNTH_SUB)
        return FX_GROUP_DRONES;
    if (synth >= SEQ_DRUM_SYNTH_BASE && synth < SEQ_DRUM_SYNTH_BASE + SEQ_MAX_TRACKS)
        return FX_GROUP_DRUMS;
    return FX_GROUP_MELODIC;
}

uint8_t fx_group_own_bus(fx_group_t g)
{
    switch (g) {
        case FX_GROUP_DRUMS:  return FX_BUS_DRUMS;
        case FX_GROUP_DRONES: return FX_BUS_DRONES;
        case FX_GROUP_CLIPS:  return FX_BUS_CLIPS;
        default:              return FX_BUS_MAIN;
    }
}

fx_group_t fx_group_of_bus(uint8_t bus)
{
    switch (bus) {
        case FX_BUS_DRUMS:  return FX_GROUP_DRUMS;
        case FX_BUS_DRONES: return FX_GROUP_DRONES;
        case FX_BUS_CLIPS:  return FX_GROUP_CLIPS;
        default:            return FX_GROUP_MELODIC;
    }
}

static bool group_split_is_selectable(fx_group_t g)
{
    return g == FX_GROUP_DRUMS || g == FX_GROUP_DRONES;
}

bool fx_group_is_split(fx_group_t g)
{
    if (g == FX_GROUP_CLIPS) return true;
    return group_split_is_selectable(g) && s_group_split[g];
}

bool fx_group_store_split(fx_group_t g, bool on)
{
    bool changed = group_split_is_selectable(g) && s_group_split[g] != on;
    if (changed) s_group_split[g] = on;
    return changed;
}

uint8_t fx_group_current_bus(fx_group_t g)
{
    return fx_group_is_split(g) ? fx_group_own_bus(g) : FX_BUS_MAIN;
}

uint8_t fx_bus_for_synth(uint8_t synth)
{
    return fx_group_current_bus(fx_group_of_synth(synth));
}

bool fx_bus_is_active(uint8_t bus)
{
    if (bus == FX_BUS_MAIN) return true;
    if (bus == FX_BUS_CLIPS) return s_clips_loaded;
    return fx_group_is_split(fx_group_of_bus(bus));
}

void fx_bus_set_clips_loaded(bool loaded)
{
    s_clips_loaded = loaded;
}

const char *fx_group_name(fx_group_t g)
{
    switch (g) {
        case FX_GROUP_DRUMS:  return "Drums";
        case FX_GROUP_DRONES: return "Drones";
        case FX_GROUP_CLIPS:  return "Clips";
        default:              return "Melodic";
    }
}

const char *fx_bus_label(uint8_t bus)
{
    if (bus == FX_BUS_MAIN) return "Main";
    return fx_group_name(fx_group_of_bus(bus));
}

uint8_t fx_group_fixed_synths(fx_group_t g, uint8_t synths[FX_GROUP_FIXED_SYNTHS_MAX])
{
    switch (g) {
        case FX_GROUP_DRUMS:
            for (uint8_t i = 0; i < SEQ_MAX_TRACKS; i++)
                synths[i] = (uint8_t)(SEQ_DRUM_SYNTH_BASE + i);
            return SEQ_MAX_TRACKS;
        case FX_GROUP_CLIPS:
            for (uint8_t i = 0; i < CLIP_SLOT_COUNT; i++)
                synths[i] = (uint8_t)(CLIP_SYNTH_BASE + i);
            return CLIP_SLOT_COUNT;
        case FX_GROUP_DRONES:
            synths[0] = DRONE_SYNTH_MAIN;
            synths[1] = DRONE_SYNTH_SUB;
            return 2;
        default:
            return 0;
    }
}

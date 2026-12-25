#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FX_GROUP_MELODIC,
    FX_GROUP_DRUMS,
    FX_GROUP_DRONES,
    FX_GROUP_CLIPS,
    FX_GROUP_COUNT
} fx_group_t;

enum {
    FX_BUS_MAIN,
    FX_BUS_DRUMS,
    FX_BUS_DRONES,
    FX_BUS_CLIPS,
    FX_BUS_COUNT
};
_Static_assert(FX_GROUP_DRUMS == 1 && FX_GROUP_DRONES == 2 && FX_GROUP_CLIPS == 3,
               "projects store group numbers: bump GLOB_VERSION");
_Static_assert(FX_BUS_MAIN == 0 && FX_BUS_DRUMS == 1 && FX_BUS_DRONES == 2 && FX_BUS_CLIPS == 3,
               "projects store bus numbers: bump GLOB_VERSION and DYNA_VERSION");
_Static_assert(FX_BUS_CLIPS == FX_BUS_COUNT - 1, "a clip bounce records every bus below the clips bus");

#define FX_GROUPS_ON_OWN_BUS_MASK_DEFAULT 0u

fx_group_t fx_group_of_synth(uint8_t synth);
fx_group_t fx_group_of_bus(uint8_t bus);
uint8_t    fx_group_own_bus(fx_group_t g);
uint8_t    fx_group_current_bus(fx_group_t g);
uint8_t    fx_bus_for_synth(uint8_t synth);

bool       fx_group_is_split(fx_group_t g);
bool       fx_group_store_split(fx_group_t g, bool on);
bool       fx_bus_is_active(uint8_t bus);
void       fx_bus_set_clips_loaded(bool loaded);

const char *fx_group_name(fx_group_t g);
const char *fx_bus_label(uint8_t bus);

#define FX_GROUP_FIXED_SYNTHS_MAX 8
uint8_t    fx_group_fixed_synths(fx_group_t g, uint8_t synths[FX_GROUP_FIXED_SYNTHS_MAX]);

#ifdef __cplusplus
}
#endif

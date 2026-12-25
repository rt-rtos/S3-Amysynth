#pragma once

#include <stdint.h>
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#if CONFIG_SEQ_PATCH_SHOW_NAMES

const char *patch_name_for(uint16_t patch);

const char *pcm_preset_name_for(uint16_t preset);

#else

static inline const char *patch_name_for(uint16_t patch)
{
    (void)patch;
    return (const char *)0;
}

static inline const char *pcm_preset_name_for(uint16_t preset)
{
    (void)preset;
    return (const char *)0;
}

#endif

#ifdef __cplusplus
}
#endif

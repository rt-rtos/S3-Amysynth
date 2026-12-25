#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

uint8_t wavetable_bank_count(void);

void wavetable_bank_init(void);

int16_t *wavetable_bank_allocate_permanent_preset(uint16_t preset, uint32_t samples);

uint16_t wavetable_bank_preset_for_patch(uint16_t patch);

const char *wavetable_bank_patch_name(uint16_t patch);

/* Never between amy_grab_lock() and amy_release_lock(): these take AMY's render lock, which rendering takes first. */
void wavetable_bank_antialias_ladder_acquire(uint16_t preset);
void wavetable_bank_service(void);

void wavetable_bank_antialias_ladder_release(uint16_t preset);

#ifdef __cplusplus
}
#endif

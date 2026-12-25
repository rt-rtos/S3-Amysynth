#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SAMPLE_REC_IDLE = 0,
    SAMPLE_REC_ARMED,
    SAMPLE_REC_RECORDING,
    SAMPLE_REC_READY,
} sample_rec_state_t;

void sample_rec_init(void);

bool sample_rec_arm(uint8_t drum_layer_idx, uint8_t track);
bool sample_rec_start(void);
bool sample_rec_assign(void);
void sample_rec_cancel(void);

sample_rec_state_t sample_rec_get_state(void);
uint8_t sample_rec_get_progress_pct(void);

void sample_rec_after_amy_update(const int16_t *synth_output_stereo, uint16_t frames);

#ifdef __cplusplus
}
#endif

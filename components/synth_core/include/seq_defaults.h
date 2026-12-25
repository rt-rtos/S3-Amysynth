#pragma once

#include "seq_model.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

static inline seq_env_t seq_default_melodic_eg0(void)
{
    return (seq_env_t) {
        .eg_type     = CONFIG_SEQ_MELODIC_ENV_EG0_TYPE,
        .attack_ms   = CONFIG_SEQ_MELODIC_ENV_ATTACK_MS,
        .decay_ms    = CONFIG_SEQ_MELODIC_ENV_DECAY_MS,
        .sustain_pct = CONFIG_SEQ_MELODIC_ENV_SUSTAIN_PCT,
        .release_ms  = CONFIG_SEQ_MELODIC_ENV_RELEASE_MS,
    };
}

static inline seq_env_t seq_default_melodic_eg1(void)
{
    return (seq_env_t) {
        .eg_type     = SEQ_ENV_TYPE_NORMAL,
        .attack_ms   = 15,
        .decay_ms    = 450,
        .sustain_pct = 25,
        .release_ms  = 400,
    };
}

static inline seq_dist_t seq_default_dist(void)
{
    return (seq_dist_t) {
        .stages = SEQ_DIST_STAGES_NONE,
        .drive  = 2,
        .bits   = 8,
        .rate   = 8,
        .mix    = 100,
    };
}

#ifdef __cplusplus
}
#endif

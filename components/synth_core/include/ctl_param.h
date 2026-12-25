#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "mixer.h"
#include "seq_model.h"
#include "param_range.h"

typedef enum {
    CTL_CUTOFF = 0,
    CTL_Q,
    CTL_FILTER_TYPE_ORDER_INDEX,
    CTL_FILTER_ON,
    CTL_EG1_CUTOFF_DEPTH,
    CTL_KEY_TRACK,
    CTL_EG0_ATTACK, CTL_EG0_DECAY, CTL_EG0_SUSTAIN, CTL_EG0_RELEASE,
    CTL_EG1_ATTACK, CTL_EG1_DECAY, CTL_EG1_SUSTAIN, CTL_EG1_RELEASE,
    CTL_COUNT
} ctl_param_id_t;

#define CTL_FILTER_TYPE_ORDER_COUNT 6
extern const uint8_t CTL_FILTER_TYPE_ORDER[CTL_FILTER_TYPE_ORDER_COUNT];

#define CTL_PARAM_TEXT_SIZE 5

typedef struct {
    seq_filter_t filter;
    seq_env_t    eg0, eg1;
    bool         has_filter, has_eg0, has_eg1;
} ctl_snapshot_t;

bool        ctl_param_has(mix_src_t src, ctl_param_id_t param);
bool        ctl_param_get(mix_src_t src, ctl_param_id_t param, float *value);
bool        ctl_param_set(mix_src_t src, ctl_param_id_t param, float value);
bool        ctl_param_set_norm(mix_src_t src, ctl_param_id_t param, float norm);
bool        ctl_param_step(mix_src_t src, ctl_param_id_t param, int detents, bool fine);
void        ctl_param_text(mix_src_t src, ctl_param_id_t param, char text[CTL_PARAM_TEXT_SIZE]);
const char *ctl_param_label(ctl_param_id_t param);
const param_range_t *ctl_param_range(ctl_param_id_t param);

void ctl_param_snapshot(mix_src_t src, ctl_snapshot_t *snapshot);
void ctl_param_restore(mix_src_t src, const ctl_snapshot_t *snapshot);

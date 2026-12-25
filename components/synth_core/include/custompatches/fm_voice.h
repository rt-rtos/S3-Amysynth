#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "custompatches/fm_graph.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FM_CONTROL_OSC     0
#define FM_OSCS_PER_VOICE  (1 + FM_NUM_OPS)

enum { FM_OP6, FM_OP5, FM_OP4, FM_OP3, FM_OP2, FM_OP1 };

#define FM_ALGO_OF_PRESETS  0
#define FM_ALGO_FIRST       1
#define FM_ALGO_CUSTOM      0xFF

enum { FM_EG_ATTACK, FM_EG_DECAY_1, FM_EG_DECAY_2, FM_EG_RELEASE, FM_EG_STAGES };

#define FM_EG_RATE_MAX             99
#define FM_EG_LEVEL_MAX            99
#define FM_EG_LEVELS_PER_DOUBLING  8.0f

typedef struct {
    uint8_t rate[FM_EG_STAGES];
    uint8_t level[FM_EG_STAGES];
    uint8_t eg_type;
} fm_op_env_t;

void fm_voice_env_times_ms(const fm_op_env_t *env, uint32_t stage_ms[FM_EG_STAGES]);

float fm_eg_level_to_amp(uint8_t level);

typedef struct {
    uint8_t     algorithm;
    uint8_t     fb_op;
    uint8_t     op_targets[FM_NUM_OPS];
    float       op_ratio[FM_NUM_OPS];
    float       op_fixed_hz[FM_NUM_OPS];
    float       op_level[FM_NUM_OPS];
    fm_op_env_t op_env[FM_NUM_OPS];
    float       feedback;
    uint8_t     op_fixed_mask;
    uint8_t     op_mute_mask;
} fm_voice_t;

extern fm_voice_t fm_custom_voice;

static inline bool fm_voice_op_is_fixed(const fm_voice_t *voice, uint8_t op)
{
    return (voice->op_fixed_mask & fm_op_bit(op)) != 0;
}

void fm_voice_default(fm_voice_t *voice);

void fm_voice_configure_track(uint8_t synth_id, uint16_t num_voices,
                              const fm_voice_t *voice);

typedef enum {
    FM_PUSH_FIRST_OP,
    FM_PUSH_FIRST_OP_UNSETTING_RATIO = FM_PUSH_FIRST_OP + FM_NUM_OPS,
    FM_PUSH_ROUTING = FM_PUSH_FIRST_OP_UNSETTING_RATIO + FM_NUM_OPS,
    FM_PUSH_ALL_WITHOUT_UNSETTING_RATIOS,
} fm_push_scope_t;

#define FM_PUSH_OP(op)                  ((fm_push_scope_t)(FM_PUSH_FIRST_OP + (op)))
#define FM_PUSH_OP_UNSETTING_RATIO(op)  ((fm_push_scope_t)(FM_PUSH_FIRST_OP_UNSETTING_RATIO + (op)))

void fm_voice_push(uint8_t synth_id, const fm_voice_t *voice, fm_push_scope_t scope);

void fm_voice_graph(const fm_voice_t *voice, fm_graph_view_t *out);

typedef enum { FM_ROUTE_OK, FM_ROUTE_INVALID, FM_ROUTE_LOOP, FM_ROUTE_NO_BUS } fm_route_result_t;

fm_route_result_t fm_voice_set_op_targets(fm_voice_t *voice, uint8_t op, uint8_t targets);

bool fm_voice_set_fb_op(fm_voice_t *voice, uint8_t fb_op);

uint8_t fm_voice_step_algorithm(fm_voice_t *voice, int dir);

#define FM_A4_HZ  440.0f

typedef enum {
    FM_FIELD_FREQ_COARSE,
    FM_FIELD_FREQ_FINE,
    FM_FIELD_LEVEL,
    FM_FIELD_EG_R1, FM_FIELD_EG_R2, FM_FIELD_EG_R3, FM_FIELD_EG_R4,
    FM_FIELD_EG_L1, FM_FIELD_EG_L2, FM_FIELD_EG_L3, FM_FIELD_EG_L4,
    FM_FIELD_FEEDBACK,
    FM_FIELD_COUNT
} fm_field_t;

void fm_voice_step(fm_voice_t *voice, uint8_t op, fm_field_t field, int steps);

bool fm_voice_toggle_fixed(fm_voice_t *voice, uint8_t op);

void fm_voice_sanitize(fm_voice_t *voice);

#ifdef __cplusplus
}
#endif

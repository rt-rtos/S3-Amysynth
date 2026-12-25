#pragma once
#include "u8g2.h"
#include "voice_config.h"
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FGRAPH_CUTOFF_HZ_MIN  20.0f
#define FGRAPH_CUTOFF_HZ_MAX  VOICE_CUTOFF_MAX_HZ
#define FGRAPH_CUTOFF_OCTAVES log2f(FGRAPH_CUTOFF_HZ_MAX / FGRAPH_CUTOFF_HZ_MIN)
#define FGRAPH_RES_MIN        VOICE_FILTER_Q_MIN
#define FGRAPH_RES_MAX        VOICE_FILTER_Q_MAX

enum {
    FGRAPH_FLD_CUTOFF = 0,
    FGRAPH_FLD_RESONANCE,
    FGRAPH_FLD_KS_FEEDBACK,
    FGRAPH_FLD_KS_DUTY,
    FGRAPH_FLD_TYPE,
    FGRAPH_FLD_ENABLE,
    FGRAPH_FLD_COUNT,
};

typedef struct {
    uint8_t filter_type;
    float   cutoff_norm;
    float   resonance_norm;
    bool    show_ks_fields;
    float   ks_feedback_norm;
    float   ks_duty;
    uint8_t cursor;
    bool    editing;
    bool    enabled;
    bool    show_toggles;
    char    label[16];
} filter_graph_t;

void filter_graph_draw(u8g2_t *u8g2, const filter_graph_t *fg);

#ifdef __cplusplus
}
#endif

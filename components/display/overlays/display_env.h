#pragma once
#include "u8g2.h"
#include "graph_popup.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ENV_TOPBAR_H 16

typedef struct {
    char        label[24];
    char        point_readout[24];
    char        right_readout[16];
    bool        right_readout_inverted;
    char        sub_label[8];
    const char *curve_type_code;
} env_view_t;

void env_view_draw(u8g2_t *u8g2, const env_view_t *v, const gpopup_t *plot);

#ifdef __cplusplus
}
#endif

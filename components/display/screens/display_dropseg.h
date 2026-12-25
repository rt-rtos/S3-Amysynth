#pragma once

#include "u8g2.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    DS_FIELD_PITCH = 0,
    DS_FIELD_VEL   = 1,
    DS_FIELD_COUNT,
} dropseg_field_t;

typedef struct {
    uint8_t col;
    uint8_t row;
    uint8_t field;
    uint8_t editing;
    int8_t  pitch_ofs;
    int8_t  vel_adj;
} dropseg_view_t;
_Static_assert(_Alignof(dropseg_view_t) == 1, "hashed byte for byte, so no padding");

void display_dropseg_draw_frame(u8g2_t *u8g2, const dropseg_view_t *view);

#ifdef __cplusplus
}
#endif

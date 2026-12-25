#pragma once

#include "u8g2.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DRONE_LABEL_LEN      12
#define DRONE_VALUE_LEN      12

typedef struct {
    char    label[DRONE_LABEL_LEN];
    char    value[DRONE_VALUE_LEN];
    bool    has_step_mask;
    uint8_t step_mask;
} drone_row_view_t;

typedef struct {
    const drone_row_view_t *rows;
    uint8_t     count;
    uint8_t     cursor;
    bool        editing;
    bool        patch_select;
    const char *patch_name;
} drone_view_t;

void display_drone_draw_frame(u8g2_t *u8g2, const drone_view_t *view);

#ifdef __cplusplus
}
#endif

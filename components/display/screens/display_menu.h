#pragma once

#include "u8g2.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MENU_LABEL_LEN    18
#define MENU_VALUE_LEN    14

typedef struct {
    char label[MENU_LABEL_LEN];
    char value[MENU_VALUE_LEN];
} menu_item_view_t;

typedef struct {
    const menu_item_view_t *items;
    uint8_t count;
    uint8_t cursor;
    bool    editing;
} menu_view_t;

void display_menu_draw_frame_titled(u8g2_t *u8g2, const char *title,
                                    const menu_view_t *view);

#ifdef __cplusplus
}
#endif

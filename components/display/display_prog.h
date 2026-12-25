#pragma once

#include "u8g2.h"
#include "chord_types.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROG_VIEW_MAX_ENTRIES 8

enum { PROG_CURSOR_ENABLE = 0, PROG_CURSOR_FIRST_ENTRY = 1 };

typedef enum {
    PROG_EDIT_ROOT,
    PROG_EDIT_CHORD_TYPE,
    PROG_EDIT_DURATION,
} prog_edit_field_t;

typedef struct {
    uint8_t      root;
    chord_type_t chord_type;
    uint8_t      duration_bars;
} prog_entry_view_t;

typedef struct {
    bool               enabled;
    bool               apply_at_bar;
    prog_entry_view_t  entries[PROG_VIEW_MAX_ENTRIES];
    uint8_t            count;
    uint8_t            current_entry;
    uint8_t            cursor;
    bool               editing;
    uint8_t            edit_field;
    uint32_t           bars_in_current;
} prog_view_t;

void display_prog_draw_frame(u8g2_t *u8g2, const prog_view_t *view);

#ifdef __cplusplus
}
#endif

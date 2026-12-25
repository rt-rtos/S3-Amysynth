#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DISPLAY_TILE_BYTES 8

#define DISPLAY_FLUSH_MAX_COLUMNS      16
#define DISPLAY_FLUSH_MERGED_GAP_TILES 1

#define DISPLAY_FLUSH_MIN_RUN_PITCH (1 + DISPLAY_FLUSH_MERGED_GAP_TILES + 1)
#define DISPLAY_FLUSH_MAX_RUNS \
    ((DISPLAY_FLUSH_MAX_COLUMNS + DISPLAY_FLUSH_MIN_RUN_PITCH - 1) / DISPLAY_FLUSH_MIN_RUN_PITCH)

typedef struct {
    uint8_t first_column;
    uint8_t columns;
} display_tile_run_t;

uint8_t display_flush_find_changed_runs(const uint8_t *tile_row, const uint8_t *shadow_tile_row,
                                        uint8_t columns,
                                        display_tile_run_t runs[DISPLAY_FLUSH_MAX_RUNS]);

#ifdef __cplusplus
}
#endif

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "priv_display_flush.h"

static bool tile_changed(const uint8_t *tile_row, const uint8_t *shadow_tile_row, uint8_t column)
{
    const size_t offset = column * DISPLAY_TILE_BYTES;
    return memcmp(tile_row + offset, shadow_tile_row + offset, DISPLAY_TILE_BYTES) != 0;
}

static bool run_reaches(const display_tile_run_t *run, uint8_t column)
{
    const int unchanged_tiles_between = column - (run->first_column + run->columns);
    return unchanged_tiles_between <= DISPLAY_FLUSH_MERGED_GAP_TILES;
}

uint8_t display_flush_find_changed_runs(const uint8_t *tile_row, const uint8_t *shadow_tile_row,
                                        uint8_t columns,
                                        display_tile_run_t runs[DISPLAY_FLUSH_MAX_RUNS])
{
    uint8_t run_count = 0;
    for (uint8_t column = 0; column < columns; column++) {
        if (!tile_changed(tile_row, shadow_tile_row, column)) continue;

        display_tile_run_t *last_run = run_count > 0 ? &runs[run_count - 1] : NULL;
        if (last_run != NULL && run_reaches(last_run, column)) {
            last_run->columns = (uint8_t)(column - last_run->first_column + 1);
        } else {
            runs[run_count++] = (display_tile_run_t){ .first_column = column, .columns = 1 };
        }
    }
    return run_count;
}

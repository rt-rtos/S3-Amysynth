#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "display_flush.h"
#include "priv_display_flush.h"

static const char *TAG = "display_flush";

#define SHADOW_TILE_ROWS 8
#define SHADOW_BYTES     (DISPLAY_FLUSH_MAX_COLUMNS * SHADOW_TILE_ROWS * DISPLAY_TILE_BYTES)

static uint8_t *s_panel_shadow;
static bool s_shadow_matches_panel;

void display_flush_init(void)
{
    if (s_panel_shadow != NULL) return;
    s_panel_shadow = heap_caps_malloc(SHADOW_BYTES, MALLOC_CAP_SPIRAM);
    if (s_panel_shadow == NULL) {
        ESP_LOGW(TAG, "no shadow buffer; flushing full frames");
    }
    s_shadow_matches_panel = false;
}

static void send_changed_tiles(u8g2_t *u8g2, const uint8_t *frame, uint8_t columns, uint8_t rows)
{
    const size_t row_bytes = columns * DISPLAY_TILE_BYTES;
    display_tile_run_t runs[DISPLAY_FLUSH_MAX_RUNS];

    for (uint8_t row = 0; row < rows; row++) {
        const size_t row_offset = row * row_bytes;
        const uint8_t run_count = display_flush_find_changed_runs(
            frame + row_offset, s_panel_shadow + row_offset, columns, runs);
        for (uint8_t i = 0; i < run_count; i++) {
            u8g2_UpdateDisplayArea(u8g2, runs[i].first_column, row, runs[i].columns, 1);
        }
    }
}

void display_flush(u8g2_t *u8g2)
{
    const uint8_t columns = u8g2_GetBufferTileWidth(u8g2);
    const uint8_t rows = u8g2_GetBufferTileHeight(u8g2);
    const uint8_t *frame = u8g2_GetBufferPtr(u8g2);
    const size_t frame_bytes = (size_t)rows * columns * DISPLAY_TILE_BYTES;

    const bool frame_fits_shadow = s_panel_shadow != NULL
                                && columns <= DISPLAY_FLUSH_MAX_COLUMNS
                                && frame_bytes <= SHADOW_BYTES;
    const bool changes_suffice = frame_fits_shadow && s_shadow_matches_panel;

    /* Set before sending: a failed transfer calls display_flush_invalidate() from inside the send. */
    s_shadow_matches_panel = frame_fits_shadow;
    if (changes_suffice) {
        send_changed_tiles(u8g2, frame, columns, rows);
    } else {
        u8g2_SendBuffer(u8g2);
    }

    if (s_shadow_matches_panel) {
        memcpy(s_panel_shadow, frame, frame_bytes);
    }
}

void display_flush_invalidate(void)
{
    s_shadow_matches_panel = false;
}

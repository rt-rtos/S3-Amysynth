#pragma once

#include "u8g2.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Small drawing primitives shared by renderers. Draw color as set by the
 * caller; render path, display task. */

/* Box outline with every other pixel lit, starting at each edge's first pixel:
 * the "invalid / unavailable" mark (a refused link target, a dropped hit). */
void display_draw_frame_dotted(u8g2_t *u8g2, uint8_t x, uint8_t y, uint8_t w, uint8_t h);

#ifdef __cplusplus
}
#endif

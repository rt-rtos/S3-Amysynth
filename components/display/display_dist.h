#pragma once
#include "u8g2.h"
#include "display_seq.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    DIST_FLD_TYPE = 0,
    DIST_FLD_DRIVE,
    DIST_FLD_BITS,
    DIST_FLD_RATE,
    DIST_FLD_MIX,
    DIST_FLD_COUNT,
};

#define DIST_DRIVE_MIN   1u
#define DIST_DRIVE_MAX  16u
#define DIST_BITS_MIN    1u
#define DIST_BITS_MAX   24u
#define DIST_RATE_MIN    1u
#define DIST_RATE_MAX   64u
#define DIST_MIX_STEP    5u

typedef struct {
    seq_dist_t  dist;
    uint8_t     cursor;
    bool        editing;
    uint8_t     layer_idx;
    uint8_t     track_idx;
    char        settings_source_badge[4];
    const char *voice_label;
} dist_view_t;

void dist_view_draw(u8g2_t *u8g2, const dist_view_t *v);

#ifdef __cplusplus
}
#endif

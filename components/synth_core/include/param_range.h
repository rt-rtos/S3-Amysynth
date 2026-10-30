#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* A parameter's range for absolute sources (a 0..1 norm from a MIDI CC or a
 * pot) and for the detent steppers' value <-> norm conversions. Pure, any
 * task; from_norm clamps norm to 0..1, to_norm clamps value to the range.
 * PARAM_LOG: geometric over min..max (min > 0; a min of 0 is lifted to
 * PARAM_LOG_FLOOR for the mapping and returned as 0 at norm 0). */
typedef enum { PARAM_LIN = 0, PARAM_LOG = 1 } param_curve_t;
typedef struct { float min, max; param_curve_t curve; } param_range_t;
#define PARAM_LOG_FLOOR 1.0f
float param_range_from_norm(const param_range_t *r, float norm);
float param_range_to_norm(const param_range_t *r, float value);

#ifdef __cplusplus
}
#endif

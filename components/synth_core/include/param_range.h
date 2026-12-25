#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define PARAM_LOG_START_FOR_ZERO_MIN 1.0f

typedef enum { PARAM_LIN = 0, PARAM_LOG = 1 } param_curve_t;
typedef struct { float min, max; param_curve_t curve; } param_range_t;

float param_range_from_norm(const param_range_t *range, float norm);
float param_range_to_norm(const param_range_t *range, float value);

#ifdef __cplusplus
}
#endif

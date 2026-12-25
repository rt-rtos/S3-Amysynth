#include "param_range.h"

#include <math.h>
#include <stdbool.h>

static float clamp_f(float x, float lo, float hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

static float log_curve_start(const param_range_t *range)
{
    return (range->min > 0.0f) ? range->min : PARAM_LOG_START_FOR_ZERO_MIN;
}

float param_range_from_norm(const param_range_t *range, float norm)
{
    norm = clamp_f(norm, 0.0f, 1.0f);
    if (range->curve == PARAM_LOG) {
        bool at_zero_min = range->min == 0.0f && norm == 0.0f;
        if (at_zero_min) return 0.0f;
        float start = log_curve_start(range);
        return start * powf(range->max / start, norm);
    }
    return range->min + norm * (range->max - range->min);
}

float param_range_to_norm(const param_range_t *range, float value)
{
    value = clamp_f(value, range->min, range->max);
    if (range->curve == PARAM_LOG) {
        float start = log_curve_start(range);
        if (value <= start || range->max <= start) return 0.0f;
        return log2f(value / start) / log2f(range->max / start);
    }
    if (range->max == range->min) return 0.0f;
    return (value - range->min) / (range->max - range->min);
}

#include "param_range.h"

#include <math.h>

static float clamp_f(float x, float lo, float hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

float param_range_from_norm(const param_range_t *r, float norm)
{
    norm = clamp_f(norm, 0.0f, 1.0f);
    if (r->curve == PARAM_LOG) {
        if (r->min == 0.0f && norm == 0.0f) return 0.0f;  /* keeps 0 reachable */
        float lo = (r->min > 0.0f) ? r->min : PARAM_LOG_FLOOR;
        return lo * powf(r->max / lo, norm);
    }
    return r->min + norm * (r->max - r->min);
}

float param_range_to_norm(const param_range_t *r, float value)
{
    value = clamp_f(value, r->min, r->max);
    if (r->curve == PARAM_LOG) {
        float lo = (r->min > 0.0f) ? r->min : PARAM_LOG_FLOOR;
        if (value <= lo || r->max <= lo) return 0.0f;
        return log2f(value / lo) / log2f(r->max / lo);
    }
    if (r->max == r->min) return 0.0f;
    return (value - r->min) / (r->max - r->min);
}

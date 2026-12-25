#include "synth_ui/eg_shape.h"
#include "amy.h"
#include <math.h>

#define AMY_ENVELOPE_TYPE_MASK 3u
#define AMY_BREAKPOINT_EPS     0.0002f
#define AMY_EXP_RATE           (-4.328085f)
#define DX7_LEVEL_AT_UNITY     12.375f
#define DX7_ATTACK_MIN_LEVEL   4.25f
#define DX7_ATTACK_LEVEL_RANGE 9.375f
#define DX7_ATTACK_MIN_SPAN    1e-6f

static float false_exponential(float start, float end, float progress)
{
    float overshoot = 1.0f / (1.0f - exp2f(AMY_EXP_RATE));
    float level     = start + (end - start) * overshoot * (1.0f - exp2f(AMY_EXP_RATE * progress));
    return (level < 0.0f) ? 0.0f : level;
}

static float true_exponential(float start, float end, float progress)
{
    float log2_start = log2f(start);
    float log2_end   = log2f(end);
    return exp2f(log2_start + (log2_end - log2_start) * progress);
}

static float dx7_attack_distance_to_top(float amp)
{
    float dx7_level   = log2f(amp) + DX7_LEVEL_AT_UNITY;
    float above_floor = (dx7_level > DX7_ATTACK_MIN_LEVEL) ? (dx7_level - DX7_ATTACK_MIN_LEVEL)
                                                           : 0.0f;
    return 1.0f - above_floor / DX7_ATTACK_LEVEL_RANGE;
}

static float dx7_attack(float start, float end, float progress)
{
    float log2_start_distance = log2f(dx7_attack_distance_to_top(start));
    float log2_end_distance   = log2f(dx7_attack_distance_to_top(end));
    float log2_span           = log2_start_distance - log2_end_distance;
    if (log2_span > DX7_ATTACK_MIN_SPAN) {
        /* The distance to the top goes geometrically from its start to its end: d_start^(1-p) * d_end^p. */
        float time_constant  = 1.0f / log2_span;
        float start_time     = -time_constant * log2_start_distance;
        float curve_position = 1.0f - exp2f(-(start_time + progress) / time_constant);
        float dx7_level      = DX7_ATTACK_MIN_LEVEL + DX7_ATTACK_LEVEL_RANGE * curve_position;
        return exp2f(dx7_level - DX7_LEVEL_AT_UNITY);
    }
    return true_exponential(start, end, progress);
}

float eg_shape_eval(uint8_t eg_type, float start_level, float end_level, float progress)
{
    float audible_start = (start_level > AMY_BREAKPOINT_EPS) ? start_level : AMY_BREAKPOINT_EPS;
    float audible_end   = (end_level > AMY_BREAKPOINT_EPS) ? end_level : AMY_BREAKPOINT_EPS;

    switch (eg_type & AMY_ENVELOPE_TYPE_MASK) {
    case ENVELOPE_LINEAR:
        return start_level + (end_level - start_level) * progress;
    case ENVELOPE_DX7:
        if (audible_end > audible_start) return dx7_attack(audible_start, audible_end, progress);
        return true_exponential(audible_start, audible_end, progress);
    case ENVELOPE_TRUE_EXPONENTIAL:
        return true_exponential(audible_start, audible_end, progress);
    case ENVELOPE_NORMAL:
    default:
        return false_exponential(start_level, end_level, progress);
    }
}

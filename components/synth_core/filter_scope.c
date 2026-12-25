#include "filter_scope.h"

#if CONFIG_FILTER_SCOPE

#include <stdatomic.h>

#include "amy.h"

static struct {
    atomic_bool armed;
    uint16_t    oscs[FILTER_SCOPE_MAX_OSCS];
    uint8_t     osc_count;

    atomic_uint_least32_t requested_window;
    uint32_t    accumulating_window;

    float       min_cutoff_logfreq, max_cutoff_logfreq;
    atomic_bool cutoff_range_valid;
} s_scope;

static void start_new_window(void)
{
    atomic_fetch_add_explicit(&s_scope.requested_window, 1, memory_order_relaxed);
}

void filter_scope_disarm(void)
{
    atomic_store_explicit(&s_scope.armed, false, memory_order_release);
}

void filter_scope_arm(const uint16_t *oscs, uint8_t count)
{
    filter_scope_disarm();

    if (oscs == NULL) {
        count = 0;
    }
    if (count > FILTER_SCOPE_MAX_OSCS) {
        count = FILTER_SCOPE_MAX_OSCS;
    }

    for (uint8_t i = 0; i < count; i++) {
        s_scope.oscs[i] = oscs[i];
    }
    s_scope.osc_count = count;

    atomic_store_explicit(&s_scope.cutoff_range_valid, false, memory_order_relaxed);
    start_new_window();

    if (count > 0) {
        atomic_store_explicit(&s_scope.armed, true, memory_order_release);
    }
}

void filter_scope_measure_after_amy_update(void)
{
    if (!atomic_load_explicit(&s_scope.armed, memory_order_acquire)) {
        return;
    }
    if (synth == NULL || msynth == NULL) {
        return;
    }

    uint32_t window = atomic_load_explicit(&s_scope.requested_window, memory_order_relaxed);
    bool  cutoff_range_valid;
    float lo, hi;
    if (window != s_scope.accumulating_window) {
        s_scope.accumulating_window = window;
        cutoff_range_valid = false;
        lo = hi = 0.0f;
    } else {
        cutoff_range_valid = atomic_load_explicit(&s_scope.cutoff_range_valid, memory_order_relaxed);
        lo = s_scope.min_cutoff_logfreq;
        hi = s_scope.max_cutoff_logfreq;
    }

    uint8_t osc_count = s_scope.osc_count;
    if (osc_count > FILTER_SCOPE_MAX_OSCS) {
        osc_count = FILTER_SCOPE_MAX_OSCS;
    }
    const uint16_t amy_osc_count = AMY_OSCS;

    for (uint8_t i = 0; i < osc_count; i++) {
        const uint16_t osc = s_scope.oscs[i];
        if (osc >= amy_osc_count) {
            continue;
        }
        const struct synthinfo *osc_state = synth[osc];
        const struct mod_synthinfo *modulated = msynth[osc];
        if (osc_state == NULL || modulated == NULL) {
            continue;
        }
        if (osc_state->status != SYNTH_AUDIBLE || osc_state->filter_type == FILTER_NONE) {
            continue;
        }

        const float cutoff = modulated->filter_logfreq;
        if (!cutoff_range_valid) {
            lo = hi = cutoff;
            cutoff_range_valid = true;
        } else if (cutoff < lo) {
            lo = cutoff;
        } else if (cutoff > hi) {
            hi = cutoff;
        }
    }

    s_scope.min_cutoff_logfreq = lo;
    s_scope.max_cutoff_logfreq = hi;
    atomic_store_explicit(&s_scope.cutoff_range_valid, cutoff_range_valid, memory_order_release);
}

bool filter_scope_take_cutoff_range(float *min_cutoff_logfreq, float *max_cutoff_logfreq)
{
    if (!atomic_load_explicit(&s_scope.armed, memory_order_relaxed)) {
        return false;
    }

    const bool cutoff_range_valid = atomic_load_explicit(&s_scope.cutoff_range_valid, memory_order_acquire);
    const float lo = s_scope.min_cutoff_logfreq;
    const float hi = s_scope.max_cutoff_logfreq;
    start_new_window();

    if (!cutoff_range_valid) {
        return false;
    }
    if (min_cutoff_logfreq != NULL) {
        *min_cutoff_logfreq = lo;
    }
    if (max_cutoff_logfreq != NULL) {
        *max_cutoff_logfreq = hi;
    }
    return true;
}

#endif

#include "bus_dyn_internal.h"
#include "amy_fx.h"

#define TWO_PI                      6.283185307179586
#define LOG2_S823(x)                ((log2_s823_t)__builtin_floor(__builtin_log2(x) * S823_ONE + 0.5))
#define LOG2_RADIANS_PER_SAMPLE(hz) LOG2_S823(TWO_PI * (hz) / AMY_SAMPLE_RATE)
#define LOG2_TO_X10DB_Q16           ((int32_t)(200 / LOG2_10 * (1 << 16) + 0.5))

#define KEY_FILTER_STEPS            (DYN_COMP_SIDECHAIN_FILTER_MAX - 1)
#define KEY_LOWPASS_FIRST_HZ        20000.0
#define KEY_LOWPASS_LAST_HZ         60.0
#define KEY_HIGHPASS_FIRST_HZ       20.0
#define KEY_HIGHPASS_LAST_HZ        2000.0

typedef enum { KEY_LOWPASS = -1, KEY_UNFILTERED = 0, KEY_HIGHPASS = 1 } key_filter_t;

typedef struct {
    int32_t settings[BUS_DYN_COMP_FIELD_COUNT];
    bool    settings_loaded;
    bool    on;
    uint8_t key_bus;
    int8_t  key_filter;
    q30_t   key_filter_coef;
    log2_s823_t threshold;
    log2_s823_t half_knee;
    s823_t  inverse_double_knee;
    s823_t  gain_per_over;
    log2_s823_t makeup;
    s823_t  wet;
    SAMPLE  key_filter_state;
    s823_t  key_peak[DYN_SUBBLOCKS];
    dyn_env_t env;
    s823_t  gain;
} compressor_t;

static compressor_t s_compressors[FX_BUS_COUNT] = { [0 ... FX_BUS_COUNT - 1] = { .gain = DYN_UNITY_GAIN } };

static _Atomic int32_t s_gain_reduction_x10db[FX_BUS_COUNT];

static void publish_gain_reduction(uint8_t bus, int32_t x10db)
{
    atomic_store_explicit(&s_gain_reduction_x10db[bus], x10db, memory_order_relaxed);
}

static bool reload_settings(compressor_t *c, uint8_t bus)
{
    bool changed = !c->settings_loaded;
    for (int f = 0; f < BUS_DYN_COMP_FIELD_COUNT; f++)
        changed |= dyn_reload_if_changed(&c->settings[f], &g_dyn_ui_to_render.comp[bus][f]);
    if (!changed) return false;
    c->settings_loaded = true;
    return true;
}

static void restart_on_switch(compressor_t *c, uint8_t bus, bool on, int8_t key_filter)
{
    if (on != c->on || key_filter != c->key_filter) c->key_filter_state = 0;
    if (on != c->on) {
        c->env.gain_log2 = 0;
        c->env.hold_subblocks_left = 0;
        publish_gain_reduction(bus, 0);
    }
    c->on = on;
    c->key_filter = key_filter;
}

static void derive_gain_curve(compressor_t *c, const int32_t *settings)
{
    c->threshold = settings[BUS_DYN_COMP_THR_DB] * DB_TO_LOG2_S823;
    log2_s823_t knee = settings[BUS_DYN_COMP_KNEE_DB] * DB_TO_LOG2_S823;
    c->half_knee = knee / 2;
    c->inverse_double_knee =
        knee > 0 ? (s823_t)(((int64_t)S823_ONE << S823_FRAC_BITS) / (2 * (int64_t)knee)) : 0;
    int32_t ratio_x10 =
        settings[BUS_DYN_COMP_RATIO_X10] < DYN_RATIO_ONE_X10 ? DYN_RATIO_ONE_X10
                                                             : settings[BUS_DYN_COMP_RATIO_X10];
    c->gain_per_over = ratio_x10 >= BUS_DYN_COMP_RATIO_INF_X10
        ? -S823_ONE : (s823_t)(((int64_t)DYN_RATIO_ONE_X10 << S823_FRAC_BITS) / ratio_x10) - S823_ONE;
}

static log2_s823_t interpolate(log2_s823_t first, log2_s823_t span, int32_t step)
{
    return first + (int32_t)((int64_t)span * step / KEY_FILTER_STEPS);
}

static log2_s823_t key_cutoff(int8_t key_filter, int32_t step)
{
    return key_filter == KEY_LOWPASS
        ? interpolate(LOG2_RADIANS_PER_SAMPLE(KEY_LOWPASS_FIRST_HZ),
                      LOG2_S823(KEY_LOWPASS_LAST_HZ / KEY_LOWPASS_FIRST_HZ), step)
        : interpolate(LOG2_RADIANS_PER_SAMPLE(KEY_HIGHPASS_FIRST_HZ),
                      LOG2_S823(KEY_HIGHPASS_LAST_HZ / KEY_HIGHPASS_FIRST_HZ), step);
}

static int8_t key_filter_for(int32_t sidechain_filter)
{
    if (sidechain_filter < 0) return KEY_LOWPASS;
    return sidechain_filter > 0 ? KEY_HIGHPASS : KEY_UNFILTERED;
}

static void compressor_refresh(uint8_t bus)
{
    compressor_t *c = &s_compressors[bus];
    dyn_env_reload_settings(&c->env, BUS_DYN_ENV_COMP(bus));
    if (!reload_settings(c, bus)) return;
    const int32_t *settings = c->settings;

    bool on = settings[BUS_DYN_COMP_ON] != 0;
    int8_t key_filter = key_filter_for(settings[BUS_DYN_COMP_SIDECHAIN_FILTER]);
    restart_on_switch(c, bus, on, key_filter);
    int32_t sidechain_src = settings[BUS_DYN_COMP_SIDECHAIN_SRC];
    c->key_bus = sidechain_src == BUS_DYN_COMP_SIDECHAIN_SRC_SELF
        ? bus : (uint8_t)(sidechain_src - BUS_DYN_COMP_SIDECHAIN_SRC_BUS0);
    if (key_filter != KEY_UNFILTERED) {
        int32_t strength = key_filter == KEY_LOWPASS ? -settings[BUS_DYN_COMP_SIDECHAIN_FILTER]
                                                     : settings[BUS_DYN_COMP_SIDECHAIN_FILTER];
        log2_s823_t cutoff = key_cutoff(key_filter, strength - 1);
        c->key_filter_coef = dyn_one_minus_exp_neg_q30((int64_t)exp2_lut(cutoff) << Q30_TO_S823_BITS);
    }
    derive_gain_curve(c, settings);
    c->makeup = settings[BUS_DYN_COMP_MAKEUP_DB] * DB_TO_LOG2_S823;
    c->wet = (s823_t)(((int64_t)settings[BUS_DYN_COMP_MIX_PCT] * S823_ONE) / 100);
}

static log2_s823_t gain_curve(const compressor_t *c, log2_s823_t level)
{
    log2_s823_t over = level - c->threshold;
    if (c->half_knee > 0) {
        log2_s823_t into_knee = over + c->half_knee;
        if (into_knee <= 0) return 0;
        if (over < c->half_knee) {
            log2_s823_t eased_over = mul_s823(mul_s823(into_knee, into_knee), c->inverse_double_knee);
            return mul_s823(eased_over, c->gain_per_over);
        }
    } else if (over <= 0) {
        return 0;
    }
    return mul_s823(over, c->gain_per_over);
}

static s823_t filtered_key_peak(compressor_t *c, const SAMPLE *left, const SAMPLE *right)
{
    return c->key_filter == KEY_UNFILTERED ? dyn_peak(left, right)
         : c->key_filter < KEY_UNFILTERED
             ? dyn_mono_peak_lowpassed(left, right, c->key_filter_coef, &c->key_filter_state)
             : dyn_mono_peak_highpassed(left, right, c->key_filter_coef, &c->key_filter_state);
}

void dyn_comp_measure_keys_before_gains(const dyn_block_t *block)
{
    for (uint8_t b = 0; b < FX_BUS_COUNT; b++) {
        compressor_refresh(b);
        compressor_t *c = &s_compressors[b];
        if (!c->on || b >= block->bus_count) continue;
        bool key_bus_rendered = c->key_bus < block->bus_count;
        if (!key_bus_rendered) {
            for (int k = 0; k < DYN_SUBBLOCKS; k++) c->key_peak[k] = 0;
            continue;
        }
        SAMPLE *key_bus = block->bus[c->key_bus];
        s823_t gain_before_block, gain_step;
        amy_fx_predict_mixdown_gain_ramp(c->key_bus, &gain_before_block, &gain_step);
        for (int k = 0; k < DYN_SUBBLOCKS; k++) {
            s823_t first_frame_gain = gain_before_block + (k * DYN_SUBBLOCK_FRAMES + 1) * gain_step;
            s823_t last_frame_gain = gain_before_block + (k + 1) * DYN_SUBBLOCK_FRAMES * gain_step;
            s823_t highest_gain = first_frame_gain > last_frame_gain ? first_frame_gain : last_frame_gain;
            SAMPLE *left = dyn_subblock_left(key_bus, k);
            s823_t peak = filtered_key_peak(c, left, dyn_right_of(left));
            int64_t mixed_peak = ((int64_t)peak * highest_gain) >> S823_FRAC_BITS;
            c->key_peak[k] = mixed_peak > INT32_MAX ? INT32_MAX : (s823_t)mixed_peak;
        }
    }
}

static s823_t next_gain(compressor_t *c, s823_t key_peak)
{
    dyn_env_step_toward(&c->env, gain_curve(c, log2_lut(key_peak)));
    log2_s823_t gain_log2 = c->env.gain_log2 + c->makeup;
    s823_t wet_gain = gain_log2 ? exp2_lut(gain_log2) : DYN_UNITY_GAIN;
    return DYN_UNITY_GAIN + mul_s823(c->wet, wet_gain - DYN_UNITY_GAIN);
}

static void ramp_to_gain(compressor_t *c, SAMPLE *bus, int subblock, s823_t gain)
{
    if (gain == DYN_UNITY_GAIN && c->gain == DYN_UNITY_GAIN) return;
    SAMPLE *left = dyn_subblock_left(bus, subblock);
    if (c->gain <= DYN_UNITY_GAIN && gain <= DYN_UNITY_GAIN)
        dyn_gain_ramp_attenuating(left, dyn_right_of(left), c->gain, gain);
    else
        dyn_gain_ramp_saturating(left, dyn_right_of(left), c->gain, gain);
    c->gain = gain;
}

static int32_t reduction_in_x10db(log2_s823_t gain)
{
    return shift_right_rounded((int64_t)-gain * LOG2_TO_X10DB_Q16, S823_FRAC_BITS + 16);
}

void dyn_comp_apply(dyn_block_t *block)
{
    for (uint8_t b = 0; b < FX_BUS_COUNT && b < block->bus_count; b++) {
        compressor_t *c = &s_compressors[b];
        SAMPLE *bus = block->bus[b];
        if (!c->on) {
            if (c->gain != DYN_UNITY_GAIN) {
                dyn_gain_ramp_saturating(bus, dyn_right_of(bus), c->gain, DYN_UNITY_GAIN);
                c->gain = DYN_UNITY_GAIN;
            }
            continue;
        }
        for (int k = 0; k < DYN_SUBBLOCKS; k++) ramp_to_gain(c, bus, k, next_gain(c, c->key_peak[k]));
        publish_gain_reduction(b, reduction_in_x10db(c->env.gain_log2));
    }
}

int32_t bus_dyn_comp_gain_reduction_x10db(uint8_t bus)
{
    if (bus >= FX_BUS_COUNT) return 0;
    return atomic_load_explicit(&s_gain_reduction_x10db[bus], memory_order_relaxed);
}

#include "bus_dyn_internal.h"
#include "amy_fx.h"
#include "usb_audio_watchdog.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#define clipping_lookup_table unlinked_copy_of_clipping_lookup_table
#include "clipping_lookup_table.h"
#undef clipping_lookup_table

static const char *TAG = "bus_dyn";

#define SOFT_CLIP_KNEE        ((s823_t)FIRST_NONLIN << 8)
#define X10DB_TO_LOG2_S823    ((log2_s823_t)(LOG2_10 / 200 * S823_ONE + 0.5))
#define LOG2_TO_X10DB_X1000   ((int32_t)(200 / LOG2_10 * 1000 + 0.5))
#define NO_GAIN_LIMIT         DYN_UNITY_GAIN
#define SILENT_SAMPLE         ((SAMPLE)0)
#define LN_2                  0.69314718f
#define SUBBLOCK_MS_OVER_LN_2 ((s823_t)(S823_ONE * (1000.0f * DYN_SUBBLOCK_FRAMES / \
                                        ((float)AMY_SAMPLE_RATE * LN_2)) + 0.5f))

_Static_assert(OUTPUT_WD_CLIPPING_PEAK < FIRST_NONLIN && OUTPUT_WD_CLIPPING_PEAK > FIRST_NONLIN - 100,
               "the clipping warning starts just below AMY's soft clipper");

static SAMPLE *s_buffers;

static _Atomic int32_t s_gain_reduction_x10db;

static int32_t s_settings[BUS_DYN_LIM_FIELD_COUNT];
static bool    s_settings_loaded;
static s823_t  s_ceiling;
static s823_t  s_release_log2_factor;

static bool    s_running;
static bool    s_lookahead_running;
static s823_t  s_block_end_gain = DYN_UNITY_GAIN;
static s823_t  s_carried_gain_limit = NO_GAIN_LIMIT;
static uint32_t s_buses_with_carry;

void dyn_limiter_alloc(void)
{
    if (s_buffers) return;
    s_buffers = heap_caps_malloc(sizeof(dyn_stereo_block_t) + FX_BUS_COUNT * sizeof(dyn_stereo_subblock_t),
                                 MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_buffers) ESP_LOGW(TAG, "limiter scratch alloc failed: limiter unavailable");
}

static SAMPLE *predicted_mix_buffer(void)
{
    return s_buffers;
}

static SAMPLE *lookahead_carry(uint8_t bus)
{
    return s_buffers + DYN_STEREO_BLOCK_SAMPLES + bus * DYN_STEREO_SUBBLOCK_SAMPLES;
}

static void refresh_settings(void)
{
    bool changed = !s_settings_loaded;
    for (int f = 0; f < BUS_DYN_LIM_FIELD_COUNT; f++)
        changed |= dyn_reload_if_changed(&s_settings[f], &g_dyn_ui_to_render.lim[f]);
    if (!changed) return;
    s_settings_loaded = true;
    s823_t ceiling = mul_s823(SOFT_CLIP_KNEE,
                             exp2_lut(s_settings[BUS_DYN_LIM_CEILING_X10DB] * X10DB_TO_LOG2_S823));
    s_ceiling = ceiling < SOFT_CLIP_KNEE ? ceiling : SOFT_CLIP_KNEE - 1;
    int32_t release_time_constant_ms =
        s_settings[BUS_DYN_LIM_RELEASE_MS] > 0 ? s_settings[BUS_DYN_LIM_RELEASE_MS] : 1;
    s_release_log2_factor = exp2_lut(-(SUBBLOCK_MS_OVER_LN_2 / release_time_constant_ms));
}

static s823_t gain_limit_for(s823_t peak)
{
    if (peak <= s_ceiling) return NO_GAIN_LIMIT;
    return (s823_t)(((int64_t)s_ceiling << S823_FRAC_BITS) / peak);
}

static s823_t released_gain(s823_t gain)
{
    if (gain >= DYN_UNITY_GAIN) return DYN_UNITY_GAIN;
    s823_t released = exp2_lut(mul_s823(log2_lut(gain), s_release_log2_factor));
    bool stalled = released <= gain;
    return (stalled || released > DYN_UNITY_GAIN) ? DYN_UNITY_GAIN : released;
}

static inline s823_t min3(s823_t a, s823_t b, s823_t c)
{
    s823_t min_ab = a < b ? a : b;
    return min_ab < c ? min_ab : c;
}

static void publish_gain_reduction(int32_t x10db)
{
    atomic_store_explicit(&s_gain_reduction_x10db, x10db, memory_order_relaxed);
}

static bool predict_mixdown(const dyn_block_t *block, SAMPLE *mix, uint32_t *audible)
{
    bool any = false;
    uint32_t audible_buses = 0;
    for (uint8_t b = 0; b < block->bus_count; b++) {
        s823_t gain_before_block, gain_step;
        amy_fx_predict_mixdown_gain_ramp(b, &gain_before_block, &gain_step);
        if (gain_step == 0) {
            if (gain_before_block == 0) continue;
            if (!any) dyn_mix_set(mix, block->bus[b], gain_before_block);
            else      dyn_mix_add(mix, block->bus[b], gain_before_block);
        } else {
            if (!any) dyn_mix_set_ramped(mix, block->bus[b], gain_before_block, gain_step);
            else      dyn_mix_add_ramped(mix, block->bus[b], gain_before_block, gain_step);
        }
        audible_buses |= 1u << b;
        any = true;
    }
    *audible = audible_buses;
    return any;
}

static inline SAMPLE repeated_over_gap(const SAMPLE *bus, int channel, int frame)
{
    return bus[channel * AMY_BLOCK_SIZE + frame];
}

static void delay_buses(dyn_block_t *block)
{
    for (uint8_t b = 0; b < block->bus_count; b++) {
        SAMPLE *carry = lookahead_carry(b);
        bool has_carry = s_buses_with_carry & (1u << b);
        if (!has_carry) {
            bool bus_already_sounding = !s_lookahead_running;
            for (int c = 0; c < AMY_NCHANS; c++)
                for (int i = 0; i < DYN_SUBBLOCK_FRAMES; i++)
                    carry[c * DYN_SUBBLOCK_FRAMES + i] =
                        bus_already_sounding ? repeated_over_gap(block->bus[b], c, i) : SILENT_SAMPLE;
        }
        dyn_delay_one_subblock(block->bus[b], carry);
    }
    s_buses_with_carry = (1u << block->bus_count) - 1u;
}

static void start_lookahead(s823_t first_subblock_gain_limit)
{
    s_buses_with_carry = 0;
    s_carried_gain_limit = first_subblock_gain_limit;
}

static void delay_gain_limits(const s823_t (*entering)[DYN_SUBBLOCKS], s823_t (*leaving)[DYN_SUBBLOCKS + 1])
{
    (*leaving)[0] = s_carried_gain_limit;
    for (int k = 0; k < DYN_SUBBLOCKS; k++) (*leaving)[k + 1] = (*entering)[k];
    s_carried_gain_limit = (*entering)[DYN_SUBBLOCKS - 1];
}

static void pass_gain_limits_undelayed(const s823_t (*entering)[DYN_SUBBLOCKS],
                                       s823_t (*leaving)[DYN_SUBBLOCKS + 1])
{
    for (int k = 0; k < DYN_SUBBLOCKS; k++) (*leaving)[k] = (*entering)[k];
    (*leaving)[DYN_SUBBLOCKS] = NO_GAIN_LIMIT;
}

static s823_t subblock_peak(SAMPLE *mix, int k)
{
    SAMPLE *left = dyn_subblock_left(mix, k);
    return dyn_peak(left, dyn_right_of(left));
}

static void ramp_subblock(SAMPLE *bus, int subblock, s823_t start_gain, s823_t end_gain)
{
    SAMPLE *left = dyn_subblock_left(bus, subblock);
    dyn_gain_ramp_attenuating(left, dyn_right_of(left), start_gain, end_gain);
}

static int32_t reduction_in_x10db(s823_t gain)
{
    return shift_right_rounded((int64_t)-log2_lut(gain) * LOG2_TO_X10DB_X1000 / 1000, S823_FRAC_BITS);
}

static void stop(void)
{
    if (s_running) {
        s_running = false;
        publish_gain_reduction(0);
    }
}

static void start(void)
{
    s_running = true;
    s_lookahead_running = false;
    s_block_end_gain = DYN_UNITY_GAIN;
}

void dyn_limiter_apply(dyn_block_t *block)
{
    refresh_settings();
    if (!s_settings[BUS_DYN_LIM_ON] || !s_buffers) {
        stop();
        return;
    }
    bool lookahead = s_settings[BUS_DYN_LIM_LOOKAHEAD] != 0;
    if (!s_running) start();

    SAMPLE *mix = predicted_mix_buffer();
    uint32_t audible_buses;
    bool any_audible = predict_mixdown(block, mix, &audible_buses);

    s823_t gain_limit_entering[DYN_SUBBLOCKS], gain_limit_leaving[DYN_SUBBLOCKS + 1];
    for (int k = 0; k < DYN_SUBBLOCKS; k++)
        gain_limit_entering[k] = any_audible ? gain_limit_for(subblock_peak(mix, k)) : NO_GAIN_LIMIT;

    if (lookahead) {
        if (!s_lookahead_running) start_lookahead(gain_limit_entering[0]);
        delay_buses(block);
        delay_gain_limits(&gain_limit_entering, &gain_limit_leaving);
    } else {
        pass_gain_limits_undelayed(&gain_limit_entering, &gain_limit_leaving);
    }
    s_lookahead_running = lookahead;

    /* A boundary is under the limits of both sub-blocks it touches, so the straight ramp between two boundaries
     * is too. Without lookahead boundary_gain[0] predates this block's first limit: that sub-block can pass the
     * ceiling, and AMY's soft clip takes it. */
    s823_t boundary_gain[DYN_SUBBLOCKS + 1];
    boundary_gain[0] = s_block_end_gain;
    s823_t lowest_gain = boundary_gain[0];
    for (int k = 0; k < DYN_SUBBLOCKS; k++) {
        boundary_gain[k + 1] = min3(released_gain(boundary_gain[k]),
                                    gain_limit_leaving[k], gain_limit_leaving[k + 1]);
        if (boundary_gain[k + 1] < lowest_gain) lowest_gain = boundary_gain[k + 1];
    }
    s_block_end_gain = boundary_gain[DYN_SUBBLOCKS];

    if (lowest_gain < DYN_UNITY_GAIN) {
        for (int k = 0; k < DYN_SUBBLOCKS; k++) {
            if (boundary_gain[k] == DYN_UNITY_GAIN && boundary_gain[k + 1] == DYN_UNITY_GAIN) continue;
            for (uint8_t b = 0; b < block->bus_count; b++) {
                bool audible = audible_buses & (1u << b);
                if (!audible) continue;
                ramp_subblock(block->bus[b], k, boundary_gain[k], boundary_gain[k + 1]);
            }
        }
    }
    publish_gain_reduction(lowest_gain < DYN_UNITY_GAIN ? reduction_in_x10db(lowest_gain) : 0);
}

bool bus_dyn_lim_available(void)
{
    return s_buffers != NULL;
}

int32_t bus_dyn_lim_gain_reduction_x10db(void)
{
    return atomic_load_explicit(&s_gain_reduction_x10db, memory_order_relaxed);
}

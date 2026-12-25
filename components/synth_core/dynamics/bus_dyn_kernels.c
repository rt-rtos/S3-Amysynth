#include "bus_dyn_internal.h"

/* No loop below holds a call: one call in a loop body costs it the zero-overhead loop instruction. */
#define IN_IRAM_DESPITE_LTO __attribute__((noinline)) AMY_IRAM_ATTR

static inline SAMPLE saturate_branchless(int64_t v)
{
    int32_t low = (int32_t)v, high = (int32_t)(v >> 32);
    int32_t rail = (high >> 31) ^ INT32_MAX;
    bool overflows = high ^ (low >> 31);
    return overflows ? rail : low;
}

IN_IRAM_DESPITE_LTO void dyn_gain_ramp_saturating(dyn_mono_subblock_t left, dyn_mono_subblock_t right,
                                                  s823_t start_gain, s823_t end_gain)
{
    s823_t step = (end_gain - start_gain) / DYN_SUBBLOCK_FRAMES;
    s823_t gain = start_gain;
    for (int i = 0; i < DYN_SUBBLOCK_FRAMES; i++) {
        left[i] = saturate_branchless(((int64_t)left[i] * gain) >> S823_FRAC_BITS);
        right[i] = saturate_branchless(((int64_t)right[i] * gain) >> S823_FRAC_BITS);
        gain += step;
    }
}

/* Both gains within 0..unity: the product then stays inside int32 without the saturation. */
IN_IRAM_DESPITE_LTO void dyn_gain_ramp_attenuating(dyn_mono_subblock_t left, dyn_mono_subblock_t right,
                                                   s823_t start_gain, s823_t end_gain)
{
    s823_t step = (end_gain - start_gain) / DYN_SUBBLOCK_FRAMES;
    s823_t gain = start_gain;
    for (int i = 0; i < DYN_SUBBLOCK_FRAMES; i++) {
        left[i] = mul_s823(left[i], gain);
        right[i] = mul_s823(right[i], gain);
        gain += step;
    }
}

static inline uint32_t magnitude(SAMPLE x)
{
    return x < 0 ? 0u - (uint32_t)x : (uint32_t)x;
}

static inline uint32_t max_u32(uint32_t a, uint32_t b)
{
    return a > b ? a : b;
}

IN_IRAM_DESPITE_LTO s823_t dyn_peak(const dyn_mono_subblock_t left, const dyn_mono_subblock_t right)
{
    uint32_t peak = 0;
    for (int i = 0; i < DYN_SUBBLOCK_FRAMES; i++)
        peak = max_u32(max_u32(magnitude(left[i]), magnitude(right[i])), peak);
    return peak > (uint32_t)INT32_MAX ? INT32_MAX : (s823_t)peak;
}

/* A quarter of each channel, not a half: the filter state then stays within +-2^30 and x - state fits int32. */
static inline SAMPLE half_of_mono(SAMPLE left, SAMPLE right)
{
    return (left >> 2) + (right >> 2);
}

static inline s823_t mono_from_half(uint32_t half)
{
    return half > (uint32_t)INT32_MAX / 2 ? INT32_MAX : (s823_t)(half << 1);
}

static inline SAMPLE one_pole_step(SAMPLE state, SAMPLE x, q30_t coef)
{
    return state + (SAMPLE)(((int64_t)coef * (x - state)) >> 30);
}

IN_IRAM_DESPITE_LTO s823_t dyn_mono_peak_lowpassed(const dyn_mono_subblock_t left,
                                                   const dyn_mono_subblock_t right, q30_t coef,
                                                   SAMPLE *lowpass_state)
{
    SAMPLE lowpassed = *lowpass_state;
    uint32_t half_peak = 0;
    for (int i = 0; i < DYN_SUBBLOCK_FRAMES; i++) {
        lowpassed = one_pole_step(lowpassed, half_of_mono(left[i], right[i]), coef);
        half_peak = max_u32(magnitude(lowpassed), half_peak);
    }
    *lowpass_state = lowpassed;
    return mono_from_half(half_peak);
}

IN_IRAM_DESPITE_LTO s823_t dyn_mono_peak_highpassed(const dyn_mono_subblock_t left,
                                                    const dyn_mono_subblock_t right, q30_t coef,
                                                    SAMPLE *lowpass_state)
{
    SAMPLE lowpassed = *lowpass_state;
    uint32_t half_peak = 0;
    for (int i = 0; i < DYN_SUBBLOCK_FRAMES; i++) {
        SAMPLE half_mono = half_of_mono(left[i], right[i]);
        lowpassed = one_pole_step(lowpassed, half_mono, coef);
        half_peak = max_u32(magnitude(half_mono - lowpassed), half_peak);
    }
    *lowpass_state = lowpassed;
    return mono_from_half(half_peak);
}

/* The multiply and the step-then-use order are those of AMY's mixdown: mul_s823 keeps bits that MUL8_SS drops,
 * and the predicted mix would stop matching the real one. */
IN_IRAM_DESPITE_LTO void dyn_mix_set(dyn_stereo_block_t mix, const dyn_stereo_block_t bus, s823_t gain)
{
    for (int i = 0; i < DYN_STEREO_BLOCK_SAMPLES; i++) mix[i] = MUL8_SS(gain, bus[i]);
}

IN_IRAM_DESPITE_LTO void dyn_mix_add(dyn_stereo_block_t mix, const dyn_stereo_block_t bus, s823_t gain)
{
    for (int i = 0; i < DYN_STEREO_BLOCK_SAMPLES; i++) mix[i] += MUL8_SS(gain, bus[i]);
}

IN_IRAM_DESPITE_LTO void dyn_mix_set_ramped(dyn_stereo_block_t mix, const dyn_stereo_block_t bus,
                                            s823_t gain_before_block, s823_t gain_step)
{
    s823_t gain = gain_before_block;
    for (int i = 0; i < AMY_BLOCK_SIZE; i++) {
        gain += gain_step;
        mix[i] = MUL8_SS(gain, bus[i]);
        mix[i + AMY_BLOCK_SIZE] = MUL8_SS(gain, bus[i + AMY_BLOCK_SIZE]);
    }
}

IN_IRAM_DESPITE_LTO void dyn_mix_add_ramped(dyn_stereo_block_t mix, const dyn_stereo_block_t bus,
                                            s823_t gain_before_block, s823_t gain_step)
{
    s823_t gain = gain_before_block;
    for (int i = 0; i < AMY_BLOCK_SIZE; i++) {
        gain += gain_step;
        mix[i] += MUL8_SS(gain, bus[i]);
        mix[i + AMY_BLOCK_SIZE] += MUL8_SS(gain, bus[i + AMY_BLOCK_SIZE]);
    }
}

_Static_assert(DYN_SUBBLOCKS == 8, "dyn_delay_one_subblock unrolls its inner loop by the number of sub-blocks");

IN_IRAM_DESPITE_LTO void dyn_delay_one_subblock(dyn_stereo_block_t bus, dyn_stereo_subblock_t carry)
{
    for (int c = 0; c < AMY_NCHANS; c++) {
        SAMPLE *channel = bus + c * AMY_BLOCK_SIZE;
        SAMPLE *channel_carry = carry + c * DYN_SUBBLOCK_FRAMES;
        for (int i = 0; i < DYN_SUBBLOCK_FRAMES; i++) {
            SAMPLE delayed = channel_carry[i];
#pragma GCC unroll 8
            for (int k = 0; k < DYN_SUBBLOCKS; k++) {
                SAMPLE next = channel[k * DYN_SUBBLOCK_FRAMES + i];
                channel[k * DYN_SUBBLOCK_FRAMES + i] = delayed;
                delayed = next;
            }
            channel_carry[i] = delayed;
        }
    }
}

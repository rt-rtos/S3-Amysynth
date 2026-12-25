#include "custompatches/wt_synth.h"
#include "seq_clamp.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

#define WT_PI                     3.14159265358979f
#define WT_FULL_SCALE             32000.0f
#define WT_FULL_SCALE_SAW_RMS     18475.0f
#define WT_SILENT_RMS             (1e-3f * WT_FULL_SCALE_SAW_RMS)
#define WT_LEVEL_GAIN_MAX         4.0f
#define WT_PEAK_GAIN              4.0f
#define WT_PEAK_SIGMAS_PER_OCTAVE 6.0f
#define WT_DARKEST_ROLLOFF_POWER  2.5f
#define WT_HARD_SYNC_SOFTENING    0.2f
#define WT_RATIO_EPSILON          1e-6f
#define WT_WAVE_SWING             2.0f
#define WT_SQUARE_HIGH            1.0f

#define WT_OUTPUT_NYQUIST_HZ      24000.0f
#define WT_A4_HZ                  440.0f
#define WT_A4_MIDI_NOTE           69.0f

#define WT_QUARTER_CYCLE          (WT_FRAME_SAMPLES / 4)
#define WT_SINE_TABLE_LEN         (3 * WT_QUARTER_CYCLE)
#define WT_FFT_POINTS             (WT_FRAME_SAMPLES / 2)

#define WT_PREVIEW_STRIDE         (WT_FRAME_SAMPLES / WT_PREVIEW_POINTS)
#define WT_PREVIEW_LEVEL_MAX      127

typedef int16_t __attribute__((may_alias)) overlaid_int16_t;

typedef struct {
    float re, im;
} wt_complex_t;

typedef union {
    wt_complex_t harmonics[WT_FFT_POINTS];
    wt_complex_t even_odd_sample_pairs[WT_FFT_POINTS];
    float        samples[WT_FRAME_SAMPLES];
} wt_frame_buffer_t;

_Static_assert(WT_HARMONICS_MAX < WT_FFT_POINTS / 2, "each harmonic and its mirror need their own pair");
_Static_assert(WT_SINE_TABLE_LEN - WT_QUARTER_CYCLE == WT_FRAME_SAMPLES / 2, "phasors turn less than half a cycle");

typedef struct {
    float square_mix;
    float pulse_width;
    float brightness;
    float sync_ratio;
    float peak_amount;
    float peak_harmonic;
} wt_frame_spec_t;

typedef struct {
    int   from, to;
    float progress;
} wt_keyframe_segment_t;

static const uint8_t s_harmonic_count[WT_HARMONIC_LIMIT_COUNT] = {
    WT_HARMONICS_MAX, WT_HARMONICS_MAX / 2, WT_HARMONICS_MAX / 4,
};

static float s_sine[WT_SINE_TABLE_LEN];
static bool  s_sine_ready;

static void sine_table_init_once(void)
{
    if (__atomic_load_n(&s_sine_ready, __ATOMIC_ACQUIRE)) return;
    for (int i = 0; i < WT_SINE_TABLE_LEN; i++) {
        s_sine[i] = sinf(2.0f * WT_PI * (float)i / (float)WT_FRAME_SAMPLES);
    }
    __atomic_store_n(&s_sine_ready, true, __ATOMIC_RELEASE);
}

static inline float table_cos(int sample)
{
    return s_sine[sample + WT_QUARTER_CYCLE];
}

static inline wt_complex_t unit_phasor(int sample)
{
    return (wt_complex_t){ table_cos(sample), s_sine[sample] };
}

static inline wt_complex_t complex_mul(wt_complex_t a, wt_complex_t b)
{
    return (wt_complex_t){ a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re };
}

void wt_params_default(wt_params_t *p)
{
    for (int k = 0; k < WT_KEYFRAME_COUNT; k++) {
        p->shape[k]             = WT_SHAPE_SAW;
        p->width_pct[k]         = 50;
        p->bright[k]            = WT_BRIGHT_MAX;
        p->sync_ratio_tenths[k] = WT_SYNC_TENTHS_MIN;
        p->peak_harmonic[k]     = WT_PEAK_OFF;
    }
    p->harmonic_limit_index = WT_HARMONIC_LIMIT_DEFAULT;
}

void wt_params_clamp(wt_params_t *p)
{
    for (int k = 0; k < WT_KEYFRAME_COUNT; k++) {
        if (p->shape[k] > WT_SHAPE_SQUARE)                p->shape[k] = WT_SHAPE_SQUARE;
        p->width_pct[k] = SEQ_CLAMP_U8(p->width_pct[k], WT_WIDTH_PCT_MIN, WT_WIDTH_PCT_MAX);
        if (p->bright[k] > WT_BRIGHT_MAX)                 p->bright[k] = WT_BRIGHT_MAX;
        p->sync_ratio_tenths[k] = SEQ_CLAMP_U8(p->sync_ratio_tenths[k], WT_SYNC_TENTHS_MIN, WT_SYNC_TENTHS_MAX);
        if (p->peak_harmonic[k] < WT_PEAK_HARMONIC_MIN)   p->peak_harmonic[k] = WT_PEAK_OFF;
        if (p->peak_harmonic[k] > WT_PEAK_HARMONIC_MAX)   p->peak_harmonic[k] = WT_PEAK_HARMONIC_MAX;
    }
    if (p->harmonic_limit_index > WT_HARMONIC_LIMIT_FEWEST) p->harmonic_limit_index = WT_HARMONIC_LIMIT_FEWEST;
}

static uint8_t rounded_mean(uint8_t a, uint8_t b)
{
    return (uint8_t)((a + b + 1) / 2);
}

static uint8_t rounded_geometric_mean(uint8_t a, uint8_t b)
{
    return (uint8_t)lrintf(sqrtf((float)a * (float)b));
}

void wt_params_blend_mid(wt_params_t *p)
{
    p->shape[WT_KEYFRAME_MID] = rounded_mean(p->shape[WT_KEYFRAME_A], p->shape[WT_KEYFRAME_B]);
    p->width_pct[WT_KEYFRAME_MID] = rounded_mean(p->width_pct[WT_KEYFRAME_A], p->width_pct[WT_KEYFRAME_B]);
    p->bright[WT_KEYFRAME_MID] = rounded_mean(p->bright[WT_KEYFRAME_A], p->bright[WT_KEYFRAME_B]);
    p->sync_ratio_tenths[WT_KEYFRAME_MID] = rounded_geometric_mean(p->sync_ratio_tenths[WT_KEYFRAME_A],
                                                                   p->sync_ratio_tenths[WT_KEYFRAME_B]);
    if (p->peak_harmonic[WT_KEYFRAME_A] != WT_PEAK_OFF && p->peak_harmonic[WT_KEYFRAME_B] != WT_PEAK_OFF) {
        uint8_t harmonic = rounded_geometric_mean(p->peak_harmonic[WT_KEYFRAME_A], p->peak_harmonic[WT_KEYFRAME_B]);
        p->peak_harmonic[WT_KEYFRAME_MID] = harmonic < WT_PEAK_HARMONIC_MIN ? WT_PEAK_HARMONIC_MIN : harmonic;
    } else {
        p->peak_harmonic[WT_KEYFRAME_MID] = WT_PEAK_OFF;
    }
}

uint8_t wt_synth_harmonic_count(uint8_t harmonic_limit_index)
{
    uint8_t index = harmonic_limit_index > WT_HARMONIC_LIMIT_FEWEST ? WT_HARMONIC_LIMIT_FEWEST
                                                                    : harmonic_limit_index;
    return s_harmonic_count[index];
}

uint8_t wt_synth_highest_unaliased_note(uint8_t harmonic_limit_index)
{
    float highest_hz = WT_OUTPUT_NYQUIST_HZ / (float)wt_synth_harmonic_count(harmonic_limit_index);
    return (uint8_t)floorf(WT_A4_MIDI_NOTE + 12.0f * log2f(highest_hz / WT_A4_HZ));
}

/* z[m] = x[2m] + i x[2m+1] is the inverse DFT, half a frame long, of Z[n] = (c[n] + i o[n]) / 2 and
 * Z[M-n] = (conj c[n] + i conj o[n]) / 2, where o[n] = c[n] e^(2 pi i n / N) is the spectrum of the odd samples. */
static void pack_harmonics_into_even_odd_sample_pairs(wt_frame_buffer_t *frame)
{
    for (int n = 1; n <= WT_HARMONICS_MAX; n++) {
        const wt_complex_t even_samples_spectrum = frame->harmonics[n];
        const wt_complex_t odd_samples_spectrum = complex_mul(unit_phasor(n), even_samples_spectrum);
        wt_complex_t *pair = &frame->even_odd_sample_pairs[n];
        wt_complex_t *mirror = &frame->even_odd_sample_pairs[WT_FFT_POINTS - n];
        pair->re   = 0.5f * (even_samples_spectrum.re - odd_samples_spectrum.im);
        pair->im   = 0.5f * (even_samples_spectrum.im + odd_samples_spectrum.re);
        mirror->re = 0.5f * (even_samples_spectrum.re + odd_samples_spectrum.im);
        mirror->im = 0.5f * (odd_samples_spectrum.re - even_samples_spectrum.im);
    }
}

static void permute_bit_reversed(wt_complex_t *bins)
{
    for (int i = 1, reversed = 0; i < WT_FFT_POINTS; i++) {
        int bit = WT_FFT_POINTS >> 1;
        for (; reversed & bit; bit >>= 1) reversed ^= bit;
        reversed |= bit;
        if (i < reversed) {
            wt_complex_t swapped = bins[i];
            bins[i] = bins[reversed];
            bins[reversed] = swapped;
        }
    }
}

static void apply_inverse_butterflies(wt_complex_t *bins)
{
    for (int span = 2; span <= WT_FFT_POINTS; span <<= 1) {
        int half = span >> 1;
        int phasor_stride = WT_FRAME_SAMPLES / span;
        for (int start = 0; start < WT_FFT_POINTS; start += span) {
            for (int j = 0; j < half; j++) {
                wt_complex_t *upper = &bins[start + j];
                wt_complex_t *lower = &bins[start + j + half];
                wt_complex_t turned = complex_mul(*lower, unit_phasor(j * phasor_stride));
                lower->re = upper->re - turned.re;
                lower->im = upper->im - turned.im;
                upper->re += turned.re;
                upper->im += turned.im;
            }
        }
    }
}

static void harmonics_to_samples_in_place(wt_frame_buffer_t *frame)
{
    pack_harmonics_into_even_odd_sample_pairs(frame);
    permute_bit_reversed(frame->even_odd_sample_pairs);
    apply_inverse_butterflies(frame->even_odd_sample_pairs);
}

/* A wave of straight ramps with jumps J at cycle positions p has harmonics c[n] = S[n] / (i pi n), where
 * S[n] = sum of J e^(-2 pi i n p). add_step accumulates S; integrate_steps_with_rolloff divides. */
static void add_step(wt_complex_t *harmonics, int count, float cycle_position, float height)
{
    if (height == 0.0f) return;
    float phase = 2.0f * WT_PI * cycle_position;
    wt_complex_t rotation = { cosf(phase), -sinf(phase) };
    wt_complex_t phasor = { 1.0f, 0.0f };
    for (int n = 1; n <= count; n++) {
        phasor = complex_mul(phasor, rotation);
        harmonics[n].re += height * phasor.re;
        harmonics[n].im += height * phasor.im;
    }
}

static inline float soft_restart_swing(float cycle_position)
{
    return WT_WAVE_SWING * (1.0f - WT_HARD_SYNC_SOFTENING * cycle_position);
}

static void add_synced_wave_steps(wt_complex_t *harmonics, int count, const wt_frame_spec_t *spec)
{
    const float ratio = spec->sync_ratio;
    float saw_rise = 0.0f;
    float square_level = WT_SQUARE_HIGH;

    int restarts = (int)ceilf(ratio - WT_RATIO_EPSILON) - 1;
    if (restarts < 0) restarts = 0;
    for (int k = 1; k <= restarts; k++) {
        float cycle_position = (float)k / ratio;
        float rise_of_both_waves = soft_restart_swing(cycle_position);
        add_step(harmonics, count, cycle_position, rise_of_both_waves);
        saw_rise     += rise_of_both_waves;
        square_level += rise_of_both_waves;
    }
    for (int k = 0; (float)k + spec->pulse_width < ratio - WT_RATIO_EPSILON; k++) {
        float cycle_position = ((float)k + spec->pulse_width) / ratio;
        float square_fall = soft_restart_swing(cycle_position);
        add_step(harmonics, count, cycle_position, -spec->square_mix * square_fall);
        square_level -= square_fall;
    }

    float saw_fall = WT_WAVE_SWING * ratio;
    float saw_closing_step = saw_fall - saw_rise;
    float square_closing_step = WT_SQUARE_HIGH - square_level;
    add_step(harmonics, count, 0.0f,
             (1.0f - spec->square_mix) * saw_closing_step + spec->square_mix * square_closing_step);
}

static void integrate_steps_with_rolloff(wt_complex_t *harmonics, int count, const wt_frame_spec_t *spec)
{
    float rolloff_power = WT_DARKEST_ROLLOFF_POWER * (1.0f - spec->brightness);
    for (int n = 1; n <= count; n++) {
        float gain = WT_FULL_SCALE / (WT_PI * (float)n);
        if (rolloff_power > 0.0f && (float)n > spec->sync_ratio) {
            gain *= powf((float)n / spec->sync_ratio, -rolloff_power);
        }
        wt_complex_t step = harmonics[n];
        harmonics[n].re = step.im * gain;
        harmonics[n].im = -step.re * gain;
    }
}

static float spectrum_rms(const wt_complex_t *harmonics, int count)
{
    float squared_sum = 0.0f;
    for (int n = 1; n <= count; n++) {
        squared_sum += harmonics[n].re * harmonics[n].re + harmonics[n].im * harmonics[n].im;
    }
    return sqrtf(0.5f * squared_sum);
}

static float levelling_gain(float rms)
{
    float gain = WT_LEVEL_GAIN_MAX;
    if (rms >= WT_SILENT_RMS) gain = WT_FULL_SCALE_SAW_RMS / rms;
    return gain > WT_LEVEL_GAIN_MAX ? WT_LEVEL_GAIN_MAX : gain;
}

static float peak_gain(int harmonic, const wt_frame_spec_t *spec)
{
    float octaves = log2f((float)harmonic / spec->peak_harmonic);
    float bell = expf(-(0.5f * WT_PEAK_SIGMAS_PER_OCTAVE * WT_PEAK_SIGMAS_PER_OCTAVE) * octaves * octaves);
    return 1.0f + spec->peak_amount * (WT_PEAK_GAIN - 1.0f) * bell;
}

static void build_frame(wt_frame_buffer_t *frame, int harmonic_count, const wt_frame_spec_t *spec)
{
    wt_complex_t *harmonics = frame->harmonics;
    memset(frame, 0, sizeof(*frame));

    add_synced_wave_steps(harmonics, harmonic_count, spec);
    integrate_steps_with_rolloff(harmonics, harmonic_count, spec);
    float level = levelling_gain(spectrum_rms(harmonics, harmonic_count));
    for (int n = 1; n <= harmonic_count; n++) {
        float gain = level;
        if (spec->peak_amount > 0.0f) gain *= peak_gain(n, spec);
        harmonics[n].re *= gain;
        harmonics[n].im *= gain;
    }
    harmonics_to_samples_in_place(frame);
}

static float lerp(float from, float to, float progress)
{
    return from + (to - from) * progress;
}

static float geometric_lerp(float from, float to, float progress)
{
    return from * powf(to / from, progress);
}

static bool any_peak_enabled(const uint8_t peak[WT_KEYFRAME_COUNT])
{
    return peak[WT_KEYFRAME_A] != WT_PEAK_OFF || peak[WT_KEYFRAME_MID] != WT_PEAK_OFF
        || peak[WT_KEYFRAME_B] != WT_PEAK_OFF;
}

static uint8_t first_enabled_peak(uint8_t first, uint8_t second, uint8_t third)
{
    if (first != WT_PEAK_OFF) return first;
    return second != WT_PEAK_OFF ? second : third;
}

static void resolve_peak_harmonics(const uint8_t peak[WT_KEYFRAME_COUNT], float harmonic[WT_KEYFRAME_COUNT])
{
    const uint8_t a = peak[WT_KEYFRAME_A], m = peak[WT_KEYFRAME_MID], b = peak[WT_KEYFRAME_B];
    harmonic[WT_KEYFRAME_A] = (float)first_enabled_peak(a, m, b);
    harmonic[WT_KEYFRAME_B] = (float)first_enabled_peak(b, m, a);
    if (m == WT_PEAK_OFF && a != WT_PEAK_OFF && b != WT_PEAK_OFF) {
        harmonic[WT_KEYFRAME_MID] = sqrtf((float)a * (float)b);
    } else {
        harmonic[WT_KEYFRAME_MID] = (float)first_enabled_peak(m, a, b);
    }
}

static wt_keyframe_segment_t segment_at_frame(unsigned frame)
{
    if (frame <= WT_MID_FRAME) {
        return (wt_keyframe_segment_t){ WT_KEYFRAME_A, WT_KEYFRAME_MID, (float)frame / (float)WT_MID_FRAME };
    }
    return (wt_keyframe_segment_t){ WT_KEYFRAME_MID, WT_KEYFRAME_B,
        (float)(frame - WT_MID_FRAME) / (float)(WT_FRAMES - 1 - WT_MID_FRAME) };
}

void wt_synth_build_frames(const wt_params_t *clamped, uint8_t first, uint8_t count, float *table)
{
    sine_table_init_once();
    const int harmonic_count = wt_synth_harmonic_count(clamped->harmonic_limit_index);

    float peak_harmonic[WT_KEYFRAME_COUNT], peak_amount[WT_KEYFRAME_COUNT], sync_ratio[WT_KEYFRAME_COUNT];
    resolve_peak_harmonics(clamped->peak_harmonic, peak_harmonic);
    for (int k = 0; k < WT_KEYFRAME_COUNT; k++) {
        peak_amount[k] = clamped->peak_harmonic[k] != WT_PEAK_OFF ? 1.0f : 0.0f;
        sync_ratio[k]  = (float)clamped->sync_ratio_tenths[k] / 10.0f;
    }
    const bool any_peak = any_peak_enabled(clamped->peak_harmonic);

    wt_frame_buffer_t *frames = (wt_frame_buffer_t *)table;
    unsigned end = (unsigned)first + count;
    if (end > WT_FRAMES) end = WT_FRAMES;
    for (unsigned frame = first; frame < end; frame++) {
        const wt_keyframe_segment_t segment = segment_at_frame(frame);
        const int from = segment.from, to = segment.to;
        const float progress = segment.progress;

        wt_frame_spec_t spec = {
            .square_mix    = lerp(clamped->shape[from], clamped->shape[to], progress) / (float)WT_SHAPE_SQUARE,
            .pulse_width   = lerp(clamped->width_pct[from], clamped->width_pct[to], progress) / 100.0f,
            .brightness    = lerp(clamped->bright[from], clamped->bright[to], progress) / (float)WT_BRIGHT_MAX,
            .sync_ratio    = geometric_lerp(sync_ratio[from], sync_ratio[to], progress),
            .peak_amount   = lerp(peak_amount[from], peak_amount[to], progress),
            .peak_harmonic = any_peak
                           ? geometric_lerp(peak_harmonic[from], peak_harmonic[to], progress) : 1.0f,
        };
        if (spec.sync_ratio > (float)harmonic_count) spec.sync_ratio = (float)harmonic_count;
        build_frame(&frames[frame], harmonic_count, &spec);
    }
}

static int8_t round_to_preview_level(float level)
{
    return (int8_t)SEQ_CLAMP_INT(lrintf(level), -WT_PREVIEW_LEVEL_MAX, WT_PREVIEW_LEVEL_MAX);
}

void wt_synth_frame_preview(const int16_t *frame, int8_t out[WT_PREVIEW_POINTS])
{
    for (int i = 0; i < WT_PREVIEW_POINTS; i++) {
        out[i] = round_to_preview_level((float)frame[i * WT_PREVIEW_STRIDE]
                                        * ((float)WT_PREVIEW_LEVEL_MAX / WT_FULL_SCALE));
    }
}

static float goertzel_amplitude(const int16_t *frame, int harmonic)
{
    float feedback = 2.0f * table_cos(harmonic);
    float previous = 0.0f, before_previous = 0.0f;
    for (int i = 0; i < WT_FRAME_SAMPLES; i++) {
        float current = (float)frame[i] + feedback * previous - before_previous;
        before_previous = previous;
        previous = current;
    }
    float power = previous * previous + before_previous * before_previous
                - feedback * previous * before_previous;
    return power > 0.0f ? 2.0f * sqrtf(power) / (float)WT_FRAME_SAMPLES : 0.0f;
}

static uint8_t half_db_below_full_scale(float amplitude)
{
    if (amplitude <= 0.0f) return WT_HALF_DB_SILENT;
    long half_db = lrintf(-40.0f * log10f(amplitude / WT_FULL_SCALE));
    if (half_db < 0) return 0;
    return half_db > WT_HALF_DB_SILENT ? WT_HALF_DB_SILENT : (uint8_t)half_db;
}

void wt_synth_frame_harmonics(const int16_t *frame, uint8_t count, uint8_t *half_db_below_full)
{
    sine_table_init_once();
    if (count > WT_HARMONICS_MAX) count = WT_HARMONICS_MAX;
    for (int n = 1; n <= count; n++) {
        half_db_below_full[n - 1] = half_db_below_full_scale(goertzel_amplitude(frame, n));
    }
}

static float gain_to_fit_full_scale(const float *table)
{
    float peak = 0.0f;
    for (uint32_t i = 0; i < WT_TABLE_SAMPLES; i++) {
        float magnitude = fabsf(table[i]);
        if (magnitude > peak) peak = magnitude;
    }
    return peak > WT_FULL_SCALE ? WT_FULL_SCALE / peak : 1.0f;
}

static void preview_keyframes(const float *table, float gain, wt_keyframe_previews_t *previews)
{
    static const uint8_t frame_of_keyframe[WT_KEYFRAME_COUNT] = { 0, WT_MID_FRAME, WT_FRAMES - 1 };
    float level_scale = gain * (float)WT_PREVIEW_LEVEL_MAX / WT_FULL_SCALE;
    for (int k = 0; k < WT_KEYFRAME_COUNT; k++) {
        const float *frame = table + frame_of_keyframe[k] * WT_FRAME_SAMPLES;
        for (int i = 0; i < WT_PREVIEW_POINTS; i++) {
            previews->wave[k][i] = round_to_preview_level(frame[i * WT_PREVIEW_STRIDE] * level_scale);
        }
    }
}

static const int16_t *convert_to_int16_in_place(float *table, float gain)
{
    overlaid_int16_t *converted = (overlaid_int16_t *)table;
    for (uint32_t i = 0; i < WT_TABLE_SAMPLES; i++) {
        converted[i] = (int16_t)SEQ_CLAMP_INT(lrintf(table[i] * gain), INT16_MIN, INT16_MAX);
    }
    return (const int16_t *)converted;
}

const int16_t *wt_synth_finish_in_place(float *table, wt_keyframe_previews_t *previews)
{
    float gain = gain_to_fit_full_scale(table);
    preview_keyframes(table, gain, previews);
    return convert_to_int16_in_place(table, gain);
}

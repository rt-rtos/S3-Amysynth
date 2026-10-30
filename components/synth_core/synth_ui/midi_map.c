#include "midi_map.h"
#include "synth_ui/synth_ui_internal.h"   /* synth_ui_mixer_cursor_row */
#include "synth_ui/ui_mixer_quick.h"      /* PARAM_RANGE_CUTOFF_HZ, PARAM_RANGE_Q */
#include "mixer.h"
#include "sequencer_core.h"
#include "arp_core.h"
#include "custompatches/drone_core.h"
#include "voice_config.h"                 /* PARAM_RANGE_ENV_* */
#include "param_range.h"
#include "seq_clamp.h"
#include "sdkconfig.h"
#if CONFIG_SYNTH_WIRELESS
#include "live_play.h"
#endif
#if CONFIG_SYNTH_BLE_MIDI_LOG
#include "esp_log.h"
#endif
#include <math.h>
#include <stdbool.h>

/* Latch, routing and CC table: contract in midi_map.h. */

#if CONFIG_SYNTH_BLE_MIDI_LOG
static const char *TAG = "midi_map";
#endif

/* Misc dirty bit index: ch * 3 + kind. */
enum { MISC_BEND = 0, MISC_PROGRAM, MISC_PRESSURE, MISC_PER_CH };

#define CC_BANK_LSB 32

static uint8_t  s_cc[16][128];
static uint16_t s_bend[16];
static uint8_t  s_program[16];
static uint8_t  s_pressure[16];
static uint32_t s_dirty_cc[16][4];   /* bit n of word w = CC (w * 32 + n) */
static uint32_t s_dirty_misc[2];     /* bit (ch * 3 + kind) of the 48 */

static void mark_misc(uint8_t ch, unsigned kind)
{
    unsigned k = ch * MISC_PER_CH + kind;
    __atomic_fetch_or(&s_dirty_misc[k >> 5], 1u << (k & 31u), __ATOMIC_RELEASE);
}

void midi_map_cc(uint8_t ch, uint8_t num, uint8_t val)
{
    ch &= 0x0F;
    num &= 0x7F;
#if CONFIG_SYNTH_WIRELESS
    if ((ch & 0x0F) == 0) {                       /* live channel: note-path controls */
        if (num == 64) { live_play_sustain(val >= 64); return; }
        if (num == 120 || num == 123) { live_play_all_notes_off(); return; }
    }
#endif
    s_cc[ch][num] = val & 0x7F;
    __atomic_fetch_or(&s_dirty_cc[ch][num >> 5], 1u << (num & 31u), __ATOMIC_RELEASE);
}

void midi_map_pitch_bend(uint8_t ch, uint16_t value14)
{
    ch &= 0x0F;
    s_bend[ch] = value14 & 0x3FFF;
    mark_misc(ch, MISC_BEND);
}

void midi_map_program(uint8_t ch, uint8_t num)
{
    ch &= 0x0F;
    s_program[ch] = num & 0x7F;
    mark_misc(ch, MISC_PROGRAM);
}

void midi_map_channel_pressure(uint8_t ch, uint8_t val)
{
    ch &= 0x0F;
    s_pressure[ch] = val & 0x7F;
    mark_misc(ch, MISC_PRESSURE);
}

/* ── Routing ── */

static bool first_drum_layer(uint8_t *layer)
{
    uint8_t n = sequencer_core_get_num_layers();
    for (uint8_t l = 0; l < n; l++) {
        if (sequencer_core_get_layer_type(l) == SEQ_LAYER_DRUM) { *layer = l; return true; }
    }
    return false;
}

/* The channel table (0-based channel). */
static bool target_of_channel(uint8_t ch, mix_src_t *out)
{
    *out = (mix_src_t){ 0 };
    switch (ch) {
        case 0:
#if CONFIG_SYNTH_WIRELESS
            if (!live_play_is_ready()) return false;
            out->kind = MIX_SRC_LIVE;
            return true;
#else
            return false;
#endif
        case 1: out->kind = MIX_SRC_ARP;   return true;
        case 2: out->kind = MIX_SRC_DRONE; return true;
        case 3: case 4: case 5: case 6:
            if (ch - 3 >= sequencer_core_get_num_layers()) return false;
            out->kind = MIX_SRC_LAYER;
            out->a = (uint8_t)(ch - 3);
            return true;
        case 9:
            out->kind = MIX_SRC_LAYER;
            return first_drum_layer(&out->a);
        case 15: {
            char name[12];
            if (!synth_ui_mixer_cursor_row(out, name)) return false;
            if (out->kind == MIX_SRC_TRACK || out->kind == MIX_SRC_CLIP) return false;
#if CONFIG_SYNTH_WIRELESS
            if (out->kind == MIX_SRC_LIVE && !live_play_is_ready()) return false;
#endif
            return true;
        }
        default:
            return false;
    }
}

static bool is_melodic_layer(mix_src_t t)
{
    return t.kind == MIX_SRC_LAYER && t.a < sequencer_core_get_num_layers()
        && sequencer_core_get_layer_type(t.a) == SEQ_LAYER_MELODIC;
}

/* ── Apply helpers: get, replace one field, set (cut_step() in
 * ui_mixer_quick.c). Each returns false when the target drops the field. ── */

typedef enum { FILT_CUTOFF, FILT_Q } filt_field_t;

static void filt_put(seq_filter_t *f, filt_field_t k, float v)
{
    if (k == FILT_CUTOFF) {
        f->cutoff_hz = SEQ_CLAMP_F32(v, PARAM_RANGE_CUTOFF_HZ.min, PARAM_RANGE_CUTOFF_HZ.max);
    } else {
        f->resonance = SEQ_CLAMP_F32(v, PARAM_RANGE_Q.min, PARAM_RANGE_Q.max);
    }
}

static bool apply_filter_field(mix_src_t t, filt_field_t k, float v)
{
    seq_filter_t f;
    switch (t.kind) {
        case MIX_SRC_LAYER: {
            if (!is_melodic_layer(t)) return false;
            /* Read every row before writing any, as cut_step(). */
            uint8_t tracks = sequencer_core_get_layer_tracks(t.a);
            if (tracks > SEQ_TRACKS) tracks = SEQ_TRACKS;
            seq_filter_t fs[SEQ_TRACKS];
            bool have[SEQ_TRACKS];
            bool any = false;
            for (uint8_t r = 0; r < tracks; r++) {
                have[r] = sequencer_core_get_melodic_filter(t.a, r, &fs[r]);
                if (have[r]) filt_put(&fs[r], k, v);
            }
            for (uint8_t r = 0; r < tracks; r++) {
                if (have[r]) { sequencer_core_set_melodic_filter(t.a, r, &fs[r]); any = true; }
            }
            return any;
        }
        case MIX_SRC_ARP:
            arp_get_filter(&f);
            filt_put(&f, k, v);
            arp_set_filter(&f);
            return true;
        case MIX_SRC_DRONE:
            drone_get_filter(&f);
            filt_put(&f, k, v);
            drone_set_filter(&f);
            return true;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:
            live_play_get_filter(&f);
            filt_put(&f, k, v);
            live_play_set_filter(&f);
            return true;
#endif
        default:
            return false;
    }
}

typedef enum { ENV_ATTACK, ENV_DECAY, ENV_RELEASE } env_field_t;

static void env_put(seq_env_t *e, env_field_t k, uint32_t ms)
{
    switch (k) {
        case ENV_ATTACK:  e->attack_ms  = ms; break;
        case ENV_DECAY:   e->decay_ms   = ms; break;
        case ENV_RELEASE: e->release_ms = ms; break;
    }
}

/* EG0; every setter clamps. */
static bool apply_env_field(mix_src_t t, env_field_t k, uint32_t ms)
{
    seq_env_t e;
    switch (t.kind) {
        case MIX_SRC_LAYER: {
            if (!is_melodic_layer(t)) return false;
            uint8_t tracks = sequencer_core_get_layer_tracks(t.a);
            if (tracks > SEQ_TRACKS) tracks = SEQ_TRACKS;
            seq_env_t es[SEQ_TRACKS];
            bool have[SEQ_TRACKS];
            bool any = false;
            for (uint8_t r = 0; r < tracks; r++) {
                have[r] = sequencer_core_get_melodic_envelope(t.a, r, &es[r]);
                if (have[r]) env_put(&es[r], k, ms);
            }
            for (uint8_t r = 0; r < tracks; r++) {
                if (have[r]) { sequencer_core_set_melodic_envelope(t.a, r, &es[r]); any = true; }
            }
            return any;
        }
        case MIX_SRC_ARP:
            arp_get_envelope(&e);
            env_put(&e, k, ms);
            arp_set_envelope(&e);
            return true;
        case MIX_SRC_DRONE:
            drone_get_envelope(&e);
            env_put(&e, k, ms);
            drone_set_envelope(&e);
            return true;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:
            live_play_get_envelope(&e);
            env_put(&e, k, ms);
            live_play_set_envelope(&e);
            return true;
#endif
        default:
            return false;
    }
}

static bool apply_glide(mix_src_t t, uint16_t ms)
{
    switch (t.kind) {
        case MIX_SRC_LAYER:
            if (!is_melodic_layer(t)) return false;
            sequencer_core_set_melodic_portamento_ms(t.a, ms);
            return true;
        case MIX_SRC_ARP:
            arp_set_portamento_ms(ms);
            return true;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:
            live_play_set_glide_ms(ms);
            return true;
#endif
        default:
            return false;
    }
}

static bool apply_program(mix_src_t t, uint16_t patch)
{
    if (patch > SEQ_PATCH_FULL_MAX || sequencer_core_patch_compiled_out(patch)) return false;
    switch (t.kind) {
        case MIX_SRC_LAYER:
            if (!is_melodic_layer(t)) return false;
            sequencer_core_set_layer_patch(t.a, patch);
            return true;
        case MIX_SRC_ARP:
            arp_set_patch(patch);
            return true;
        case MIX_SRC_DRONE:
            drone_set_patch(patch);
            return true;
#if CONFIG_SYNTH_WIRELESS
        case MIX_SRC_LIVE:
            live_play_set_patch(patch);
            return true;
#endif
        default:
            return false;
    }
}

/* The CC table. Returns the parameter's name when applied, NULL otherwise.
 * Jump policy: absolute, no soft takeover. */
static const char *apply_cc(mix_src_t t, uint8_t num, uint8_t val)
{
    float norm = (float)val / 127.0f;
    switch (num) {
        case 74:
            return apply_filter_field(t, FILT_CUTOFF,
                       param_range_from_norm(&PARAM_RANGE_CUTOFF_HZ, norm)) ? "cutoff" : NULL;
        case 71:
            return apply_filter_field(t, FILT_Q,
                       param_range_from_norm(&PARAM_RANGE_Q, norm)) ? "resonance" : NULL;
        case 73:
            return apply_env_field(t, ENV_ATTACK, (uint32_t)lroundf(
                       param_range_from_norm(&PARAM_RANGE_ENV_ATTACK_MS, norm))) ? "attack" : NULL;
        case 75:
            return apply_env_field(t, ENV_DECAY, (uint32_t)lroundf(
                       param_range_from_norm(&PARAM_RANGE_ENV_DECAY_MS, norm))) ? "decay" : NULL;
        case 72:
            return apply_env_field(t, ENV_RELEASE, (uint32_t)lroundf(
                       param_range_from_norm(&PARAM_RANGE_ENV_RELEASE_MS, norm))) ? "release" : NULL;
        case 5:
            return apply_glide(t, (uint16_t)lroundf(
                       param_range_from_norm(&PARAM_RANGE_GLIDE_MS, norm))) ? "glide" : NULL;
        case 7:
            mixer_set_pos(t, (uint8_t)lroundf(param_range_from_norm(&PARAM_RANGE_MIX_POS, norm)));
            return "level";
        /* 0 / 32: bank MSB / LSB, read by the program change. 64, 120, 123
         * on the live channel are handled in midi_map_cc(). */
        default:
            return NULL;
    }
}

/* ── Drain ── */

void midi_map_service(void)
{
    uint32_t misc[2];
    misc[0] = __atomic_exchange_n(&s_dirty_misc[0], 0u, __ATOMIC_ACQUIRE);
    misc[1] = __atomic_exchange_n(&s_dirty_misc[1], 0u, __ATOMIC_ACQUIRE);

    for (uint8_t ch = 0; ch < 16; ch++) {
        uint32_t cc[4];
        uint32_t any = 0;
        for (unsigned w = 0; w < 4; w++) {
            cc[w] = __atomic_exchange_n(&s_dirty_cc[ch][w], 0u, __ATOMIC_ACQUIRE);
            any |= cc[w];
        }
        unsigned k = ch * MISC_PER_CH;
        bool program = (misc[(k + MISC_PROGRAM) >> 5] >> ((k + MISC_PROGRAM) & 31u)) & 1u;
        /* Bend and pressure are latched only; their bits are consumed above. */
        if (!any && !program) continue;

        mix_src_t t;
        if (!target_of_channel(ch, &t)) continue;
        /* MASTER (auto channel) takes CC 7 only. */
        bool master = (t.kind == MIX_SRC_MASTER);

        for (unsigned w = 0; w < 4; w++) {
            uint32_t bits = cc[w];
            while (bits) {
                unsigned n = (unsigned)__builtin_ctz(bits);
                bits &= bits - 1u;
                uint8_t num = (uint8_t)(w * 32u + n);
                if (master && num != 7) continue;
                const char *what = apply_cc(t, num, s_cc[ch][num]);
#if CONFIG_SYNTH_BLE_MIDI_LOG
                if (what) ESP_LOGI(TAG, "ch %u cc %u -> %s", ch + 1u, num, what);
#else
                (void)what;
#endif
            }
        }

        if (program) {
            uint16_t patch = (uint16_t)((uint16_t)s_cc[ch][CC_BANK_LSB] * 128u + s_program[ch]);
            bool applied = apply_program(t, patch);
#if CONFIG_SYNTH_BLE_MIDI_LOG
            if (applied) ESP_LOGI(TAG, "ch %u program %u -> patch %u", ch + 1u, s_program[ch], patch);
#else
            (void)applied;
#endif
        }
    }
}

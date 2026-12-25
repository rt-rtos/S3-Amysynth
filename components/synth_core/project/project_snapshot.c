#include "project/project_snapshot.h"
#include "project_store.h"
#include "project_tlv.h"
#include "project_fs.h"

#include "sequencer_core.h"
#include "seq_core_config.h"
#include "arp_core.h"
#include "drop_core.h"
#include "custompatches/drone_core.h"
#include "custompatches/drone_common.h"
#include "custompatches/clip_bounce.h"
#include "custompatches/clip_player.h"
#include "mixer.h"
#include "amy_fx.h"
#include "bus_dyn.h"
#include "transport_stop.h"
#include "amy.h"
#include "quantizer.h"
#include "voice_config.h"
#include "synth_ui/synth_ui_internal.h"
#include "sdkconfig.h"
#if CONFIG_SYNTH_CUSTOM_WT
#include "custompatches/wt_builder.h"
#endif
#if CONFIG_SYNTH_CUSTOM_FM
#include "custompatches/fm_voice.h"
#endif
#if CONFIG_SYNTH_WIRELESS
#include "live_play.h"
#endif

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "seq_clamp.h"
#include <string.h>

static const char *TAG = "project_snapshot";

/* Append new fields at the end of their block, in writer and reader alike; any other format change needs a version bump. */

_Static_assert(SEQ_MAX_TRACKS == 5, "file format changed: bump LAYR_VERSION and MIXR_VERSION");
_Static_assert(SEQ_MAX_STEPS == 32 && SEQ_MAX_RATCHET == 6, "file format changed: bump LAYR_VERSION");
_Static_assert(SEQ_EG_COUNT == 2 && SEQ_EG_TARGET_COUNT == 5,
               "file format changed: bump LAYR_VERSION, ARP_VERSION, DROP_VERSION, DRON_VERSION and LIVE_VERSION");
_Static_assert(ARP_MAX_SLOTS == 8, "file format changed: bump ARP_VERSION");
_Static_assert(DROP_SEG_MAX == 16 && DROP_COLS == 15 && DROP_ROWS == 8, "file format changed: bump DROP_VERSION");
_Static_assert(FX_BUS_COUNT == 4, "file format changed: bump GLOB_VERSION and DYNA_VERSION");
_Static_assert(SEQ_MAX_LAYERS == 4 && MIX_MISC_COUNT == 5, "file format changed: bump MIXR_VERSION");
#if CONFIG_SYNTH_CUSTOM_WT
_Static_assert(WT_KEYFRAME_COUNT == 3, "file format changed: bump WTCU_VERSION");
#endif
#if CONFIG_SYNTH_CUSTOM_FM
_Static_assert(FM_NUM_OPS == 6 && FM_EG_STAGES == 4, "file format changed: bump FMCU_VERSION");
#endif

#define SECTION_TAG(a, b, c, d) \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))

#define TAG_GLOB SECTION_TAG('G', 'L', 'O', 'B')
#define TAG_LAYR SECTION_TAG('L', 'A', 'Y', 'R')
#define TAG_ARP  SECTION_TAG('A', 'R', 'P', ' ')
#define TAG_DROP SECTION_TAG('D', 'R', 'O', 'P')
#define TAG_DRON SECTION_TAG('D', 'R', 'O', 'N')
#define TAG_PROG SECTION_TAG('P', 'R', 'O', 'G')
#define TAG_CHRD SECTION_TAG('C', 'H', 'R', 'D')
#define TAG_CLIP SECTION_TAG('C', 'L', 'I', 'P')
#define TAG_PGEN SECTION_TAG('P', 'G', 'E', 'N')
#define TAG_WTCU SECTION_TAG('W', 'T', 'C', 'U')
#define TAG_FMCU SECTION_TAG('F', 'M', 'C', 'U')
#define TAG_MIXR SECTION_TAG('M', 'I', 'X', 'R')
#define TAG_DYNA SECTION_TAG('D', 'Y', 'N', 'A')
#define TAG_LIVE SECTION_TAG('L', 'I', 'V', 'E')

#define MIDI_NOTE_MAX 127

typedef enum { APPLY_ALL, APPLY_BOUNCED_SOURCES } apply_scope_t;

static void get_u8_clamped(tlv_reader_t *r, uint8_t *value, uint8_t min, uint8_t max)
{
    tlv_get_u8(r, value);
    *value = SEQ_CLAMP_U8(*value, min, max);
}

static void get_i8_clamped(tlv_reader_t *r, int8_t *value, int8_t min, int8_t max)
{
    tlv_get_i8(r, value);
    *value = (int8_t)SEQ_CLAMP_INT(*value, min, max);
}

static void get_u16_clamped(tlv_reader_t *r, uint16_t *value, uint16_t min, uint16_t max)
{
    tlv_get_u16(r, value);
    *value = SEQ_CLAMP_U16(*value, min, max);
}

static void get_f32_clamped(tlv_reader_t *r, float *value, float min, float max)
{
    tlv_get_f32(r, value);
    *value = SEQ_CLAMP_F32(*value, min, max);
}

static uint8_t get_choice(tlv_reader_t *r, uint8_t if_missing, uint8_t count, uint8_t if_invalid)
{
    uint8_t value = if_missing;
    tlv_get_u8(r, &value);
    return value < count ? value : if_invalid;
}

static void get_bool_array(tlv_reader_t *r, bool *values, size_t count)
{
    _Static_assert(sizeof(bool) == 1, "bool arrays are stored one byte per value");
    uint8_t *raw = (uint8_t *)values;
    tlv_get_bytes(r, raw, count);
    for (size_t i = 0; i < count; i++) raw[i] = raw[i] != 0;
}

static uint16_t patch_or_0_if_unavailable(uint16_t patch)
{
    if (patch > SEQ_PATCH_MAX) return 0;
    if (sequencer_core_patch_unavailable(patch)) return 0;
    return patch;
}

static void get_patch(tlv_reader_t *r, uint16_t *patch)
{
    tlv_get_u16(r, patch);
    *patch = patch_or_0_if_unavailable(*patch);
}

static void put_retired_u8(tlv_writer_t *w)
{
    tlv_put_u8(w, 0);
}

static void skip_retired_u8(tlv_reader_t *r)
{
    uint8_t ignored;
    tlv_get_u8(r, &ignored);
}

static void write_env(tlv_writer_t *w, const seq_env_t *env)
{
    size_t block = tlv_begin_block(w);
    tlv_put_u32(w, env->attack_ms);
    tlv_put_u32(w, env->decay_ms);
    tlv_put_u8(w, env->sustain_pct);
    tlv_put_u32(w, env->release_ms);
    tlv_put_u8(w, env->eg_type);
    tlv_end_block(w, block);
}

static void read_env(tlv_reader_t *r, seq_env_t *env)
{
    tlv_reader_t block;
    tlv_get_block(r, &block);
    tlv_get_u32(&block, &env->attack_ms);
    tlv_get_u32(&block, &env->decay_ms);
    get_u8_clamped(&block, &env->sustain_pct, 0, 100);
    tlv_get_u32(&block, &env->release_ms);
    tlv_get_u8(&block, &env->eg_type);
}

static void write_filter(tlv_writer_t *w, const seq_filter_t *filter)
{
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, filter->filter_type);
    tlv_put_f32(w, filter->cutoff_hz);
    tlv_put_f32(w, filter->resonance);
    tlv_put_u8(w, filter->enabled);
    tlv_put_f32(w, filter->ks_feedback);
    for (int eg = 0; eg < SEQ_EG_COUNT; eg++) {
        for (int target = 0; target < SEQ_EG_TARGET_COUNT; target++) {
            tlv_put_f32(w, filter->eg_depth[eg][target]);
        }
    }
    tlv_put_f32(w, filter->ks_pluck_duty_offset);
    tlv_put_f32(w, filter->key_track);
    tlv_end_block(w, block);
}

static void read_filter(tlv_reader_t *r, seq_filter_t *filter)
{
    tlv_reader_t block;
    tlv_get_block(r, &block);
    tlv_get_u8(&block, &filter->filter_type);
    tlv_get_f32(&block, &filter->cutoff_hz);
    tlv_get_f32(&block, &filter->resonance);
    tlv_get_bool(&block, &filter->enabled);
    get_f32_clamped(&block, &filter->ks_feedback, 0.0f, 1.0f);
    for (int eg = 0; eg < SEQ_EG_COUNT; eg++) {
        for (int target = 0; target < SEQ_EG_TARGET_COUNT; target++) {
            const float depth_max = seq_eg_depth_max((seq_eg_target_t)target);
            get_f32_clamped(&block, &filter->eg_depth[eg][target], -depth_max, depth_max);
        }
    }
    get_f32_clamped(&block, &filter->ks_pluck_duty_offset, -KS_PLUCK_DUTY_OFFSET_MAX,
                    KS_PLUCK_DUTY_OFFSET_MAX);
    get_f32_clamped(&block, &filter->key_track, 0.0f, 1.0f);

    if (filter->filter_type >= SEQ_FILTER_COUNT) *filter = (seq_filter_t){0};
}

static void write_dist(tlv_writer_t *w, const seq_dist_t *dist)
{
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, dist->stages);
    tlv_put_u8(w, dist->drive);
    tlv_put_u8(w, dist->bits);
    tlv_put_u8(w, dist->rate);
    tlv_put_u8(w, dist->mix);
    tlv_end_block(w, block);
}

static void read_dist(tlv_reader_t *r, seq_dist_t *dist)
{
    tlv_reader_t block;
    tlv_get_block(r, &block);
    tlv_get_u8(&block, &dist->stages);
    tlv_get_u8(&block, &dist->drive);
    tlv_get_u8(&block, &dist->bits);
    tlv_get_u8(&block, &dist->rate);
    tlv_get_u8(&block, &dist->mix);
    voice_dist_clamp(dist);
}

static void write_lfo(tlv_writer_t *w, const seq_lfo_t *lfo)
{
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, lfo->enabled);
    tlv_put_u8(w, lfo->mode);
    tlv_put_u8(w, lfo->wave);
    tlv_put_u8(w, lfo->rate);
    tlv_put_u8(w, lfo->depth);
    tlv_put_u8(w, lfo->targets);
    tlv_put_u8(w, lfo->wobble_rate);
    tlv_put_u8(w, lfo->wobble_depth);
    tlv_put_u8(w, lfo->wobble_reach);
    tlv_put_u8(w, lfo->filter_quarter_octaves);
    tlv_end_block(w, block);
}

static uint8_t snap_wob_depth_to_whole_db(uint8_t wobble_depth)
{
    return voice_wob_db_to_depth(voice_wob_depth_to_db(wobble_depth));
}

static void read_lfo(tlv_reader_t *r, seq_lfo_t *lfo)
{
    tlv_reader_t block;
    tlv_get_block(r, &block);
    uint8_t mode = lfo->mode;
    uint8_t wave = lfo->wave;
    tlv_get_bool(&block, &lfo->enabled);
    tlv_get_u8(&block, &mode);
    tlv_get_u8(&block, &wave);
    lfo->rate = get_choice(&block, lfo->rate, NOTE_DIV_COUNT, NOTE_DIV_1_8);
    get_u8_clamped(&block, &lfo->depth, 0, 100);
    tlv_get_u8(&block, &lfo->targets);
    lfo->wobble_rate = get_choice(&block, lfo->wobble_rate, NOTE_DIV_STD_COUNT, NOTE_DIV_1_8);
    tlv_get_u8(&block, &lfo->wobble_depth);
    lfo->wobble_reach = get_choice(&block, lfo->wobble_reach, WOBBLE_REACH_COUNT,
                                   WOBBLE_REACH_BOTH);
    get_u8_clamped(&block, &lfo->filter_quarter_octaves, 0, VOICE_LFO_FILTER_QUARTER_OCTAVES_MAX);

    if (mode > LFO_MODE_RETRIG || wave >= LFO_WAVE_COUNT) {
        *lfo = (seq_lfo_t){ .rate = NOTE_DIV_1_8, .wobble_rate = NOTE_DIV_1_8 };
        return;
    }
    lfo->mode = mode;
    lfo->wave = wave;
    lfo->targets &= LFO_TARGETS_ALL;
    lfo->wobble_depth = snap_wob_depth_to_whole_db(lfo->wobble_depth);
}

static void remove_targets_taken_by_lfo1(seq_lfo_t *lfo2, const seq_lfo_t *lfo1)
{
    lfo2->targets &= (uint8_t)~lfo1->targets;
}

static void write_voice_params(tlv_writer_t *w, const voice_params_t *vp)
{
    size_t block = tlv_begin_block(w);
    write_env(w, &vp->eg0);
    write_env(w, &vp->eg1);
    write_filter(w, &vp->filter);
    write_lfo(w, &vp->lfo);
    write_lfo(w, &vp->lfo2);
    tlv_put_u8(w, vp->eg0_authored);
    tlv_put_u8(w, vp->eg1_authored);
    tlv_put_u8(w, vp->filter_authored);
    tlv_put_u8(w, vp->lfo_authored);
    tlv_put_u8(w, vp->lfo2_authored);
    tlv_put_f32(w, vp->amp_trim);
    write_dist(w, &vp->dist);
    tlv_put_u8(w, vp->dist_authored);
    tlv_end_block(w, block);
}

static void read_voice_params(tlv_reader_t *r, voice_params_t *vp)
{
    tlv_reader_t block;
    tlv_get_block(r, &block);
    read_env(&block, &vp->eg0);
    read_env(&block, &vp->eg1);
    read_filter(&block, &vp->filter);
    read_lfo(&block, &vp->lfo);
    read_lfo(&block, &vp->lfo2);
    tlv_get_bool(&block, &vp->eg0_authored);
    tlv_get_bool(&block, &vp->eg1_authored);
    tlv_get_bool(&block, &vp->filter_authored);
    tlv_get_bool(&block, &vp->lfo_authored);
    tlv_get_bool(&block, &vp->lfo2_authored);
    get_f32_clamped(&block, &vp->amp_trim, 0.0f, 1.0f);
    read_dist(&block, &vp->dist);
    tlv_get_bool(&block, &vp->dist_authored);

    remove_targets_taken_by_lfo1(&vp->lfo2, &vp->lfo);
}

static void write_unison(tlv_writer_t *w, const voice_unison_t *unison)
{
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, unison->count);
    tlv_put_u8(w, unison->detune_cents);
    tlv_put_u8(w, unison->spread_pct);
    tlv_put_u8(w, unison->blend_pct);
    tlv_put_u8(w, unison->stereo);
    tlv_put_u8(w, unison->bypass);
    tlv_put_u8(w, unison->shift);
    put_retired_u8(w);
    tlv_put_u8(w, unison->stack);
    tlv_put_u8(w, unison->phase_random);
    tlv_put_u8(w, unison->frame_spread_pct);
    tlv_end_block(w, block);
}

static void read_unison(tlv_reader_t *r, voice_unison_t *unison)
{
    tlv_reader_t block;
    tlv_get_block(r, &block);
    get_u8_clamped(&block, &unison->count, 0, VOICE_UNISON_MAX_COPIES);
    get_u8_clamped(&block, &unison->detune_cents, 0, VOICE_UNISON_MAX_DETUNE);
    get_u8_clamped(&block, &unison->spread_pct, 0, 100);
    get_u8_clamped(&block, &unison->blend_pct, 0, 100);
    get_u8_clamped(&block, &unison->stereo, 0, 1);
    get_u8_clamped(&block, &unison->bypass, 0, 1);
    get_u8_clamped(&block, &unison->shift, 0, VOICE_UNISON_MAX_SHIFT);
    skip_retired_u8(&block);
    get_u8_clamped(&block, &unison->stack, 0, VOICE_UNISON_MAX_STACK);
    get_u8_clamped(&block, &unison->phase_random, 0, 1);
    get_u8_clamped(&block, &unison->frame_spread_pct, 0, VOICE_UNISON_MAX_FRAME_SPREAD);
    unison->interval_unused = 0;
}

#define GLOB_VERSION 7

typedef struct {
    uint16_t bpm;
    float    master_volume;
    bool     quant_enabled;
    uint8_t  quant_root;
    uint8_t  quant_scale;
    seq_drum_engine_t drum_engine;
    fx_state_t fx[FX_BUS_COUNT];
    bool     patches_may_change_bus_fx;
    uint8_t  groups_on_own_bus_mask;
    uint8_t  stop_mode;
    uint8_t  stop_fade_idx;
    bool     silent_start;
    uint8_t  phrase_idx;
    uint8_t  drum_bank;
} staged_glob_t;

static void glob_defaults(staged_glob_t *glob)
{
    memset(glob, 0, sizeof *glob);
    glob->bpm           = SEQ_DEFAULT_BPM;
    glob->master_volume = AMY_FX_MASTER_VOLUME_DEFAULT;
    glob->quant_enabled = SEQ_QUANTIZER_ENABLED_IF_NOT_IN_FILE;
    glob->quant_root    = SEQ_QUANTIZER_ROOT_NOTE_IF_NOT_IN_FILE;
    glob->quant_scale   = SEQ_QUANTIZER_SCALE_IF_NOT_IN_FILE;
    glob->drum_engine   = SEQ_DRUM_ENGINE_DEFAULT;
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) amy_fx_bus_file_defaults(&glob->fx[bus]);
    glob->patches_may_change_bus_fx = AMY_FX_PATCHES_MAY_CHANGE_BUS_FX_DEFAULT;
    glob->groups_on_own_bus_mask = FX_GROUPS_ON_OWN_BUS_MASK_DEFAULT;
    transport_stop_params_t stop;
    transport_stop_file_defaults(&stop);
    glob->stop_mode     = stop.mode;
    glob->stop_fade_idx = stop.fade_idx;
    glob->silent_start  = false;
    glob->phrase_idx    = ui_clock_default_phrase_idx();
    glob->drum_bank     = 0;
}

static uint8_t current_groups_on_own_bus_mask(void)
{
    uint8_t mask = 0;
    for (fx_group_t group = 0; group < FX_GROUP_COUNT; group++) {
        if (fx_group_is_split(group)) mask |= (uint8_t)(1u << group);
    }
    return mask;
}

static void write_fx_bus(tlv_writer_t *w, const fx_state_t *fx)
{
    size_t block = tlv_begin_block(w);
    tlv_put_i8(w, fx->eq_low_db);
    tlv_put_i8(w, fx->eq_mid_db);
    tlv_put_i8(w, fx->eq_high_db);
    tlv_put_u8(w, fx->echo_level_pct);
    tlv_put_u8(w, fx->chorus_level_pct);
    tlv_put_u8(w, fx->reverb_level_pct);
    tlv_put_i16(w, fx->echo_delay_ms);
    tlv_put_i16(w, fx->echo_feedback_pct);
    tlv_put_i16(w, fx->echo_tone_pct);
    tlv_put_u8(w, fx->echo_sync);
    tlv_put_u8(w, fx->echo_div);
    tlv_put_i16(w, fx->reverb_liveness_pct);
    tlv_put_i16(w, fx->reverb_damping_pct);
    tlv_put_i16(w, fx->reverb_xover_hz);
    tlv_put_i16(w, fx->chorus_rate_centihz);
    tlv_put_i16(w, fx->chorus_depth_pct);
    tlv_put_u8(w, fx->bus_dist_stage_mask);
    tlv_put_u8(w, fx->bus_dist_drive);
    tlv_put_u8(w, fx->bus_dist_bits);
    tlv_put_u8(w, fx->bus_dist_rate);
    tlv_put_u8(w, fx->bus_dist_mix_pct);
    tlv_put_u8(w, fx->level_pct);
    tlv_put_i16(w, fx->chorus_delay_samples);
    tlv_end_block(w, block);
}

static void write_glob(tlv_writer_t *w)
{
    size_t section = tlv_begin_section(w, TAG_GLOB, GLOB_VERSION);
    tlv_put_u16(w, sequencer_core_get_bpm());
    tlv_put_f32(w, amy_fx_get_master_volume());
    tlv_put_u8(w, sequencer_core_get_quantizer_enabled());
    tlv_put_u8(w, sequencer_core_get_quantizer_root_note());
    tlv_put_u8(w, sequencer_core_get_quantizer_scale());
    tlv_put_u8(w, sequencer_core_get_drum_engine());
    tlv_put_u8(w, amy_fx_patches_may_change_bus_fx);
    tlv_put_u8(w, current_groups_on_own_bus_mask());
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) write_fx_bus(w, &amy_fx_bus_state[bus]);
    tlv_put_u8(w, transport_stop_get_mode());
    tlv_put_u8(w, transport_stop_get_fade_idx());
    tlv_put_u8(w, sequencer_core_get_silent_preroll());
    tlv_put_u8(w, ui_clock_get_phrase_idx());
    tlv_put_u8(w, sequencer_core_get_drum_bank());
    tlv_end_section(w, section);
}

static void read_fx_bus(tlv_reader_t *r, fx_state_t *fx)
{
    tlv_reader_t block;
    tlv_get_block(r, &block);
    tlv_get_i8(&block, &fx->eq_low_db);
    tlv_get_i8(&block, &fx->eq_mid_db);
    tlv_get_i8(&block, &fx->eq_high_db);
    tlv_get_u8(&block, &fx->echo_level_pct);
    tlv_get_u8(&block, &fx->chorus_level_pct);
    tlv_get_u8(&block, &fx->reverb_level_pct);
    tlv_get_i16(&block, &fx->echo_delay_ms);
    tlv_get_i16(&block, &fx->echo_feedback_pct);
    tlv_get_i16(&block, &fx->echo_tone_pct);
    tlv_get_bool(&block, &fx->echo_sync);
    fx->echo_div = get_choice(&block, fx->echo_div, NOTE_DIV_STD_COUNT, NOTE_DIV_1_8D);
    tlv_get_i16(&block, &fx->reverb_liveness_pct);
    tlv_get_i16(&block, &fx->reverb_damping_pct);
    tlv_get_i16(&block, &fx->reverb_xover_hz);
    tlv_get_i16(&block, &fx->chorus_rate_centihz);
    tlv_get_i16(&block, &fx->chorus_depth_pct);
    tlv_get_u8(&block, &fx->bus_dist_stage_mask);
    fx->bus_dist_stage_mask &= DIST_CLIP | DIST_FOLD | DIST_CRUSH;
    tlv_get_u8(&block, &fx->bus_dist_drive);
    tlv_get_u8(&block, &fx->bus_dist_bits);
    tlv_get_u8(&block, &fx->bus_dist_rate);
    tlv_get_u8(&block, &fx->bus_dist_mix_pct);
    get_u8_clamped(&block, &fx->level_pct, 0, FX_BUS_LEVEL_MAX_PCT);
    tlv_get_i16(&block, &fx->chorus_delay_samples);
    if (fx->chorus_delay_samples != FX_PARAM_UNSET) {
        fx->chorus_delay_samples = (int16_t)SEQ_CLAMP_INT(fx->chorus_delay_samples, FX_CHORUS_DELAY_MIN_SAMPLES,
                                                          FX_CHORUS_DELAY_MAX_SAMPLES);
    }
}

static void read_glob(tlv_reader_t *section, staged_glob_t *glob)
{
    glob_defaults(glob);
    tlv_get_u16(section, &glob->bpm);
    tlv_get_f32(section, &glob->master_volume);
    tlv_get_bool(section, &glob->quant_enabled);
    tlv_get_u8(section, &glob->quant_root);
    tlv_get_u8(section, &glob->quant_scale);
    glob->drum_engine = get_choice(section, glob->drum_engine, SEQ_DRUM_ENGINE_COUNT, SEQ_DRUM_SYNTH);
    tlv_get_bool(section, &glob->patches_may_change_bus_fx);
    tlv_get_u8(section, &glob->groups_on_own_bus_mask);
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) read_fx_bus(section, &glob->fx[bus]);
    get_u8_clamped(section, &glob->stop_mode, 0, TSTOP_MODE_COUNT - 1);
    get_u8_clamped(section, &glob->stop_fade_idx, 0, TSTOP_FADE_COUNT - 1);
    tlv_get_bool(section, &glob->silent_start);
    get_u8_clamped(section, &glob->phrase_idx, 0, UI_CLOCK_PHRASE_COUNT - 1);
    tlv_get_u8(section, &glob->drum_bank);
}

static void set_groups_on_own_bus(uint8_t groups_on_own_bus_mask)
{
    for (fx_group_t group = 0; group < FX_GROUP_COUNT; group++) {
        fx_group_store_split(group, (groups_on_own_bus_mask & (1u << group)) != 0);
    }
}

static void apply_all_fx(const staged_glob_t *glob)
{
    memcpy(amy_fx_bus_state, glob->fx, sizeof amy_fx_bus_state);
    amy_fx_set_master_volume(glob->master_volume);
    amy_fx_apply_routing();
}

static void apply_bounced_sources_fx(const staged_glob_t *glob)
{
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) {
        if (bus != FX_BUS_CLIPS) amy_fx_bus_state[bus] = glob->fx[bus];
    }
    amy_fx_apply_bounced_sources_routing();
}

static void apply_glob(const staged_glob_t *glob, apply_scope_t scope)
{
    /* Not on an undo, even with the running tempo: it restarts every stretched clip. */
    if (scope == APPLY_ALL) sequencer_core_set_bpm(glob->bpm);
    sequencer_core_set_quantizer_enabled(glob->quant_enabled);
    sequencer_core_set_quantizer_root_note(glob->quant_root);
    sequencer_core_set_quantizer_scale(glob->quant_scale);
    sequencer_core_set_drum_engine(glob->drum_engine);
    sequencer_core_restore_drum_bank(glob->drum_bank);
    if (scope == APPLY_ALL) {
        amy_fx_patches_may_change_bus_fx = glob->patches_may_change_bus_fx;
        transport_stop_set_mode(glob->stop_mode);
        transport_stop_set_fade_idx(glob->stop_fade_idx);
        sequencer_core_set_silent_preroll(glob->silent_start);
        ui_clock_set_phrase_idx(glob->phrase_idx);
        apply_all_fx(glob);
    } else {
        apply_bounced_sources_fx(glob);
    }
}

#define LAYR_VERSION 27

static void write_layer_head(tlv_writer_t *w, const seq_layer_t *layer)
{
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, layer->type);
    tlv_put_u8(w, layer->num_steps);
    tlv_put_u16(w, layer->patch);
    tlv_put_u32(w, layer->synth_flags);
    tlv_put_u8(w, layer->num_voices);
    tlv_put_u8(w, layer->chord_mode);
    tlv_put_u8(w, layer->chord_root);
    tlv_put_u8(w, layer->chord_type);
    tlv_put_u8(w, layer->swing_pct);
    tlv_end_block(w, block);
}

static void write_layer_track(tlv_writer_t *w, const seq_layer_t *layer, int track)
{
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, layer->track_base_note[track]);
    tlv_put_u16(w, layer->track_patch[track]);
    tlv_put_u16(w, layer->track_pcm_preset[track]);
    tlv_put_u8(w, layer->track_pcm_mode[track]);
    write_unison(w, &layer->track_unison[track]);
    tlv_put_u8(w, layer->loops_per_play[track]);
    tlv_put_u8(w, layer->mute[track]);
    tlv_put_u8(w, layer->solo[track]);
    tlv_put_u8(w, layer->follow[track]);
    tlv_put_u8(w, layer->track_wt_frame[track]);
    write_voice_params(w, &layer->track_vp[track]);
    tlv_end_block(w, block);
}

static void write_layer_steps(tlv_writer_t *w, const seq_layer_t *layer)
{
    size_t block = tlv_begin_block(w);
    tlv_put_bytes(w, layer->grid,                   sizeof layer->grid);
    tlv_put_bytes(w, layer->step_note,              sizeof layer->step_note);
    tlv_put_bytes(w, layer->step_pitch_ofs,         sizeof layer->step_pitch_ofs);
    tlv_put_bytes(w, layer->step_prob,              sizeof layer->step_prob);
    tlv_put_bytes(w, layer->step_ratchet,           sizeof layer->step_ratchet);
    tlv_put_bytes(w, layer->step_every_n_loops,     sizeof layer->step_every_n_loops);
    tlv_put_bytes(w, layer->step_needs_prev_passed, sizeof layer->step_needs_prev_passed);
    tlv_put_bytes(w, layer->step_transform,         sizeof layer->step_transform);
    tlv_put_bytes(w, layer->step_quant_bypass,      sizeof layer->step_quant_bypass);
    tlv_put_bytes(w, layer->step_nudge,             sizeof layer->step_nudge);
    tlv_put_bytes(w, layer->step_wt_frame,          sizeof layer->step_wt_frame);
    tlv_put_bytes(w, layer->step_velocity_adj,      sizeof layer->step_velocity_adj);
    tlv_put_bytes(w, layer->step_ratchet_taper,     sizeof layer->step_ratchet_taper);
    tlv_put_bytes(w, layer->step_ratchet_hit,       sizeof layer->step_ratchet_hit);
    tlv_end_block(w, block);
}

static void write_layer_tail(tlv_writer_t *w, const seq_layer_t *layer)
{
    size_t block = tlv_begin_block(w);
    tlv_put_u16(w, layer->gate_pct);
    tlv_put_u16(w, layer->portamento_ms);
    tlv_put_u8(w, layer->groove_pct);
    tlv_put_u8(w, layer->fm_algo_override);
    for (int track = 0; track < SEQ_MAX_TRACKS; track++) tlv_put_u8(w, layer->vp_source[track]);
    write_voice_params(w, &layer->layer_vp);
    tlv_put_u8(w, layer->patch_scope);
    tlv_put_u8(w, layer->num_tracks);
    tlv_end_block(w, block);
}

static void write_layer(tlv_writer_t *w, const seq_layer_t *layer)
{
    size_t section = tlv_begin_section(w, TAG_LAYR, LAYR_VERSION);
    write_layer_head(w, layer);
    for (int track = 0; track < SEQ_MAX_TRACKS; track++) write_layer_track(w, layer, track);
    write_layer_steps(w, layer);
    write_layer_tail(w, layer);
    tlv_end_section(w, section);
}

static seq_layer_type_t get_layer_type(tlv_reader_t *r, seq_layer_type_t if_missing)
{
    return get_choice(r, if_missing, SEQ_LAYER_TYPE_COUNT, SEQ_LAYER_MELODIC);
}

static seq_layer_type_t peek_layer_type(tlv_reader_t section)
{
    tlv_reader_t head;
    tlv_get_block(&section, &head);
    return get_layer_type(&head, SEQ_LAYER_DRUM);
}

/* read_layer_*() must range-check: sequencer_core_import_layer() copies the fields unchecked. */
static void read_layer_head(tlv_reader_t *section, seq_layer_t *layer)
{
    tlv_reader_t block;
    tlv_get_block(section, &block);
    layer->type = get_layer_type(&block, layer->type);
    tlv_get_u8(&block, &layer->num_steps);
    if (layer->num_steps != SEQ_MAX_STEPS) layer->num_steps = SEQ_STEPS_DEFAULT;
    get_patch(&block, &layer->patch);
    tlv_get_u32(&block, &layer->synth_flags);
    get_u8_clamped(&block, &layer->num_voices, 1, MAX_VOICES_PER_INSTRUMENT);
    tlv_get_bool(&block, &layer->chord_mode);
    tlv_get_u8(&block, &layer->chord_root);
    layer->chord_type = get_choice(&block, layer->chord_type, CHORD_TYPE_COUNT, CHORD_MAJ);
    get_u8_clamped(&block, &layer->swing_pct, 0, SEQ_SWING_PCT_MAX);
}

static uint8_t frame_or_unset_if_invalid(uint8_t frame)
{
    return frame <= SEQ_WT_FRAME_LAST ? frame : SEQ_WT_FRAME_UNSET;
}

static void read_layer_track(tlv_reader_t *section, seq_layer_t *layer, int track)
{
    tlv_reader_t block;
    tlv_get_block(section, &block);
    tlv_get_u8(&block, &layer->track_base_note[track]);
    get_patch(&block, &layer->track_patch[track]);
    tlv_get_u16(&block, &layer->track_pcm_preset[track]);
    tlv_get_u8(&block, &layer->track_pcm_mode[track]);
    read_unison(&block, &layer->track_unison[track]);
    tlv_get_u8(&block, &layer->loops_per_play[track]);
    tlv_get_bool(&block, &layer->mute[track]);
    tlv_get_bool(&block, &layer->solo[track]);
    layer->follow[track] = get_choice(&block, layer->follow[track], SEQ_FOLLOW_COUNT, SEQ_FOLLOW_CHORD);
    tlv_get_u8(&block, &layer->track_wt_frame[track]);
    layer->track_wt_frame[track] = frame_or_unset_if_invalid(layer->track_wt_frame[track]);
    read_voice_params(&block, &layer->track_vp[track]);
}

static void validate_ratchet_hits(seq_ratchet_hit_t hits[SEQ_MAX_RATCHET], uint8_t *ratchet)
{
    uint8_t used = 0;
    while (used < SEQ_MAX_RATCHET && (hits[used] & SEQ_RATCHET_HIT_USED)) used++;
    if (used == 0) return;
    if (sequencer_core_ratchet_hits_valid(hits, used)) {
        *ratchet = used;
    } else {
        memset(hits, 0, SEQ_MAX_RATCHET);
    }
}

static void validate_step(seq_layer_t *layer, int track, int step)
{
    uint8_t *prob      = &layer->step_prob[track][step];
    uint8_t *ratchet   = &layer->step_ratchet[track][step];
    uint8_t *every     = &layer->step_every_n_loops[track][step];
    uint8_t *prev      = &layer->step_needs_prev_passed[track][step];
    uint8_t *transform = &layer->step_transform[track][step];
    uint8_t *bypass    = &layer->step_quant_bypass[track][step];
    uint8_t *frame     = &layer->step_wt_frame[track][step];

    *prob    = SEQ_CLAMP_U8(*prob, 0, 100);
    *ratchet = SEQ_CLAMP_U8(*ratchet, 1, SEQ_MAX_RATCHET);
    *every   = SEQ_CLAMP_U8(*every, 1, SEQ_STEP_EVERY_N_LOOPS_MAX);
    *prev    = *prev != 0;
    if (*transform >= SEQ_STEP_TRANSFORM_COUNT) *transform = SEQ_STEP_TRANSFORM_NONE;
    *bypass  = *bypass != 0;
    *frame   = frame_or_unset_if_invalid(*frame);
    validate_ratchet_hits(layer->step_ratchet_hit[track][step], ratchet);
}

static void read_layer_steps(tlv_reader_t *section, seq_layer_t *layer)
{
    tlv_reader_t block;
    tlv_get_block(section, &block);
    get_bool_array(&block, &layer->grid[0][0],           sizeof layer->grid);
    tlv_get_bytes(&block, layer->step_note,              sizeof layer->step_note);
    tlv_get_bytes(&block, layer->step_pitch_ofs,         sizeof layer->step_pitch_ofs);
    tlv_get_bytes(&block, layer->step_prob,              sizeof layer->step_prob);
    tlv_get_bytes(&block, layer->step_ratchet,           sizeof layer->step_ratchet);
    tlv_get_bytes(&block, layer->step_every_n_loops,     sizeof layer->step_every_n_loops);
    tlv_get_bytes(&block, layer->step_needs_prev_passed, sizeof layer->step_needs_prev_passed);
    tlv_get_bytes(&block, layer->step_transform,         sizeof layer->step_transform);
    tlv_get_bytes(&block, layer->step_quant_bypass,      sizeof layer->step_quant_bypass);
    tlv_get_bytes(&block, layer->step_nudge,             sizeof layer->step_nudge);
    tlv_get_bytes(&block, layer->step_wt_frame,          sizeof layer->step_wt_frame);
    tlv_get_bytes(&block, layer->step_velocity_adj,      sizeof layer->step_velocity_adj);
    tlv_get_bytes(&block, layer->step_ratchet_taper,     sizeof layer->step_ratchet_taper);
    tlv_get_bytes(&block, layer->step_ratchet_hit,       sizeof layer->step_ratchet_hit);

    for (int track = 0; track < SEQ_MAX_TRACKS; track++) {
        for (int step = 0; step < SEQ_MAX_STEPS; step++) validate_step(layer, track, step);
    }
}

static void read_layer_tail(tlv_reader_t *section, seq_layer_t *layer)
{
    tlv_reader_t block;
    tlv_get_block(section, &block);
    tlv_get_u16(&block, &layer->gate_pct);
    if (layer->gate_pct != SEQ_GATE_HOLD) {
        layer->gate_pct = SEQ_CLAMP_U16(layer->gate_pct, SEQ_GATE_PCT_MIN, SEQ_GATE_PCT_MAX);
    }
    get_u16_clamped(&block, &layer->portamento_ms, 0, SEQ_MELODIC_PORTAMENTO_MAX_MS);
    get_u8_clamped(&block, &layer->groove_pct, 0, 100);
    tlv_get_u8(&block, &layer->fm_algo_override);
    if (layer->fm_algo_override >= amy_num_algorithms) layer->fm_algo_override = SEQ_FM_ALGO_FROM_PATCH;
    for (int track = 0; track < SEQ_MAX_TRACKS; track++) {
        layer->vp_source[track] = get_choice(&block, layer->vp_source[track], SEQ_VP_SRC_COUNT,
                                             SEQ_VP_SRC_TRACK);
    }
    read_voice_params(&block, &layer->layer_vp);
    layer->patch_scope = get_choice(&block, layer->patch_scope, SEQ_PATCH_SCOPE_COUNT,
                                    SEQ_PATCH_SCOPE_LAYER);
    get_u8_clamped(&block, &layer->num_tracks, SEQ_TRACKS_DEFAULT, SEQ_MAX_TRACKS);
}

static uint8_t playable_note(const seq_layer_t *layer, uint8_t note)
{
    if (layer->type == SEQ_LAYER_MELODIC && SEQ_NOTE_IS_CHORD_SLOT(note)) return note;
    return SEQ_CLAMP_U8(note, SEQ_MELODIC_NOTE_MIN, SEQ_MELODIC_NOTE_MAX);
}

static void make_notes_playable(seq_layer_t *layer)
{
    for (int track = 0; track < SEQ_MAX_TRACKS; track++) {
        layer->track_base_note[track] = playable_note(layer, layer->track_base_note[track]);
        for (int step = 0; step < SEQ_MAX_STEPS; step++) {
            layer->step_note[track][step] = playable_note(layer, layer->step_note[track][step]);
        }
    }
}

static void reset_melodic_only_settings(seq_layer_t *layer)
{
    for (int track = 0; track < SEQ_MAX_TRACKS; track++) layer->vp_source[track] = SEQ_VP_SRC_TRACK;
    layer->patch_scope = SEQ_PATCH_SCOPE_LAYER;
}

static void copy_layer_patch_to_tracks(seq_layer_t *layer)
{
    for (int track = 0; track < SEQ_MAX_TRACKS; track++) layer->track_patch[track] = layer->patch;
}

static void read_layer(tlv_reader_t *section, seq_layer_t *layer)
{
    seq_layer_file_defaults(peek_layer_type(*section), layer);
    read_layer_head(section, layer);
    for (int track = 0; track < SEQ_MAX_TRACKS; track++) read_layer_track(section, layer, track);
    read_layer_steps(section, layer);
    read_layer_tail(section, layer);

    make_notes_playable(layer);
    if (layer->type != SEQ_LAYER_MELODIC) {
        reset_melodic_only_settings(layer);
    } else if (layer->patch_scope == SEQ_PATCH_SCOPE_LAYER) {
        copy_layer_patch_to_tracks(layer);
    }
}

#define ARP_VERSION 18

typedef struct {
    arp_params_t arp;
    bool         solo;
} staged_arp_t;

static void arp_section_defaults(staged_arp_t *staged)
{
    arp_params_file_defaults(&staged->arp);
    staged->solo = false;
}

static void write_arp(tlv_writer_t *w)
{
    voice_params_t vp;
    arp_get_voice_params(&vp);
    voice_unison_t unison;
    arp_get_unison(&unison);

    size_t section = tlv_begin_section(w, TAG_ARP, ARP_VERSION);
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, arp_get_enabled());
    tlv_put_u16(w, arp_get_patch());
    tlv_put_u8(w, arp_get_direction());
    tlv_put_u8(w, arp_get_octaves());
    tlv_put_u8(w, arp_get_rate());
    tlv_put_u8(w, arp_get_gate_pct());
    tlv_put_u8(w, arp_get_scale());
    tlv_put_u8(w, arp_get_root_note());
    tlv_put_u16(w, arp_get_portamento_ms());
    tlv_put_f32(w, vp.amp_trim);
    for (uint8_t slot = 0; slot < ARP_MAX_SLOTS; slot++) tlv_put_i16(w, arp_get_slot(slot));
    write_env(w, &vp.eg0);
    write_env(w, &vp.eg1);
    write_filter(w, &vp.filter);
    write_lfo(w, &vp.lfo);
    write_lfo(w, &vp.lfo2);
    tlv_put_u8(w, vp.lfo2_authored);
    tlv_put_u8(w, arp_get_quant_mode());
    write_dist(w, &vp.dist);
    tlv_put_u8(w, arp_get_muted());
    tlv_put_u8(w, sequencer_core_get_arp_solo());
    write_unison(w, &unison);
    tlv_put_u8(w, arp_get_loops_per_play());
    tlv_put_u8(w, vp.eg0_authored);
    tlv_put_u8(w, vp.eg1_authored);
    tlv_put_u8(w, vp.filter_authored);
    tlv_put_u8(w, vp.lfo_authored);
    tlv_put_u8(w, vp.dist_authored);
    tlv_end_block(w, block);
    tlv_end_section(w, section);
}

static void assume_authored_if_file_lacks_the_flags(arp_params_t *arp)
{
    arp->vp.eg0_authored    = true;
    arp->vp.eg1_authored    = true;
    arp->vp.filter_authored = true;
    arp->vp.lfo_authored    = true;
    arp->vp.dist_authored   = true;
}

static void read_arp(tlv_reader_t *section, staged_arp_t *staged)
{
    arp_section_defaults(staged);
    arp_params_t *arp = &staged->arp;
    assume_authored_if_file_lacks_the_flags(arp);

    tlv_reader_t block;
    tlv_get_block(section, &block);
    tlv_get_bool(&block, &arp->enabled);
    get_patch(&block, &arp->patch);
    arp->dir = get_choice(&block, arp->dir, ARP_DIR_COUNT, ARP_UP);
    get_u8_clamped(&block, &arp->octaves, 1, ARP_OCT_MAX);
    arp->rate = get_choice(&block, arp->rate, NOTE_DIV_STD_COUNT, NOTE_DIV_1_4);
    get_u8_clamped(&block, &arp->gate_pct, ARP_GATE_PCT_MIN, ARP_GATE_PCT_MAX);
    arp->scale_index = get_choice(&block, arp->scale_index, QUANTIZER_SCALE_COUNT, 0);
    tlv_get_u8(&block, &arp->root_note);
    get_u16_clamped(&block, &arp->portamento_ms, 0, ARP_PORTAMENTO_MAX_MS);
    get_f32_clamped(&block, &arp->vp.amp_trim, 0.0f, 1.0f);
    for (int i = 0; i < ARP_MAX_SLOTS; i++) {
        tlv_get_i16(&block, &arp->slots[i]);
        if (arp->slots[i] < ARP_SLOT_REST || arp->slots[i] > MIDI_NOTE_MAX) arp->slots[i] = ARP_SLOT_EMPTY;
    }
    read_env(&block, &arp->vp.eg0);
    read_env(&block, &arp->vp.eg1);
    read_filter(&block, &arp->vp.filter);
    read_lfo(&block, &arp->vp.lfo);
    read_lfo(&block, &arp->vp.lfo2);
    remove_targets_taken_by_lfo1(&arp->vp.lfo2, &arp->vp.lfo);
    tlv_get_bool(&block, &arp->vp.lfo2_authored);
    arp->quant_mode = get_choice(&block, arp->quant_mode, ARP_QUANT_COUNT, ARP_QUANT_CHORD);
    read_dist(&block, &arp->vp.dist);
    tlv_get_bool(&block, &arp->muted);
    tlv_get_bool(&block, &staged->solo);
    read_unison(&block, &arp->unison);
    tlv_get_u8(&block, &arp->loops_per_play);
    arp->loops_per_play = seq_round_down_loops_per_play(arp->loops_per_play);
    tlv_get_bool(&block, &arp->vp.eg0_authored);
    tlv_get_bool(&block, &arp->vp.eg1_authored);
    tlv_get_bool(&block, &arp->vp.filter_authored);
    tlv_get_bool(&block, &arp->vp.lfo_authored);
    tlv_get_bool(&block, &arp->vp.dist_authored);
}

static void apply_arp(const staged_arp_t *staged)
{
    const arp_params_t *arp = &staged->arp;
    arp_set_patch(arp->patch);
    arp_set_unison(&arp->unison);
    arp_set_direction(arp->dir);
    arp_set_octaves(arp->octaves);
    arp_set_loops_per_play(arp->loops_per_play);
    arp_set_rate(arp->rate);
    arp_set_gate_pct(arp->gate_pct);
    arp_set_scale(arp->scale_index);
    arp_set_root_note(arp->root_note);
    arp_set_quant_mode(arp->quant_mode);
    arp_set_portamento_ms(arp->portamento_ms);
    for (uint8_t slot = 0; slot < ARP_MAX_SLOTS; slot++) arp_set_slot(slot, arp->slots[slot]);
    arp_set_voice_params(&arp->vp);
    arp_set_enabled(arp->enabled);
    arp_set_muted(arp->muted);
    sequencer_core_set_arp_solo(staged->solo);
}

#define DROP_VERSION 5

typedef struct {
    drop_params_t drop;
    bool          solo[DROP_VOICE_COUNT];
} staged_drop_t;

static void drop_section_defaults(staged_drop_t *staged)
{
    drop_params_file_defaults(&staged->drop);
    memset(staged->solo, 0, sizeof staged->solo);
}

static void write_drop_seg(tlv_writer_t *w, const drop_seg_t *seg)
{
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, seg->col);
    tlv_put_u8(w, seg->row);
    tlv_put_u8(w, seg->angle_index);
    tlv_put_u8(w, seg->type);
    tlv_put_u8(w, seg->split_left_percent);
    tlv_put_i8(w, seg->pitch_ofs);
    tlv_put_i8(w, seg->vel_adj_pct);
    tlv_end_block(w, block);
}

static void write_drop_loop(tlv_writer_t *w)
{
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, drop_get_enabled());
    tlv_put_u8(w, drop_get_rate());
    tlv_put_u8(w, drop_get_loop_bars());
    tlv_put_u8(w, drop_get_degrees_per_row());
    tlv_put_u32(w, drop_get_seed());
    tlv_put_u8(w, drop_get_seed_frozen());
    tlv_put_u8(w, drop_get_scale());
    tlv_put_u8(w, drop_get_root_note());
    tlv_put_u8(w, drop_get_sub_root_note());
    tlv_put_u8(w, drop_get_quant_mode());
    tlv_put_u8(w, drop_get_seg_count());
    for (uint8_t i = 0; i < DROP_SEG_MAX; i++) {
        drop_seg_t seg_or_zeros = { 0 };
        (void)drop_get_seg(i, &seg_or_zeros);
        write_drop_seg(w, &seg_or_zeros);
    }
    uint8_t jackpot_map[DROP_JACKPOT_BYTES];
    drop_jackpot_get_map(jackpot_map);
    tlv_put_bytes(w, jackpot_map, sizeof jackpot_map);
    tlv_put_u8(w, drop_get_bounce_q8());
    tlv_put_u8(w, drop_get_impact_polyphony());
    tlv_end_block(w, block);
}

static void write_drop_voice(tlv_writer_t *w, drop_voice_id_t which)
{
    voice_params_t vp;
    drop_get_voice_params(which, &vp);
    voice_unison_t unison;
    drop_get_unison(which, &unison);

    size_t block = tlv_begin_block(w);
    tlv_put_u16(w, drop_get_patch(which));
    tlv_put_u16(w, drop_get_portamento_ms(which));
    write_voice_params(w, &vp);
    write_unison(w, &unison);
    tlv_put_u8(w, drop_get_muted(which));
    tlv_put_u8(w, sequencer_core_get_drop_solo(which));
    tlv_put_u8(w, drop_get_gate_pct(which));
    tlv_end_block(w, block);
}

static void write_drop(tlv_writer_t *w)
{
    size_t section = tlv_begin_section(w, TAG_DROP, DROP_VERSION);
    write_drop_loop(w);
    for (drop_voice_id_t which = 0; which < DROP_VOICE_COUNT; which++) write_drop_voice(w, which);
    tlv_end_section(w, section);
}

static void read_drop_seg(tlv_reader_t *r, drop_seg_t *seg)
{
    tlv_reader_t block;
    tlv_get_block(r, &block);
    tlv_get_u8(&block, &seg->col);
    tlv_get_u8(&block, &seg->row);
    get_u8_clamped(&block, &seg->angle_index, 0, DROP_SEG_ANGLES - 1);
    get_u8_clamped(&block, &seg->type, 0, DROP_SEG_TYPE_COUNT - 1);
    get_u8_clamped(&block, &seg->split_left_percent, 0, 100);
    get_i8_clamped(&block, &seg->pitch_ofs, -SEQ_STEP_PITCH_OFS_MAX, SEQ_STEP_PITCH_OFS_MAX);
    get_i8_clamped(&block, &seg->vel_adj_pct, -SEQ_STEP_VEL_ADJ_PCT_MAX, SEQ_STEP_VEL_ADJ_PCT_MAX);
}

static void read_drop_loop(tlv_reader_t *section, drop_params_t *drop)
{
    tlv_reader_t block;
    tlv_get_block(section, &block);
    tlv_get_bool(&block, &drop->enabled);
    drop->rate = get_choice(&block, drop->rate, NOTE_DIV_STD_COUNT, NOTE_DIV_1_4);
    get_u8_clamped(&block, &drop->loop_bars, 1, DROP_LOOP_BARS_MAX);
    get_u8_clamped(&block, &drop->degrees_per_row, 1, DROP_DEGREES_PER_ROW_MAX);
    tlv_get_u32(&block, &drop->seed);
    tlv_get_bool(&block, &drop->seed_frozen);
    drop->scale_index = get_choice(&block, drop->scale_index, QUANTIZER_SCALE_COUNT, 0);
    get_u8_clamped(&block, &drop->root_note, 0, MIDI_NOTE_MAX);
    get_u8_clamped(&block, &drop->sub_root_note, 0, MIDI_NOTE_MAX);
    drop->quant_mode = get_choice(&block, drop->quant_mode, ARP_QUANT_COUNT, ARP_QUANT_CHORD);
    get_u8_clamped(&block, &drop->seg_count, 0, DROP_SEG_MAX);
    for (uint8_t i = 0; i < DROP_SEG_MAX; i++) read_drop_seg(&block, &drop->segs[i]);
    tlv_get_bytes(&block, drop->jackpot, sizeof drop->jackpot);
    get_u8_clamped(&block, &drop->bounce_q8, DROP_BOUNCE_MIN_Q8, DROP_BOUNCE_MAX_Q8);
    get_u8_clamped(&block, &drop->impact_polyphony, 1, DROP_IMPACT_POLYPHONY_MAX);
}

static void read_drop_voice(tlv_reader_t *section, drop_voice_params_t *voice, bool *solo)
{
    tlv_reader_t block;
    tlv_get_block(section, &block);
    get_patch(&block, &voice->patch);
    get_u16_clamped(&block, &voice->portamento_ms, 0, DROP_PORTAMENTO_MAX_MS);
    read_voice_params(&block, &voice->vp);
    read_unison(&block, &voice->unison);
    tlv_get_bool(&block, &voice->muted);
    tlv_get_bool(&block, solo);
    get_u8_clamped(&block, &voice->gate_pct, DROP_GATE_PCT_MIN, DROP_GATE_PCT_MAX);
}

static void read_drop(tlv_reader_t *section, staged_drop_t *staged)
{
    drop_section_defaults(staged);
    read_drop_loop(section, &staged->drop);
    for (uint8_t i = 0; i < DROP_VOICE_COUNT; i++) {
        read_drop_voice(section, &staged->drop.voice[i], &staged->solo[i]);
    }
}

static void replace_drop_segs(const drop_seg_t *segs, uint8_t count)
{
    for (uint8_t remaining = drop_get_seg_count(); remaining > 0; remaining--) {
        drop_seg_t last;
        if (drop_get_seg((uint8_t)(remaining - 1), &last)) drop_remove_seg(last.col, last.row);
    }
    for (uint8_t i = 0; i < count; i++) (void)drop_set_seg(&segs[i]);
}

static void apply_drop(const staged_drop_t *staged)
{
    const drop_params_t *drop = &staged->drop;
    drop_set_impact_polyphony(drop->impact_polyphony);
    for (drop_voice_id_t which = 0; which < DROP_VOICE_COUNT; which++) {
        const drop_voice_params_t *voice = &drop->voice[which];
        drop_set_voice(which, voice->patch, voice->portamento_ms, &voice->vp, &voice->unison);
    }
    drop_set_rate(drop->rate);
    drop_set_loop_bars(drop->loop_bars);
    drop_set_degrees_per_row(drop->degrees_per_row);
    drop_set_bounce_q8(drop->bounce_q8);
    for (drop_voice_id_t which = 0; which < DROP_VOICE_COUNT; which++) {
        drop_set_gate_pct(which, drop->voice[which].gate_pct);
    }
    drop_set_seed(drop->seed);
    drop_set_seed_frozen(drop->seed_frozen);
    drop_set_scale(drop->scale_index);
    drop_set_root_note(drop->root_note);
    drop_set_sub_root_note(drop->sub_root_note);
    drop_set_quant_mode(drop->quant_mode);
    replace_drop_segs(drop->segs, drop->seg_count);
    drop_jackpot_set_map(drop->jackpot);
    drop_set_enabled(drop->enabled);
    for (drop_voice_id_t which = 0; which < DROP_VOICE_COUNT; which++) {
        drop_set_muted(which, drop->voice[which].muted);
        sequencer_core_set_drop_solo(which, staged->solo[which]);
    }
}

#define DRON_VERSION 8

static void write_drone(tlv_writer_t *w)
{
    voice_unison_t unison;
    drone_get_unison(&unison);
    voice_params_t vp;
    drone_get_voice_params(&vp);

    size_t section = tlv_begin_section(w, TAG_DRON, DRON_VERSION);
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, drone_get_enabled());
    tlv_put_u8(w, drone_get_chord());
    tlv_put_u8(w, drone_get_root_note());
    tlv_put_u16(w, drone_get_patch());
    tlv_put_f32(w, drone_get_amp_peak());
    tlv_put_f32(w, drone_get_duck_depth());
    tlv_put_u8(w, drone_get_rate());
    tlv_put_u8(w, drone_get_sub_enabled());
    tlv_put_i8(w, drone_get_sub_interval());
    tlv_put_f32(w, drone_get_gate_fraction());
    tlv_put_u8(w, drone_get_swing_pct());
    tlv_put_f32(w, drone_get_cutoff_dip_depth());
    tlv_put_u8(w, drone_get_pattern());
    tlv_put_u8(w, drone_get_follow());
    write_unison(w, &unison);
    tlv_put_u8(w, drone_get_stutter());
    tlv_end_block(w, block);
    write_voice_params(w, &vp);
    tlv_end_section(w, section);
}

static void read_drone(tlv_reader_t *section, drone_params_t *drone)
{
    drone_params_file_defaults(drone);

    tlv_reader_t block;
    tlv_get_block(section, &block);
    tlv_get_bool(&block, &drone->enabled);
    drone->chord = get_choice(&block, drone->chord, CHORD_TYPE_COUNT, CHORD_MAJ);
    tlv_get_u8(&block, &drone->root_note);
    get_patch(&block, &drone->patch);
    get_f32_clamped(&block, &drone->amp_peak, 0.0f, 1.0f);
    get_f32_clamped(&block, &drone->duck_depth, 0.0f, 1.0f);
    drone->rate = get_choice(&block, drone->rate, NOTE_DIV_STD_COUNT, NOTE_DIV_1_4);
    tlv_get_bool(&block, &drone->sub_enabled);
    get_i8_clamped(&block, &drone->sub_interval, DRONE_SUB_INTERVAL_MIN, DRONE_SUB_INTERVAL_MAX);
    get_f32_clamped(&block, &drone->gate_fraction, DRONE_GATE_FRACTION_MIN, DRONE_GATE_FRACTION_MAX);
    get_u8_clamped(&block, &drone->swing_pct, 0, DRONE_SWING_PCT_MAX);
    get_f32_clamped(&block, &drone->cutoff_dip_depth, 0.0f, 1.0f);
    drone->pattern = get_choice(&block, drone->pattern, DRONE_PAT_COUNT, DRONE_PAT_FULL);
    drone->follow = get_choice(&block, drone->follow, DRONE_FOLLOW_COUNT, DRONE_FOLLOW_OFF);
    read_unison(&block, &drone->unison);
    tlv_get_bool(&block, &drone->stutter);
    read_voice_params(section, &drone->vp);
}

static void apply_drone(const drone_params_t *drone)
{
    drone_set_chord(drone->chord);
    drone_set_root_note(drone->root_note);
    const bool keep_current_patch = drone_cannot_play_patch(drone->patch);
    if (!keep_current_patch) drone_set_patch(drone->patch);
    drone_set_amp_peak(drone->amp_peak);
    drone_set_duck_depth(drone->duck_depth);
    drone_set_rate(drone->rate);
    drone_set_sub_interval(drone->sub_interval);
    drone_set_sub_enabled(drone->sub_enabled);
    drone_set_gate_fraction(drone->gate_fraction);
    drone_set_swing_pct(drone->swing_pct);
    drone_set_cutoff_dip_depth(drone->cutoff_dip_depth);
    drone_set_pattern(drone->pattern);
    drone_set_follow(drone->follow);
    drone_set_unison(&drone->unison);
    drone_set_voice_params(&drone->vp);
    drone_set_stutter(drone->stutter);
    drone_set_enabled(drone->enabled);
}

#define CLIP_VERSION 3

typedef struct {
    clip_bounce_settings_t bounce_settings;
    clip_player_params_t   slots[CLIP_SLOT_COUNT];
} staged_clip_t;

static void clip_section_defaults(staged_clip_t *clip)
{
    clip_bounce_settings_default(&clip->bounce_settings);
    for (uint8_t slot = 0; slot < CLIP_SLOT_COUNT; slot++) clip_player_params_default(&clip->slots[slot]);
}

static void write_clip_slot(tlv_writer_t *w, uint8_t slot)
{
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, clip_player_get_level(slot));
    tlv_put_u8(w, clip_player_get_tempo_mode(slot));
    tlv_end_block(w, block);
}

static void write_clip(tlv_writer_t *w)
{
    clip_bounce_settings_t shape;
    clip_bounce_get_settings(&shape);

    size_t section = tlv_begin_section(w, TAG_CLIP, CLIP_VERSION);
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, shape.max_bars);
    tlv_put_u8(w, shape.stereo);
    tlv_put_u8(w, shape.tail);
    tlv_put_u8(w, CLIP_SLOT_COUNT);
    for (uint8_t slot = 0; slot < CLIP_SLOT_COUNT; slot++) write_clip_slot(w, slot);
    tlv_put_u8(w, shape.sources_after);
    tlv_end_block(w, block);
    tlv_end_section(w, section);
}

static void read_clip_slot(tlv_reader_t *r, clip_player_params_t *slot)
{
    tlv_reader_t block;
    tlv_get_block(r, &block);
    get_u8_clamped(&block, &slot->level_pct, 0, 100);
    slot->tempo_mode = get_choice(&block, slot->tempo_mode, CLIP_TEMPO_COUNT, CLIP_TEMPO_STRETCH);
}

static void skip_block(tlv_reader_t *r)
{
    tlv_reader_t ignored;
    tlv_get_block(r, &ignored);
}

static void read_clip(tlv_reader_t *section, staged_clip_t *clip)
{
    clip_section_defaults(clip);
    clip_bounce_settings_t *shape = &clip->bounce_settings;

    tlv_reader_t block;
    tlv_get_block(section, &block);
    tlv_get_u8(&block, &shape->max_bars);
    tlv_get_bool(&block, &shape->stereo);
    shape->tail = get_choice(&block, shape->tail, CLIP_TAIL_COUNT, CLIP_TAIL_BAR);
    uint8_t slots_in_file = CLIP_SLOT_COUNT;
    tlv_get_u8(&block, &slots_in_file);
    for (uint8_t slot = 0; slot < slots_in_file; slot++) {
        if (slot < CLIP_SLOT_COUNT) {
            read_clip_slot(&block, &clip->slots[slot]);
        } else {
            skip_block(&block);
        }
    }
    shape->sources_after = get_choice(&block, shape->sources_after, CLIP_SOURCES_AFTER_COUNT, CLIP_SOURCES_MUTED);
}

static void apply_clip(const staged_clip_t *clip)
{
    clip_bounce_set_settings(&clip->bounce_settings);
    for (uint8_t slot = 0; slot < CLIP_SLOT_COUNT; slot++) {
        clip_player_set_level(slot, clip->slots[slot].level_pct);
        clip_player_set_tempo_mode(slot, clip->slots[slot].tempo_mode);
    }
}

#define MIXR_VERSION 4

static void write_mixr(tlv_writer_t *w)
{
    mixer_snapshot_t mixer;
    mixer_export(&mixer);

    size_t section = tlv_begin_section(w, TAG_MIXR, MIXR_VERSION);
    size_t block = tlv_begin_block(w);
    tlv_put_bytes(w, mixer.levels.layer_pos, sizeof mixer.levels.layer_pos);
    tlv_put_u8(w, mixer.levels.layer_mute);
    for (uint8_t layer = 0; layer < SEQ_MAX_LAYERS; layer++) {
        size_t row = tlv_begin_block(w);
        tlv_put_bytes(w, mixer.levels.track_pos[layer], sizeof mixer.levels.track_pos[layer]);
        tlv_end_block(w, row);
    }
    tlv_put_bytes(w, mixer.levels.track_mute, sizeof mixer.levels.track_mute);
    tlv_put_bytes(w, mixer.levels.misc_pos, sizeof mixer.levels.misc_pos);
    tlv_put_u8(w, mixer.levels.misc_mute);
    tlv_put_u8(w, mixer.levels.fade_bars_idx);
    tlv_put_u8(w, mixer.master_link);
    tlv_put_bytes(w, mixer.layer_link, sizeof mixer.layer_link);
    tlv_put_bytes(w, mixer.track_link, sizeof mixer.track_link);
    tlv_put_bytes(w, mixer.misc_link, sizeof mixer.misc_link);
    tlv_put_u8(w, mixer.master_pos_before_fade_out);
    tlv_put_bytes(w, mixer.layer_pos_before_fade_out, sizeof mixer.layer_pos_before_fade_out);
    tlv_put_bytes(w, mixer.track_pos_before_fade_out, sizeof mixer.track_pos_before_fade_out);
    tlv_put_bytes(w, mixer.misc_pos_before_fade_out, sizeof mixer.misc_pos_before_fade_out);
    tlv_end_block(w, block);
    tlv_end_section(w, section);
}

static void get_fader_positions(tlv_reader_t *r, uint8_t *positions, size_t count)
{
    for (size_t i = 0; i < count; i++) get_u8_clamped(r, &positions[i], 0, MIXER_POS_MAX);
}

static void get_link_groups(tlv_reader_t *r, uint8_t *groups, size_t count)
{
    for (size_t i = 0; i < count; i++) get_u8_clamped(r, &groups[i], MIXER_LINK_NONE, MIXER_LINK_GROUP_MAX);
}

static void get_mute_mask(tlv_reader_t *r, uint8_t *mask, uint8_t source_count)
{
    tlv_get_u8(r, mask);
    *mask &= (uint8_t)((1u << source_count) - 1u);
}

static void read_mixr(tlv_reader_t *section, mixer_snapshot_t *mixer)
{
    mixer_params_file_defaults(mixer);

    tlv_reader_t block;
    tlv_get_block(section, &block);
    get_fader_positions(&block, mixer->levels.layer_pos, SEQ_MAX_LAYERS);
    get_mute_mask(&block, &mixer->levels.layer_mute, SEQ_MAX_LAYERS);
    for (uint8_t layer = 0; layer < SEQ_MAX_LAYERS; layer++) {
        tlv_reader_t row;
        tlv_get_block(&block, &row);
        get_fader_positions(&row, mixer->levels.track_pos[layer], SEQ_MAX_TRACKS);
    }
    for (uint8_t layer = 0; layer < SEQ_MAX_LAYERS; layer++) {
        get_mute_mask(&block, &mixer->levels.track_mute[layer], SEQ_MAX_TRACKS);
    }
    get_fader_positions(&block, mixer->levels.misc_pos, MIX_MISC_COUNT);
    get_mute_mask(&block, &mixer->levels.misc_mute, MIX_MISC_COUNT);
    get_u8_clamped(&block, &mixer->levels.fade_bars_idx, 0, MIXER_FADE_BARS_COUNT - 1);
    get_u8_clamped(&block, &mixer->master_link, MIXER_LINK_NONE, MIXER_LINK_GROUP_MAX);
    get_link_groups(&block, mixer->layer_link, SEQ_MAX_LAYERS);
    get_link_groups(&block, &mixer->track_link[0][0], sizeof mixer->track_link);
    get_link_groups(&block, mixer->misc_link, MIX_MISC_COUNT);
    get_u8_clamped(&block, &mixer->master_pos_before_fade_out, 0, MIXER_POS_MAX);
    get_fader_positions(&block, mixer->layer_pos_before_fade_out, SEQ_MAX_LAYERS);
    get_fader_positions(&block, &mixer->track_pos_before_fade_out[0][0],
                        sizeof mixer->track_pos_before_fade_out);
    get_fader_positions(&block, mixer->misc_pos_before_fade_out, MIX_MISC_COUNT);
}

static void apply_mixr(const mixer_snapshot_t *mixer, apply_scope_t scope)
{
    if (scope == APPLY_ALL) {
        mixer_import(mixer);
    } else {
        mixer_import_bounced_sources(mixer);
    }
}

#define DYNA_VERSION 2

static void write_dyn_env(tlv_writer_t *w, const bus_dyn_env_t *env)
{
    size_t block = tlv_begin_block(w);
    tlv_put_u16(w, env->attack_x10ms);
    tlv_put_u16(w, env->hold_ms);
    tlv_put_u16(w, env->release_ms);
    tlv_put_u8(w, env->rel_sync);
    tlv_put_u8(w, env->rel_div);
    tlv_end_block(w, block);
}

static void read_dyn_env(tlv_reader_t *r, bus_dyn_env_t *env)
{
    tlv_reader_t block;
    tlv_get_block(r, &block);
    tlv_get_u16(&block, &env->attack_x10ms);
    tlv_get_u16(&block, &env->hold_ms);
    tlv_get_u16(&block, &env->release_ms);
    tlv_get_u8(&block, &env->rel_sync);
    tlv_get_u8(&block, &env->rel_div);
}

static void write_compressor(tlv_writer_t *w, const bus_dyn_comp_t *comp)
{
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, comp->on);
    tlv_put_i8(w, comp->thr_db);
    tlv_put_u8(w, comp->ratio_x10);
    tlv_put_u8(w, comp->knee_db);
    write_dyn_env(w, &comp->env);
    tlv_put_u8(w, comp->makeup_db);
    tlv_put_u8(w, comp->mix_pct);
    tlv_put_u8(w, comp->sidechain_src);
    tlv_put_i8(w, comp->sidechain_filter);
    tlv_end_block(w, block);
}

static void read_compressor(tlv_reader_t *r, bus_dyn_comp_t *comp)
{
    tlv_reader_t block;
    tlv_get_block(r, &block);
    tlv_get_u8(&block, &comp->on);
    tlv_get_i8(&block, &comp->thr_db);
    tlv_get_u8(&block, &comp->ratio_x10);
    tlv_get_u8(&block, &comp->knee_db);
    read_dyn_env(&block, &comp->env);
    tlv_get_u8(&block, &comp->makeup_db);
    tlv_get_u8(&block, &comp->mix_pct);
    tlv_get_u8(&block, &comp->sidechain_src);
    tlv_get_i8(&block, &comp->sidechain_filter);
}

static void write_dyna(tlv_writer_t *w)
{
    bus_dyn_params_t dyna;
    bus_dyn_get_params(&dyna);

    size_t section = tlv_begin_section(w, TAG_DYNA, DYNA_VERSION);
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, dyna.duck_on);
    tlv_put_u8(w, dyna.duck_src);
    tlv_put_u8(w, dyna.duck_depth_db);
    write_dyn_env(w, &dyna.duck_env);
    tlv_put_u8(w, dyna.duck_bus_mask);
    tlv_put_u8(w, dyna.duck_follows_velocity);
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) write_compressor(w, &dyna.comp[bus]);
    tlv_put_u8(w, dyna.lim_on);
    tlv_put_i8(w, dyna.lim_ceiling_x10db);
    tlv_put_u16(w, dyna.lim_release_ms);
    tlv_put_u8(w, dyna.lim_lookahead);
    tlv_put_u8(w, dyna.duck_mode);
    tlv_end_block(w, block);
    tlv_end_section(w, section);
}

static void read_dyna(tlv_reader_t *section, bus_dyn_params_t *dyna)
{
    bus_dyn_file_defaults(dyna);

    tlv_reader_t block;
    tlv_get_block(section, &block);
    tlv_get_u8(&block, &dyna->duck_on);
    tlv_get_u8(&block, &dyna->duck_src);
    tlv_get_u8(&block, &dyna->duck_depth_db);
    read_dyn_env(&block, &dyna->duck_env);
    tlv_get_u8(&block, &dyna->duck_bus_mask);
    tlv_get_u8(&block, &dyna->duck_follows_velocity);
    for (uint8_t bus = 0; bus < FX_BUS_COUNT; bus++) read_compressor(&block, &dyna->comp[bus]);
    tlv_get_u8(&block, &dyna->lim_on);
    tlv_get_i8(&block, &dyna->lim_ceiling_x10db);
    tlv_get_u16(&block, &dyna->lim_release_ms);
    tlv_get_u8(&block, &dyna->lim_lookahead);
    tlv_get_u8(&block, &dyna->duck_mode);
    bus_dyn_clamp_params(dyna);
}

static void keep_live_limiter(bus_dyn_params_t *restored, const bus_dyn_params_t *live)
{
    restored->lim_on            = live->lim_on;
    restored->lim_ceiling_x10db = live->lim_ceiling_x10db;
    restored->lim_release_ms    = live->lim_release_ms;
    restored->lim_lookahead     = live->lim_lookahead;
}

static void keep_live_clip_bus_dynamics(bus_dyn_params_t *restored, const bus_dyn_params_t *live)
{
    const uint8_t clip_bus_bit = (uint8_t)(1u << FX_BUS_CLIPS);
    restored->comp[FX_BUS_CLIPS] = live->comp[FX_BUS_CLIPS];
    restored->duck_bus_mask = (uint8_t)((restored->duck_bus_mask & ~clip_bus_bit) |
                                        (live->duck_bus_mask & clip_bus_bit));
}

static void apply_bounced_sources_dyna(const bus_dyn_params_t *dyna)
{
    bus_dyn_params_t live;
    bus_dyn_get_params(&live);

    bus_dyn_params_t restored = *dyna;
    keep_live_limiter(&restored, &live);
    keep_live_clip_bus_dynamics(&restored, &live);
    bus_dyn_apply_params(&restored);
}

static void apply_dyna(const bus_dyn_params_t *dyna, apply_scope_t scope)
{
    if (scope == APPLY_ALL) {
        bus_dyn_apply_params(dyna);
    } else {
        apply_bounced_sources_dyna(dyna);
    }
}

#define PROG_VERSION 2

static void write_prog_entry(tlv_writer_t *w, uint8_t index)
{
    seq_prog_entry_t entry;
    sequencer_core_progression_get_entry(index, &entry.root, &entry.chord_type, &entry.duration_bars);

    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, entry.root);
    tlv_put_u8(w, entry.chord_type);
    tlv_put_u8(w, entry.duration_bars);
    tlv_end_block(w, block);
}

static void write_prog(tlv_writer_t *w)
{
    const uint8_t count = sequencer_core_progression_get_count();

    size_t section = tlv_begin_section(w, TAG_PROG, PROG_VERSION);
    size_t head = tlv_begin_block(w);
    tlv_put_u8(w, sequencer_core_progression_get_enabled());
    tlv_put_u8(w, count);
    tlv_end_block(w, head);
    for (uint8_t i = 0; i < count; i++) write_prog_entry(w, i);
    tlv_end_section(w, section);
}

static void read_prog_entry(tlv_reader_t *section, seq_prog_entry_t *entry)
{
    tlv_reader_t block;
    tlv_get_block(section, &block);
    tlv_get_u8(&block, &entry->root);
    entry->chord_type = get_choice(&block, entry->chord_type, CHORD_TYPE_COUNT, CHORD_MAJ);
    tlv_get_u8(&block, &entry->duration_bars);
}

static void read_prog(tlv_reader_t *section, seq_prog_params_t *prog)
{
    seq_prog_params_defaults(prog);

    tlv_reader_t head;
    tlv_get_block(section, &head);
    tlv_get_bool(&head, &prog->enabled);
    get_u8_clamped(&head, &prog->count, 0, PROG_GEN_MAX_ENTRIES);
    for (uint8_t i = 0; i < prog->count; i++) read_prog_entry(section, &prog->entries[i]);
}

static void apply_prog(const seq_prog_params_t *prog)
{
    sequencer_core_progression_set_count(prog->count);
    for (uint8_t i = 0; i < prog->count; i++) {
        const seq_prog_entry_t *entry = &prog->entries[i];
        sequencer_core_progression_set_entry(i, entry->root, entry->chord_type, entry->duration_bars);
    }
    sequencer_core_progression_set_enabled(prog->enabled);
}

#define PGEN_VERSION 2

static void write_pgen(tlv_writer_t *w)
{
    prog_gen_params_t generator;
    sequencer_core_progression_get_gen_params(&generator);

    size_t section = tlv_begin_section(w, TAG_PGEN, PGEN_VERSION);
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, generator.style);
    tlv_put_u8(w, generator.chord_count);
    tlv_put_u8(w, generator.bars_per_chord);
    tlv_put_u8(w, generator.extension);
    tlv_put_u8(w, generator.variation);
    tlv_put_u16(w, generator.seed);
    tlv_end_block(w, block);
    tlv_end_section(w, section);
}

static void read_pgen(tlv_reader_t *section, prog_gen_params_t *generator)
{
    prog_gen_params_defaults(generator);

    tlv_reader_t block;
    tlv_get_block(section, &block);
    tlv_get_u8(&block, &generator->style);
    tlv_get_u8(&block, &generator->chord_count);
    tlv_get_u8(&block, &generator->bars_per_chord);
    tlv_get_u8(&block, &generator->extension);
    tlv_get_u8(&block, &generator->variation);
    tlv_get_u16(&block, &generator->seed);
}

static void get_u8s_up_to(tlv_reader_t *r, uint8_t *values, size_t max_count)
{
    for (size_t i = 0; i < max_count; i++) tlv_get_u8(r, &values[i]);
}

#define WTCU_VERSION 3

#if CONFIG_SYNTH_CUSTOM_WT
static void write_wtcu(tlv_writer_t *w)
{
    wt_params_t wavetable;
    wt_builder_get_params(&wavetable);

    size_t section = tlv_begin_section(w, TAG_WTCU, WTCU_VERSION);
    size_t block = tlv_begin_block(w);
    tlv_put_bytes(w, wavetable.shape, sizeof wavetable.shape);
    tlv_put_bytes(w, wavetable.width_pct, sizeof wavetable.width_pct);
    tlv_put_bytes(w, wavetable.bright, sizeof wavetable.bright);
    tlv_put_bytes(w, wavetable.sync_ratio_tenths, sizeof wavetable.sync_ratio_tenths);
    tlv_put_bytes(w, wavetable.peak_harmonic, sizeof wavetable.peak_harmonic);
    tlv_put_u8(w, wavetable.harmonic_limit_index);
    tlv_end_block(w, block);
    tlv_end_section(w, section);
}

static void read_wtcu(tlv_reader_t *section, wt_params_t *wavetable)
{
    wt_params_default(wavetable);

    tlv_reader_t block;
    tlv_get_block(section, &block);
    get_u8s_up_to(&block, wavetable->shape, WT_KEYFRAME_COUNT);
    get_u8s_up_to(&block, wavetable->width_pct, WT_KEYFRAME_COUNT);
    get_u8s_up_to(&block, wavetable->bright, WT_KEYFRAME_COUNT);
    get_u8s_up_to(&block, wavetable->sync_ratio_tenths, WT_KEYFRAME_COUNT);
    get_u8s_up_to(&block, wavetable->peak_harmonic, WT_KEYFRAME_COUNT);
    tlv_get_u8(&block, &wavetable->harmonic_limit_index);
    wt_params_clamp(wavetable);
}
#endif

#define FMCU_VERSION 2

#if CONFIG_SYNTH_CUSTOM_FM
static void write_fm_op_env(tlv_writer_t *w, const fm_op_env_t *env)
{
    size_t block = tlv_begin_block(w);
    tlv_put_bytes(w, env->rate, sizeof env->rate);
    tlv_put_bytes(w, env->level, sizeof env->level);
    tlv_put_u8(w, env->eg_type);
    tlv_end_block(w, block);
}

static void read_fm_op_env(tlv_reader_t *r, fm_op_env_t *env)
{
    tlv_reader_t block;
    tlv_get_block(r, &block);
    get_u8s_up_to(&block, env->rate, sizeof env->rate);
    get_u8s_up_to(&block, env->level, sizeof env->level);
    tlv_get_u8(&block, &env->eg_type);
}

static void write_fm_op(tlv_writer_t *w, const fm_voice_t *voice, uint8_t op)
{
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, voice->op_targets[op]);
    tlv_put_f32(w, voice->op_ratio[op]);
    tlv_put_f32(w, voice->op_fixed_hz[op]);
    tlv_put_f32(w, voice->op_level[op]);
    write_fm_op_env(w, &voice->op_env[op]);
    tlv_end_block(w, block);
}

static void read_fm_op(tlv_reader_t *r, fm_voice_t *voice, uint8_t op)
{
    tlv_reader_t block;
    tlv_get_block(r, &block);
    tlv_get_u8(&block, &voice->op_targets[op]);
    tlv_get_f32(&block, &voice->op_ratio[op]);
    tlv_get_f32(&block, &voice->op_fixed_hz[op]);
    tlv_get_f32(&block, &voice->op_level[op]);
    read_fm_op_env(&block, &voice->op_env[op]);
}

static void write_fmcu(tlv_writer_t *w)
{
    size_t section = tlv_begin_section(w, TAG_FMCU, FMCU_VERSION);
    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, fm_custom_voice.algorithm);
    tlv_put_u8(w, fm_custom_voice.fb_op);
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) write_fm_op(w, &fm_custom_voice, op);
    tlv_put_f32(w, fm_custom_voice.feedback);
    tlv_put_u8(w, fm_custom_voice.op_fixed_mask);
    tlv_end_block(w, block);
    tlv_end_section(w, section);
}

static void read_fmcu(tlv_reader_t *section, fm_voice_t *voice)
{
    fm_voice_default(voice);

    tlv_reader_t block;
    tlv_get_block(section, &block);
    tlv_get_u8(&block, &voice->algorithm);
    tlv_get_u8(&block, &voice->fb_op);
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) read_fm_op(&block, voice, op);
    tlv_get_f32(&block, &voice->feedback);
    tlv_get_u8(&block, &voice->op_fixed_mask);
    fm_voice_sanitize(voice);
}
#endif

#define LIVE_VERSION 1

#if CONFIG_SYNTH_WIRELESS
static void write_live(tlv_writer_t *w)
{
    live_play_params_t live;
    live_play_export(&live);

    size_t section = tlv_begin_section(w, TAG_LIVE, LIVE_VERSION);
    size_t block = tlv_begin_block(w);
    tlv_put_u16(w, live.patch);
    tlv_put_u8(w, live.wave_group_selected);
    tlv_put_u16(w, live.last_wave_patch);
    tlv_put_u16(w, live.last_non_wave_patch);
    tlv_put_u16(w, live.glide_ms);
    write_unison(w, &live.unison);
    write_voice_params(w, &live.vp);
    tlv_end_block(w, block);
    tlv_end_section(w, section);
}

static void read_live(tlv_reader_t *section, live_play_params_t *live)
{
    live_play_params_file_defaults(live);

    tlv_reader_t block;
    tlv_get_block(section, &block);
    get_patch(&block, &live->patch);
    tlv_get_bool(&block, &live->wave_group_selected);
    get_patch(&block, &live->last_wave_patch);
    get_patch(&block, &live->last_non_wave_patch);
    get_u16_clamped(&block, &live->glide_ms, 0, LIVE_PLAY_GLIDE_MAX_MS);
    read_unison(&block, &live->unison);
    read_voice_params(&block, &live->vp);
}
#endif

#define CHRD_VERSION 2

static void write_chord(tlv_writer_t *w, uint8_t slot)
{
    seq_chord_t chord_or_zeros = { 0 };
    (void)seq_chords_get(slot, &chord_or_zeros);

    size_t block = tlv_begin_block(w);
    tlv_put_u8(w, chord_or_zeros.count);
    tlv_put_bytes(w, chord_or_zeros.notes, sizeof chord_or_zeros.notes);
    tlv_end_block(w, block);
}

static void write_chrd(tlv_writer_t *w)
{
    size_t section = tlv_begin_section(w, TAG_CHRD, CHRD_VERSION);
    size_t head = tlv_begin_block(w);
    tlv_put_u8(w, SEQ_CHORD_SLOTS);
    tlv_end_block(w, head);
    for (uint8_t slot = 0; slot < SEQ_CHORD_SLOTS; slot++) write_chord(w, slot);
    tlv_end_section(w, section);
}

static void read_chord(tlv_reader_t *section, seq_chord_t *chord)
{
    tlv_reader_t block;
    tlv_get_block(section, &block);
    get_u8_clamped(&block, &chord->count, 0, SEQ_CHORD_MAX_NOTES);
    get_u8s_up_to(&block, chord->notes, SEQ_CHORD_MAX_NOTES);
}

static void read_chrd(tlv_reader_t *section, seq_chord_t chords[SEQ_CHORD_SLOTS])
{
    seq_chords_params_defaults(chords);

    tlv_reader_t head;
    tlv_get_block(section, &head);
    uint8_t count = 0;
    get_u8_clamped(&head, &count, 0, SEQ_CHORD_SLOTS);
    for (uint8_t slot = 0; slot < count; slot++) read_chord(section, &chords[slot]);
}

typedef struct {
    const char *name;
    uint32_t    tag;
    uint8_t     version;
} section_format_t;

static const section_format_t k_section_formats[PROJECT_SECT_COUNT] = {
    [PROJECT_SECT_GLOBAL]                = { "GLOB", TAG_GLOB, GLOB_VERSION },
    [PROJECT_SECT_LAYER]                 = { "LAYR", TAG_LAYR, LAYR_VERSION },
    [PROJECT_SECT_ARP]                   = { "ARP",  TAG_ARP,  ARP_VERSION },
    [PROJECT_SECT_DROP]                  = { "DROP", TAG_DROP, DROP_VERSION },
    [PROJECT_SECT_DRONE]                 = { "DRON", TAG_DRON, DRON_VERSION },
    [PROJECT_SECT_PROGRESSION]           = { "PROG", TAG_PROG, PROG_VERSION },
    [PROJECT_SECT_CHORDS]                = { "CHRD", TAG_CHRD, CHRD_VERSION },
    [PROJECT_SECT_CLIP]                  = { "CLIP", TAG_CLIP, CLIP_VERSION },
    [PROJECT_SECT_MIXER]                 = { "MIXR", TAG_MIXR, MIXR_VERSION },
    [PROJECT_SECT_PROGRESSION_GENERATOR] = { "PGEN", TAG_PGEN, PGEN_VERSION },
    [PROJECT_SECT_CUSTOM_WAVETABLE]      = { "WTCU", TAG_WTCU, WTCU_VERSION },
    [PROJECT_SECT_CUSTOM_FM]             = { "FMCU", TAG_FMCU, FMCU_VERSION },
    [PROJECT_SECT_BUS_DYNAMICS]          = { "DYNA", TAG_DYNA, DYNA_VERSION },
    [PROJECT_SECT_LIVE]                  = { "LIVE", TAG_LIVE, LIVE_VERSION },
};

static bool section_is_compiled_in(project_sect_t section)
{
    switch (section) {
#if !CONFIG_SYNTH_CUSTOM_WT
    case PROJECT_SECT_CUSTOM_WAVETABLE: return false;
#endif
#if !CONFIG_SYNTH_CUSTOM_FM
    case PROJECT_SECT_CUSTOM_FM: return false;
#endif
#if !CONFIG_SYNTH_WIRELESS
    case PROJECT_SECT_LIVE: return false;
#endif
    default: return true;
    }
}

static bool find_section(uint32_t tag, project_sect_t *found)
{
    for (project_sect_t section = 0; section < PROJECT_SECT_COUNT; section++) {
        if (k_section_formats[section].tag == tag && section_is_compiled_in(section)) {
            *found = section;
            return true;
        }
    }
    return false;
}

_Static_assert(PROJECT_SECT_COUNT <= 16, "section masks are uint16_t");

static uint16_t section_bit(project_sect_t section)
{
    return (uint16_t)(1u << section);
}

static bool project_cannot_load_without(project_sect_t section)
{
    return section == PROJECT_SECT_GLOBAL || section == PROJECT_SECT_LAYER;
}

typedef struct {
    uint16_t mask;
    uint8_t  file_version[PROJECT_SECT_COUNT];
} skipped_sections_t;

static skipped_sections_t s_skipped_by_last_load;

uint16_t project_snapshot_skipped_sections_mask(void)
{
    return s_skipped_by_last_load.mask;
}

bool project_snapshot_skipped_versions(project_sect_t section, uint8_t *file_version,
                                       uint8_t *build_version)
{
    if ((unsigned)section >= PROJECT_SECT_COUNT) return false;
    if (!(s_skipped_by_last_load.mask & section_bit(section))) return false;
    if (file_version)  *file_version  = s_skipped_by_last_load.file_version[section];
    if (build_version) *build_version = k_section_formats[section].version;
    return true;
}

const char *project_snapshot_sect_name(project_sect_t section)
{
    return (unsigned)section < PROJECT_SECT_COUNT ? k_section_formats[section].name : "?";
}

static void write_layers(tlv_writer_t *w, seq_layer_t *scratch)
{
    const uint8_t count = sequencer_core_get_num_layers();
    for (uint8_t i = 0; i < count; i++) {
        if (sequencer_core_export_layer_with_source_notes(i, scratch)) write_layer(w, scratch);
    }
}

size_t project_snapshot_encode(uint8_t *buf, size_t cap)
{
    seq_assert_on_layer_edit_task();
    if (!buf) return 0;
    seq_layer_t *layer_scratch = heap_caps_malloc(sizeof(seq_layer_t), MALLOC_CAP_SPIRAM);
    if (!layer_scratch) {
        ESP_LOGE(TAG, "encode: SPIRAM allocation failed");
        return 0;
    }

    tlv_writer_t w;
    tlv_writer_init(&w, buf, cap);
    write_glob(&w);
    write_layers(&w, layer_scratch);
    write_arp(&w);
    write_drop(&w);
    write_drone(&w);
    write_prog(&w);
    write_chrd(&w);
    write_clip(&w);
    write_mixr(&w);
    write_pgen(&w);
#if CONFIG_SYNTH_CUSTOM_WT
    write_wtcu(&w);
#endif
#if CONFIG_SYNTH_CUSTOM_FM
    write_fmcu(&w);
#endif
    write_dyna(&w);
#if CONFIG_SYNTH_WIRELESS
    write_live(&w);
#endif

    free(layer_scratch);
    return w.err ? 0 : w.len;
}

bool project_snapshot_save(uint8_t slot, const char *name)
{
    if (!project_fs_ok()) return false;

    uint8_t *payload = heap_caps_malloc(PROJECT_SNAPSHOT_MAX_LEN, MALLOC_CAP_SPIRAM);
    if (!payload) {
        ESP_LOGE(TAG, "save slot %u: SPIRAM allocation failed", slot);
        return false;
    }

    size_t len = project_snapshot_encode(payload, PROJECT_SNAPSHOT_MAX_LEN);
    bool ok = len > 0 && project_store_write(slot, name, payload, len);

    free(payload);
    ESP_LOGI(TAG, "save slot %u: %s (%u layer(s), %u bytes)",
             slot, ok ? "OK" : "FAILED", sequencer_core_get_num_layers(), (unsigned)len);
    return ok;
}

typedef struct {
    staged_glob_t      glob;
    staged_arp_t       arp;
    seq_prog_params_t  prog;
    staged_clip_t      clip;
    mixer_snapshot_t   mixer;
    prog_gen_params_t  prog_generator;
    seq_chord_t        chords[SEQ_CHORD_SLOTS];
    staged_drop_t      drop;
    bus_dyn_params_t   dyna;
    drone_params_t     drone;
#if CONFIG_SYNTH_CUSTOM_WT
    wt_params_t        custom_wavetable;
#endif
#if CONFIG_SYNTH_CUSTOM_FM
    fm_voice_t         custom_fm_voice;
#endif
#if CONFIG_SYNTH_WIRELESS
    live_play_params_t live;
#endif
    uint16_t           seen_sections;
    skipped_sections_t skipped;
    uint8_t            layer_count;
    seq_layer_t        layers[SEQ_MAX_LAYERS];
} staged_session_t;

static void staged_session_defaults(staged_session_t *staged)
{
    memset(staged, 0, sizeof *staged);
    glob_defaults(&staged->glob);
    arp_section_defaults(&staged->arp);
    seq_prog_params_defaults(&staged->prog);
    clip_section_defaults(&staged->clip);
    mixer_params_file_defaults(&staged->mixer);
    prog_gen_params_defaults(&staged->prog_generator);
    seq_chords_params_defaults(staged->chords);
    drop_section_defaults(&staged->drop);
    bus_dyn_file_defaults(&staged->dyna);
    drone_params_file_defaults(&staged->drone);
#if CONFIG_SYNTH_CUSTOM_WT
    wt_params_default(&staged->custom_wavetable);
#endif
#if CONFIG_SYNTH_CUSTOM_FM
    fm_voice_default(&staged->custom_fm_voice);
#endif
#if CONFIG_SYNTH_WIRELESS
    live_play_params_file_defaults(&staged->live);
#endif
}

static void read_section(project_sect_t section, tlv_reader_t *body, staged_session_t *staged)
{
    switch (section) {
    case PROJECT_SECT_GLOBAL:                read_glob(body, &staged->glob); break;
    case PROJECT_SECT_LAYER:                 read_layer(body, &staged->layers[staged->layer_count++]); break;
    case PROJECT_SECT_ARP:                   read_arp(body, &staged->arp); break;
    case PROJECT_SECT_DROP:                  read_drop(body, &staged->drop); break;
    case PROJECT_SECT_DRONE:                 read_drone(body, &staged->drone); break;
    case PROJECT_SECT_PROGRESSION:           read_prog(body, &staged->prog); break;
    case PROJECT_SECT_CHORDS:                read_chrd(body, staged->chords); break;
    case PROJECT_SECT_CLIP:                  read_clip(body, &staged->clip); break;
    case PROJECT_SECT_MIXER:                 read_mixr(body, &staged->mixer); break;
    case PROJECT_SECT_PROGRESSION_GENERATOR: read_pgen(body, &staged->prog_generator); break;
    case PROJECT_SECT_BUS_DYNAMICS:          read_dyna(body, &staged->dyna); break;
    case PROJECT_SECT_CUSTOM_WAVETABLE:
#if CONFIG_SYNTH_CUSTOM_WT
        read_wtcu(body, &staged->custom_wavetable);
#endif
        break;
    case PROJECT_SECT_CUSTOM_FM:
#if CONFIG_SYNTH_CUSTOM_FM
        read_fmcu(body, &staged->custom_fm_voice);
#endif
        break;
    case PROJECT_SECT_LIVE:
#if CONFIG_SYNTH_WIRELESS
        read_live(body, &staged->live);
#endif
        break;
    case PROJECT_SECT_COUNT:
        break;
    }
}

typedef enum { FILE_STILL_VALID, FILE_REJECTED } file_verdict_t;

static bool one_more_is_allowed(project_sect_t section, const staged_session_t *staged)
{
    if (section == PROJECT_SECT_LAYER) return staged->layer_count < SEQ_MAX_LAYERS;
    return (staged->seen_sections & section_bit(section)) == 0;
}

static void skip_section(project_sect_t section, uint8_t file_version, staged_session_t *staged)
{
    staged->skipped.mask |= section_bit(section);
    staged->skipped.file_version[section] = file_version;
}

static file_verdict_t stage_section(uint32_t tag, uint8_t file_version, tlv_reader_t *body,
                                    staged_session_t *staged)
{
    project_sect_t section;
    const bool unknown = !find_section(tag, &section);
    if (unknown) return FILE_STILL_VALID;
    if (!one_more_is_allowed(section, staged)) return FILE_REJECTED;
    staged->seen_sections |= section_bit(section);

    if (file_version == k_section_formats[section].version) {
        read_section(section, body, staged);
        return FILE_STILL_VALID;
    }
    if (project_cannot_load_without(section)) return FILE_REJECTED;
    skip_section(section, file_version, staged);
    return FILE_STILL_VALID;
}

static bool has_all_required_sections(const staged_session_t *staged)
{
    for (project_sect_t section = 0; section < PROJECT_SECT_COUNT; section++) {
        const bool seen = (staged->seen_sections & section_bit(section)) != 0;
        if (!seen && project_cannot_load_without(section)) return false;
    }
    return true;
}

static bool only_first_layer_is_drums(const staged_session_t *staged)
{
    if (staged->layers[0].type != SEQ_LAYER_DRUM) return false;
    for (uint8_t i = 1; i < staged->layer_count; i++) {
        if (staged->layers[i].type == SEQ_LAYER_DRUM) return false;
    }
    return true;
}

static bool parse_session(const uint8_t *payload, size_t len, staged_session_t *staged)
{
    staged_session_defaults(staged);

    tlv_reader_t r;
    tlv_reader_init(&r, payload, len);
    uint32_t tag;
    uint8_t file_version;
    tlv_reader_t body;
    while (tlv_next_section(&r, &tag, &file_version, &body)) {
        if (stage_section(tag, file_version, &body, staged) == FILE_REJECTED) return false;
    }
    if (r.err) return false;

    return has_all_required_sections(staged) && only_first_layer_is_drums(staged);
}

static void apply_what_layer_import_depends_on(const staged_session_t *staged)
{
    seq_chords_load_without_refresh(staged->chords);
    set_groups_on_own_bus(staged->glob.groups_on_own_bus_mask);
}

static void replace_layers(const seq_layer_t *layers, uint8_t count)
{
    while (sequencer_core_get_num_layers() > 1) {
        sequencer_core_delete_layer((uint8_t)(sequencer_core_get_num_layers() - 1));
    }
    for (uint8_t i = 1; i < count; i++) sequencer_core_add_layer(layers[i].type, layers[i].num_steps);
    for (uint8_t i = 0; i < count; i++) sequencer_core_import_layer(i, &layers[i]);
}

static void apply_session(const staged_session_t *staged, apply_scope_t scope)
{
    seq_assert_on_layer_edit_task();
    if (scope == APPLY_ALL) {
        transport_stop_reset();
        sequencer_core_set_playing(false);
    }
    clip_bounce_discard_undo();
    arp_core_cancel_schedule();
    drop_core_cancel_schedule();

    apply_what_layer_import_depends_on(staged);
    replace_layers(staged->layers, staged->layer_count);

    apply_glob(&staged->glob, scope);
    apply_arp(&staged->arp);
    apply_drop(&staged->drop);
    apply_drone(&staged->drone);
    apply_prog(&staged->prog);
    sequencer_core_progression_set_gen_params(&staged->prog_generator);
    if (scope == APPLY_ALL) apply_clip(&staged->clip);
    apply_mixr(&staged->mixer, scope);
    apply_dyna(&staged->dyna, scope);
#if CONFIG_SYNTH_CUSTOM_WT
    wt_builder_set_params(&staged->custom_wavetable);
#endif
#if CONFIG_SYNTH_CUSTOM_FM
    fm_custom_voice = staged->custom_fm_voice;
    sequencer_core_fm_voice_changed(FM_PUSH_ALL_WITHOUT_UNSETTING_RATIOS);
#endif
#if CONFIG_SYNTH_WIRELESS
    if (scope == APPLY_ALL) live_play_import(&staged->live);
#endif

    sequencer_core_apply_solo_flags();

    const bool keep_cursor = scope == APPLY_BOUNCED_SOURCES;
    synth_ui_reload_mirror_from_core(keep_cursor);
}

bool project_snapshot_load_buffer(const uint8_t *payload, size_t len, const char *name)
{
    s_skipped_by_last_load.mask = 0;
    if (!payload) return false;
    if (!name) name = "";

    staged_session_t *staged = heap_caps_malloc(sizeof *staged, MALLOC_CAP_SPIRAM);
    if (!staged) {
        ESP_LOGE(TAG, "load '%s': SPIRAM allocation failed", name);
        return false;
    }
    if (!parse_session(payload, len, staged)) {
        free(staged);
        ESP_LOGW(TAG, "load '%s': validation failed, no changes made", name);
        return false;
    }

    apply_session(staged, APPLY_ALL);

    s_skipped_by_last_load = staged->skipped;
    ESP_LOGI(TAG, "load '%s' OK: %u layer(s)", name, staged->layer_count);
    free(staged);
    return true;
}

bool project_snapshot_restore_bounced_sources(const uint8_t *payload, size_t len)
{
    if (!payload || clip_bounce_get_state() != CLIP_BOUNCE_IDLE) return false;

    staged_session_t *staged = heap_caps_malloc(sizeof *staged, MALLOC_CAP_SPIRAM);
    if (!staged) {
        ESP_LOGE(TAG, "restore: SPIRAM allocation failed");
        return false;
    }
    const bool ok = parse_session(payload, len, staged);
    if (ok) {
        apply_session(staged, APPLY_BOUNCED_SOURCES);
    } else {
        ESP_LOGW(TAG, "restore: validation failed, no changes made");
    }
    free(staged);
    return ok;
}

bool project_snapshot_load(uint8_t slot)
{
    s_skipped_by_last_load.mask = 0;

    uint8_t *payload = NULL;
    size_t len = 0;
    char name[PROJECT_NAME_BYTES];
    if (!project_store_read_payload(slot, &payload, &len, name)) return false;

    const bool ok = project_snapshot_load_buffer(payload, len, name);
    free(payload);
    return ok;
}

#if CONFIG_SYNTH_PROJECT_SELFTEST
void project_snapshot_selftest(void)
{
    const uint8_t last_slot = CONFIG_SYNTH_PROJECT_MAX_SLOTS - 1;
    project_slot_info_t info;
    if (project_store_slot_info(last_slot, &info) && info.used) {
        ESP_LOGW(TAG, "SNAPSHOT SELFTEST SKIPPED (slot P%02u in use)", (unsigned)last_slot);
        return;
    }
    const bool pass = project_snapshot_save(last_slot, "st2") && project_snapshot_load(last_slot);
    project_store_delete(last_slot);
    ESP_LOGI(TAG, "SNAPSHOT SELFTEST %s", pass ? "PASS" : "FAIL");
}
#endif

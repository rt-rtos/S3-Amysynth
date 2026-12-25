#include "sequencer_core/seq_core_internal.h"
#include "custompatches/drum_cache.h"
#include "custompatches/wavetable_bank.h"
#include "custompatches/drone_core.h"
#include "drop_core.h"
#if CONFIG_SYNTH_WIRELESS
#include "live_play.h"
#endif
#include "voice_config.h"
#include "seq_clamp.h"
#include "display_seq.h"

#define FULL_VOICE_AMP 1.0f
#define WAVE_VOICES_MAY_HAVE_SEVERAL_OSCS CONFIG_SEQ_MELODIC_AMY_NATIVE_LFO

seq_drum_engine_t s_drum_engine = SEQ_DRUM_ENGINE_DEFAULT;

enum {
    JUNO_SHAKER         = 46,
    JUNO_DRUM_BOOMS     = 58,
    JUNO_HAND_CLAPS     = 61,
    JUNO_PERC_PLUCK     = 70,
    DX7_VIBE            = 148,
    DX7_MARIMBA         = 149,
    DX7_XYLOPHONE       = 215,
    DX7_BELLS           = 219,
    DX7_COW_BELL        = 220,
    DX7_BLOCK           = 221,
    DX7_LOG_DRUM        = 223,
    DX7_BASS_DRUM_SNARE = 245,
};

uint16_t seq_drum_default_patch(uint8_t track)
{
    static const uint16_t default_patches[SEQ_DRUM_ROLE_COUNT] = {
        [SEQ_DRUM_ROLE_KICK]       = JUNO_DRUM_BOOMS,
        [SEQ_DRUM_ROLE_SNARE]      = DX7_BASS_DRUM_SNARE,
        [SEQ_DRUM_ROLE_HAT]        = DX7_BLOCK,
        [SEQ_DRUM_ROLE_PERCUSSION] = DX7_COW_BELL,
    };
    return default_patches[seq_track_drum_role(track)];
}

#if CONFIG_SYNTH_DRUM_SYNTH_MODE
static const uint16_t s_drum_synth_patches[] = {
    DX7_BASS_DRUM_SNARE,
    DX7_BLOCK,
    DX7_LOG_DRUM,
    DX7_COW_BELL,
    DX7_MARIMBA,
    DX7_XYLOPHONE,
    DX7_VIBE,
    DX7_BELLS,
    JUNO_DRUM_BOOMS,
    JUNO_HAND_CLAPS,
    JUNO_SHAKER,
    JUNO_PERC_PLUCK,
};

static const patch_domain_t s_drum_synth_patch_domain = {
    .list  = s_drum_synth_patches,
    .count = sizeof(s_drum_synth_patches) / sizeof(s_drum_synth_patches[0]),
};
#endif

typedef struct {
    const char *name;
    uint16_t    first_preset, preset_count;
    uint16_t    presets[SEQ_DRUM_ROLE_COUNT];
    uint8_t     notes[SEQ_DRUM_ROLE_COUNT];
    const seq_env_t    *eg0[SEQ_DRUM_ROLE_COUNT];
    const seq_env_t    *eg1[SEQ_DRUM_ROLE_COUNT];
    const seq_filter_t *filter[SEQ_DRUM_ROLE_COUNT];
} seq_drum_bank_t;

static const seq_env_t s_808_kick_eg0 =
    { .attack_ms = 2, .decay_ms = 18, .sustain_pct = 68,
      .release_ms = 168, .eg_type = ENVELOPE_DX7 };
static const seq_env_t s_808_kick_eg1 =
    { .attack_ms = 2, .decay_ms = 19, .sustain_pct = 100,
      .release_ms = 249, .eg_type = ENVELOPE_DX7 };
static const seq_filter_t s_808_kick_filter =
    { .filter_type = SEQ_FILTER_LPF24, .cutoff_hz = 279.0f,
      .resonance = 1.75f, .enabled = true, .ks_feedback = 0.0f,
      .eg_depth = { [SEQ_EG1] = { [SEQ_EG_TARGET_CUTOFF] = -2.0f } } };
static const seq_filter_t s_808_hat_filter =
    { .filter_type = SEQ_FILTER_HPF, .cutoff_hz = 3000.0f,
      .resonance = 0.5f, .enabled = true, .ks_feedback = 0.0f };

static const seq_env_t s_default_drum_eg0 =
    { .attack_ms = VOICE_ENV_ATTACK_MIN_MS, .decay_ms = 0, .sustain_pct = 100,
      .release_ms = 250, .eg_type = ENVELOPE_LINEAR };

static const seq_env_t s_default_drum_eg1 =
    { .attack_ms = VOICE_ENV_ATTACK_MIN_MS, .decay_ms = 40, .sustain_pct = 0,
      .release_ms = 40, .eg_type = ENVELOPE_TRUE_EXPONENTIAL };

static const seq_filter_t s_default_drum_filter = { .enabled = false };

#define BY_DRUM_ROLE(kick, snare, hat, perc) \
    { [SEQ_DRUM_ROLE_KICK] = (kick), [SEQ_DRUM_ROLE_SNARE]      = (snare), \
      [SEQ_DRUM_ROLE_HAT]  = (hat),  [SEQ_DRUM_ROLE_PERCUSSION] = (perc) }
#define UNTUNED_BANK_NOTES BY_DRUM_ROLE(39, 45, 53, 82)

enum { ROM_DRUM_BANK = 0, ROM_DRUM_BANK_COUNT = 1 };

static const seq_drum_bank_t s_drum_banks[] = {
    [ROM_DRUM_BANK] = {
      .name = "808", .first_preset = 0, .preset_count = 19,
      .presets = BY_DRUM_ROLE(0, 14, 10, 3), .notes = BY_DRUM_ROLE(56, 31, 71, 62),
      .eg0 = { [SEQ_DRUM_ROLE_KICK] = &s_808_kick_eg0 },
      .eg1 = { [SEQ_DRUM_ROLE_KICK] = &s_808_kick_eg1 },
      .filter = { [SEQ_DRUM_ROLE_KICK] = &s_808_kick_filter,
                  [SEQ_DRUM_ROLE_HAT]  = &s_808_hat_filter } },
    { .name = "909", .first_preset = 256, .preset_count = 17,
      .presets = BY_DRUM_ROLE(256, 268, 260, 258), .notes = UNTUNED_BANK_NOTES },
    { .name = "Linn", .first_preset = 273, .preset_count = 10,
      .presets = BY_DRUM_ROLE(273, 280, 277, 279), .notes = UNTUNED_BANK_NOTES },
    { .name = "MR12", .first_preset = 283, .preset_count = 4,
      .presets = BY_DRUM_ROLE(285, 286, 283, 284), .notes = UNTUNED_BANK_NOTES },
    { .name = "SynFX", .first_preset = 287, .preset_count = 24,
      .presets = BY_DRUM_ROLE(294, 289, 306, 302), .notes = UNTUNED_BANK_NOTES },
    { .name = "Power", .first_preset = 311, .preset_count = 20,
      .presets = BY_DRUM_ROLE(311, 314, 318, 315), .notes = UNTUNED_BANK_NOTES },
    { .name = "Perc", .first_preset = 331, .preset_count = 44,
      .presets = BY_DRUM_ROLE(350, 351, 352, 335), .notes = UNTUNED_BANK_NOTES },
    { .name = "Misc", .first_preset = 375, .preset_count = 17,
      .presets = BY_DRUM_ROLE(388, 381, 376, 379), .notes = UNTUNED_BANK_NOTES },
};
#define SEQ_DRUM_BANK_COUNT ((uint8_t)(sizeof(s_drum_banks) / sizeof(s_drum_banks[0])))

static const seq_drum_bank_t *drum_bank_for_preset(uint16_t preset)
{
    for (uint8_t b = 0; b < SEQ_DRUM_BANK_COUNT; b++) {
        const seq_drum_bank_t *bank = &s_drum_banks[b];
        if (preset >= bank->first_preset &&
            preset < bank->first_preset + bank->preset_count) {
            return bank;
        }
    }
    return NULL;
}

static uint8_t s_selected_drum_bank = ROM_DRUM_BANK;

static inline bool drum_gamma_available(void)
{
#ifdef GAMMA9001
    return drum_cache_available();
#else
    return false;
#endif
}

typedef struct {
    int first;
    int count;
} preset_range_t;

static preset_range_t playable_gamma9001_presets(void)
{
#ifdef GAMMA9001
    if (drum_gamma_available()) {
        return (preset_range_t){ .first = amy_gamma9001_preset_base(),
                                 .count = amy_gamma9001_preset_count() };
    }
#endif
    return (preset_range_t){0};
}

static int rom_drum_preset_count(void)
{
    const int first_wavetable_preset = pcm_wavetable_base;
    return first_wavetable_preset;
}

uint8_t seq_drum_default_note(uint8_t track)
{
    return s_drum_banks[ROM_DRUM_BANK].notes[seq_track_drum_role(track)];
}

uint16_t seq_drum_default_pcm_preset(uint8_t track)
{
    return s_drum_banks[ROM_DRUM_BANK].presets[seq_track_drum_role(track)];
}

static void push_filter_and_the_eg1_it_routes(uint8_t layer_idx, uint8_t track)
{
    sequencer_push_track_filter(layer_idx, track);
}

static void configure_drum_pcm_voice_params(uint8_t layer_idx, uint8_t track)
{
    voice_params_t *vp = seq_track_active_vp(layer_idx, track);
    const seq_drum_bank_t *bank =
        drum_bank_for_preset(s_layers[layer_idx].track_pcm_preset[track]);
    seq_drum_role_t role = seq_track_drum_role(track);
    const seq_env_t    *bank_eg0    = bank ? bank->eg0[role] : NULL;
    const seq_env_t    *bank_eg1    = bank ? bank->eg1[role] : NULL;
    const seq_filter_t *bank_filter = bank ? bank->filter[role] : NULL;

    if (!vp->eg0_authored) {
        vp->eg0 = bank_eg0 ? *bank_eg0 : s_default_drum_eg0;
    }
    if (!vp->eg1_authored) {
        vp->eg1 = bank_eg1 ? *bank_eg1 : s_default_drum_eg1;
    }
    if (!vp->filter_authored) {
        vp->filter = bank_filter ? *bank_filter : s_default_drum_filter;
    }

    sequencer_push_track_eg0(layer_idx, track);
    bool user_or_bank_shaped_eg1 = vp->eg1_authored || bank_eg1;
    if (user_or_bank_shaped_eg1) sequencer_push_track_eg1(layer_idx, track);
    push_filter_and_the_eg1_it_routes(layer_idx, track);
    if (vp->dist_authored) sequencer_push_track_dist(layer_idx, track);
}

#define DRUM_PCM_OSC                  0u
#define DRUM_PCM_MODE_AFTER_OSC_RESET MODE_NONE

static void allocate_drum_pcm_voices(uint8_t layer_idx, uint8_t track)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    amy_event *e = amy_helpers_event_begin();
    e->num_voices     = layer->num_voices;
    e->oscs_per_voice = 1;
    e->synth          = layer->synth_id[track];
    e->synth_flags    = layer->synth_flags;
    amy_helpers_event_send(e);
}

static void reset_drum_pcm_osc(uint8_t layer_idx, uint8_t track)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth     = s_layers[layer_idx].synth_id[track];
    e->reset_osc = DRUM_PCM_OSC;
    amy_helpers_event_send(e);
}

static void point_drum_osc_at_loaded_sample(uint8_t layer_idx, uint8_t track)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    amy_event *e = amy_helpers_event_begin();
    e->synth  = layer->synth_id[track];
    e->osc    = DRUM_PCM_OSC;
    e->wave   = PCM;
    e->preset = layer->track_pcm_preset[track];
    if (layer->track_pcm_mode[track] != DRUM_PCM_MODE_AFTER_OSC_RESET)
        e->mode = layer->track_pcm_mode[track];
    amy_helpers_event_send(e);
}

typedef struct {
    uint16_t acquired : 1;
    uint16_t preset   : 15;
} antialias_ladder_t;
static antialias_ladder_t s_antialias_ladder_of_synth[SYNTH_SLOT_COUNT];

static void build_wavetable_voice(const voice_wave_cfg_t *cfg)
{
    if (cfg->synth >= SYNTH_SLOT_COUNT) {
        voice_build_wave(cfg);
        return;
    }
    uint16_t preset = (uint16_t)cfg->wt_preset;
    const antialias_ladder_t previous = s_antialias_ladder_of_synth[cfg->synth];
    bool same_ladder = previous.acquired && previous.preset == preset;
    if (!same_ladder) wavetable_bank_antialias_ladder_acquire(preset);
    s_antialias_ladder_of_synth[cfg->synth] = (antialias_ladder_t){ .acquired = true, .preset = preset };
    voice_build_wave(cfg);
    if (previous.acquired && !same_ladder) wavetable_bank_antialias_ladder_release(previous.preset);
}

static void release_antialias_ladder(uint8_t synth_id)
{
    if (synth_id >= SYNTH_SLOT_COUNT) return;
    const antialias_ladder_t previous = s_antialias_ladder_of_synth[synth_id];
    if (!previous.acquired) return;
    s_antialias_ladder_of_synth[synth_id] = (antialias_ladder_t){ .acquired = false };
    wavetable_bank_antialias_ladder_release(previous.preset);
}

void seq_kill_synth_voices(uint8_t synth_id)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth    = synth_id;
    e->velocity = 0.0f;
    amy_helpers_event_send(e);
}

void seq_free_synth(uint8_t synth_id)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth      = synth_id;
    e->num_voices = 0;
    amy_helpers_event_send(e);
    release_antialias_ladder(synth_id);
}

uint8_t s_built_voice_count[SEQ_MAX_LAYERS][SEQ_MAX_TRACKS];

#define KS_VOICES_DEFAULT 2
static uint8_t s_ks_voices_per_track =
    (CONFIG_SEQ_KS_VOICES_MAX < KS_VOICES_DEFAULT) ? CONFIG_SEQ_KS_VOICES_MAX
                                                   : KS_VOICES_DEFAULT;

static uint8_t track_num_voices(const seq_layer_t *layer, uint8_t track)
{
    if (layer->type != SEQ_LAYER_MELODIC) return layer->num_voices;
    if (layer->track_patch[track] == SEQ_PATCH_KS) return s_ks_voices_per_track;
    uint8_t base_note = layer->track_base_note[track];
    if (!SEQ_NOTE_IS_CHORD_SLOT(base_note)) return layer->num_voices;
    uint8_t chord_tones = seq_chords_count(SEQ_CHORD_SLOT_OF_NOTE(base_note));
    return (chord_tones > layer->num_voices) ? chord_tones : layer->num_voices;
}

bool seq_layer_needs_voice_rebuild(uint8_t layer_idx)
{
    if (layer_idx >= s_num_layers) return false;
    const seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return false;
    for (uint8_t t = 0; t < layer->num_tracks; t++) {
        if (track_num_voices(layer, t) != s_built_voice_count[layer_idx][t]) {
            return true;
        }
    }
    return false;
}

uint8_t sequencer_core_get_ks_voices(void) { return s_ks_voices_per_track; }

void sequencer_core_set_ks_voices(uint8_t voices_per_track)
{
    voices_per_track = SEQ_CLAMP_U8(voices_per_track, 1u, CONFIG_SEQ_KS_VOICES_MAX);
    if (voices_per_track == s_ks_voices_per_track) return;
    s_ks_voices_per_track = voices_per_track;
    for (uint8_t li = 0; li < s_num_layers; li++) {
        if (seq_layer_needs_voice_rebuild(li)) seq_rebuild_layer(li);
    }
}

uint8_t sequencer_core_unison_copies_for(uint16_t patch, uint8_t wanted_copies,
                                         uint8_t num_voices, bool stereo)
{
    if (wanted_copies <= 1u) return 1u;
    if (sequencer_core_is_juno_patch(patch))
        return SEQ_CLAMP_U8(wanted_copies, 1u, VOICE_UNISON_JUNO_MAX_COPIES);
#if WAVE_VOICES_MAY_HAVE_SEVERAL_OSCS
    if (!sequencer_core_is_wave_patch(patch) || patch == SEQ_PATCH_KS) return 1u;
    _Static_assert(VOICE_UNISON_MAX_COPIES <= AMY_UNISON_MAX, "one osc renders every copy");
    uint8_t max_oscs_per_voice = SEQ_TRACK_OSC_BUDGET / (num_voices ? num_voices : 1u);
    if (voice_unison_oscs_per_voice(wanted_copies, stereo) > max_oscs_per_voice) return 1u;
    return SEQ_CLAMP_U8(wanted_copies, 1u, VOICE_UNISON_MAX_COPIES);
#else
    return 1u;
#endif
}

static uint8_t effective_unison_copies(uint16_t patch, const voice_unison_t *unison,
                                       uint8_t voices)
{
    return sequencer_core_unison_copies_for(patch, unison->bypass ? 1u : unison->count,
                                            voices, unison->stereo);
}

uint8_t sequencer_core_unison_max_for(uint16_t patch, uint8_t num_voices, bool stereo)
{
    uint8_t max_copies = sequencer_core_unison_copies_for(patch, VOICE_UNISON_MAX_COPIES,
                                                          num_voices, stereo);
    return (max_copies > 1u) ? max_copies : 0u;
}

static uint8_t track_built_voices(uint8_t layer_idx, uint8_t track)
{
    uint8_t built_voices = s_built_voice_count[layer_idx][track];
    bool never_built = built_voices == 0u;
    return never_built ? track_num_voices(&s_layers[layer_idx], track) : built_voices;
}

uint8_t seq_track_unison_copies(uint8_t layer_idx, uint8_t track)
{
    if (!seq_track_exists(layer_idx, track)) return 1u;
    const seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return 1u;
    voice_unison_t unison = sequencer_core_get_track_unison(layer_idx, track);
    return effective_unison_copies(layer->track_patch[track], &unison,
                                   track_built_voices(layer_idx, track));
}

bool sequencer_core_voice_layout(uint16_t patch, uint8_t unison_copies, bool stereo,
                                 seq_voice_layout_t *out)
{
    uint8_t audible_osc_mask = 0;
    if (!sequencer_core_has_voice_layout(patch, &audible_osc_mask)) return false;
    seq_voice_layout_t layout = { .audible_osc_mask     = audible_osc_mask,
                                  .filter_amp_osc_mask  = audible_osc_mask,
                                  .unison_head_osc_mask = 0u };
#if !CONFIG_SEQ_LFO_SHARED
    (void)sequencer_core_has_native_lfo_carrier(patch, &layout.lfo_carrier_osc);
#endif
    if (unison_copies > 1u) {
#if !CONFIG_SEQ_LFO_SHARED
        layout.lfo_carrier_osc      = (uint8_t)(voice_unison_oscs_per_voice(unison_copies, stereo)
                                                - VOICE_NATIVE_LFO_OSCS);
#endif
        layout.audible_osc_mask     = voice_unison_audible_osc_mask(unison_copies, stereo);
        layout.unison_head_osc_mask = layout.audible_osc_mask;
        layout.filter_amp_osc_mask  = layout.audible_osc_mask;
    }
    if (out) *out = layout;
    return true;
}

bool seq_track_voice_layout(uint8_t layer_idx, uint8_t track,
                            seq_voice_layout_t *out)
{
    if (!seq_track_exists(layer_idx, track)) return false;
    return sequencer_core_voice_layout(s_layers[layer_idx].track_patch[track],
                                       seq_track_unison_copies(layer_idx, track),
                                       sequencer_core_get_track_unison(layer_idx, track).stereo,
                                       out);
}

void sequencer_core_set_track_wt_frame(uint8_t layer_idx, uint8_t track, uint8_t frame)
{
    if (!seq_track_exists(layer_idx, track)) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return;
    frame = SEQ_CLAMP_U8(frame, SEQ_WT_FRAME_UNSET, SEQ_WT_FRAME_LAST);
    if (layer->track_wt_frame[track] == frame) return;
    layer->track_wt_frame[track] = frame;
    if (track < layer->num_tracks) seq_emit_track(layer_idx, track);
}

void sequencer_core_set_layer_wt_frame(uint8_t layer_idx, uint8_t frame)
{
    for (uint8_t t = 0; t < SEQ_MAX_TRACKS; t++)
        sequencer_core_set_track_wt_frame(layer_idx, t, frame);
}

uint8_t sequencer_core_get_track_wt_frame(uint8_t layer_idx, uint8_t track)
{
    if (!seq_track_exists(layer_idx, track)) return SEQ_WT_FRAME_UNSET;
    return s_layers[layer_idx].track_wt_frame[track];
}

voice_unison_t sequencer_core_get_track_unison(uint8_t layer_idx, uint8_t track)
{
    if (!seq_track_exists(layer_idx, track)) return voice_unison_defaults();
    const voice_unison_t *stored = &s_layers[layer_idx].track_unison[track];
    bool never_set = stored->count == VOICE_UNISON_COUNT_UNSET;
    return never_set ? voice_unison_defaults() : *stored;
}

static bool live_unison_params_differ(const voice_unison_t *a, const voice_unison_t *b)
{
    return a->detune_cents     != b->detune_cents ||
           a->stack            != b->stack ||
           a->phase_random     != b->phase_random ||
           a->shift            != b->shift ||
           a->spread_pct       != b->spread_pct ||
           a->blend_pct        != b->blend_pct ||
           a->frame_spread_pct != b->frame_spread_pct;
}

typedef struct {
    bool    needs_rebuild;
    uint8_t live_push_track_mask;
} unison_change_t;
_Static_assert(SEQ_MAX_TRACKS <= 8, "live_push_track_mask is uint8_t");

static unison_change_t store_unison(uint8_t layer_idx, uint8_t first_track,
                                    uint8_t end_track, const voice_unison_t *requested)
{
    seq_layer_t *layer = &s_layers[layer_idx];
    const voice_unison_t unison = voice_unison_clamped(requested, 1u);
    unison_change_t change = {0};
    for (uint8_t track = first_track; track < end_track; track++) {
        const voice_unison_t old = sequencer_core_get_track_unison(layer_idx, track);
        layer->track_unison[track] = unison;
        bool has_synth = track < layer->num_tracks;
        if (!has_synth) continue;

        uint16_t patch      = layer->track_patch[track];
        uint8_t  voices     = track_built_voices(layer_idx, track);
        uint8_t  old_copies = effective_unison_copies(patch, &old, voices);
        uint8_t  copies     = effective_unison_copies(patch, &unison, voices);
        if (voice_unison_osc_layout_differs(old_copies, old.stereo, copies, unison.stereo)) {
            change.needs_rebuild = true;
        } else if (copies > 1u && live_unison_params_differ(&unison, &old)) {
            change.live_push_track_mask |= (uint8_t)(1u << track);
        }
    }
    return change;
}

static void apply_unison_change(uint8_t layer_idx, unison_change_t change)
{
    if (change.needs_rebuild) {
        seq_rebuild_layer(layer_idx);
        return;
    }
    const seq_layer_t *layer = &s_layers[layer_idx];
    for (uint8_t track = 0; track < layer->num_tracks; track++) {
        if (!(change.live_push_track_mask & (1u << track))) continue;
        voice_unison_t unison = sequencer_core_get_track_unison(layer_idx, track);
        unison.count = seq_track_unison_copies(layer_idx, track);
        voice_push_unison_in_place(layer->synth_id[track], layer->track_patch[track],
                                   &unison, FULL_VOICE_AMP);
    }
}

void sequencer_core_set_track_unison(uint8_t layer_idx, uint8_t track,
                                     const voice_unison_t *unison)
{
    if (!unison || !seq_track_exists(layer_idx, track)) return;
    if (s_layers[layer_idx].type != SEQ_LAYER_MELODIC) return;
    apply_unison_change(layer_idx,
                        store_unison(layer_idx, track, (uint8_t)(track + 1u), unison));
}

void sequencer_core_set_layer_unison(uint8_t layer_idx, const voice_unison_t *unison)
{
    if (!unison || layer_idx >= s_num_layers) return;
    if (s_layers[layer_idx].type != SEQ_LAYER_MELODIC) return;
    apply_unison_change(layer_idx, store_unison(layer_idx, 0u, SEQ_MAX_TRACKS, unison));
}

uint8_t sequencer_core_track_unison_max(uint8_t layer_idx, uint8_t track)
{
    if (!seq_track_exists(layer_idx, track)) return 0u;
    const seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return 0u;
    return sequencer_core_unison_max_for(layer->track_patch[track],
                                         track_built_voices(layer_idx, track),
                                         sequencer_core_get_track_unison(layer_idx, track).stereo);
}

typedef struct {
    uint8_t  synth;
    uint16_t patch;
    uint8_t  num_voices;
    uint32_t patch_string_flags;
    bool     ks_feedback_authored;
    float    ks_feedback;
    float    ks_pluck_duty_offset;
    const voice_unison_t *unison;
} patch_load_t;

static uint16_t amy_wave_of_patch(uint16_t patch)
{
    static const uint16_t s_amy_waves[SEQ_PATCH_WAVE_MAX - SEQ_PATCH_WAVE_BASE + 1] = {
        [SEQ_PATCH_SINE     - SEQ_PATCH_WAVE_BASE] = SINE,
        [SEQ_PATCH_SAW_DOWN - SEQ_PATCH_WAVE_BASE] = SAW_DOWN,
        [SEQ_PATCH_SAW_UP   - SEQ_PATCH_WAVE_BASE] = SAW_UP,
        [SEQ_PATCH_PULSE    - SEQ_PATCH_WAVE_BASE] = PULSE,
        [SEQ_PATCH_TRIANGLE - SEQ_PATCH_WAVE_BASE] = TRIANGLE,
        [SEQ_PATCH_NOISE    - SEQ_PATCH_WAVE_BASE] = NOISE,
        [SEQ_PATCH_KS       - SEQ_PATCH_WAVE_BASE] = KS,
    };
    if (sequencer_core_is_wavetable_patch(patch)) return WAVETABLE;
    bool is_basic_wave = patch >= SEQ_PATCH_WAVE_BASE && patch <= SEQ_PATCH_WAVE_MAX;
    return is_basic_wave ? s_amy_waves[patch - SEQ_PATCH_WAVE_BASE] : SINE;
}

static uint8_t wave_oscs_per_voice(const voice_unison_t *unison)
{
#if WAVE_VOICES_MAY_HAVE_SEVERAL_OSCS
    if (!unison) return voice_unison_oscs_per_voice(1u, false);
    return voice_unison_oscs_per_voice(unison->count ? unison->count : 1u, unison->stereo);
#else
    return 1u;
#endif
}

static void build_wave_voice(const patch_load_t *load, uint16_t wave_patch)
{
    bool is_wavetable = sequencer_core_is_wavetable_patch(wave_patch);
    voice_wave_cfg_t cfg = {
        .synth                = load->synth,
        .num_voices           = load->num_voices,
        .oscs_per_voice       = wave_oscs_per_voice(load->unison),
        .wave                 = amy_wave_of_patch(wave_patch),
        .amp_const            = FULL_VOICE_AMP,
        .amp_vel              = 1.0f,
        .ks_feedback_authored = load->ks_feedback_authored,
        .ks_feedback          = load->ks_feedback,
        .ks_pluck_duty_offset = load->ks_pluck_duty_offset,
        .wt_preset            = is_wavetable
                                    ? (int16_t)wavetable_bank_preset_for_patch(wave_patch)
                                    : VOICE_WT_PRESET_NONE,
        .unison               = load->unison,
    };
    if (is_wavetable) {
        build_wavetable_voice(&cfg);
    } else {
        voice_build_wave(&cfg);
        release_antialias_ladder(load->synth);
    }
}

static void configure_melodic_eg0(uint8_t layer_idx, uint8_t rows)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    for (uint8_t t = 0; t < rows; t++) {
        bool patch_has_no_envelope = sequencer_core_is_wave_patch(layer->track_patch[t]);
        if (seq_track_active_vp(layer_idx, t)->eg0_authored || patch_has_no_envelope) {
            sequencer_push_track_eg0(layer_idx, t);
        }
    }
}

static void configure_melodic_eg1(uint8_t layer_idx, uint8_t rows)
{
    for (uint8_t t = 0; t < rows; t++) {
        if (seq_track_active_vp(layer_idx, t)->eg1_authored) {
            sequencer_push_track_eg1(layer_idx, t);
        }
    }
}

static void configure_melodic_filter(uint8_t layer_idx, uint8_t rows)
{
    for (uint8_t t = 0; t < rows; t++) {
        if (seq_track_active_vp(layer_idx, t)->filter_authored) {
            push_filter_and_the_eg1_it_routes(layer_idx, t);
#if CONFIG_SEQ_MELODIC_DISABLE_DEFAULT_LPF
        } else {
            amy_event *e = amy_helpers_event_begin();
            e->synth       = s_layers[layer_idx].synth_id[t];
            e->filter_type = FILTER_NONE;
            amy_helpers_event_send(e);
#endif
        }
    }
}

static void configure_melodic_dist(uint8_t layer_idx, uint8_t rows)
{
    for (uint8_t t = 0; t < rows; t++) {
        if (seq_track_active_vp(layer_idx, t)->dist_authored)
            sequencer_push_track_dist(layer_idx, t);
    }
}

voice_params_t *seq_track_active_vp(uint8_t layer_idx, uint8_t track)
{
    if (layer_idx >= s_num_layers) layer_idx = 0;
    if (track >= SEQ_MAX_TRACKS) track = 0;
    seq_layer_t *layer = &s_layers[layer_idx];
    return (layer->vp_source[track] == SEQ_VP_SRC_LAYER) ? &layer->layer_vp
                                                         : &layer->track_vp[track];
}

seq_env_t *seq_track_eg0(uint8_t layer_idx, uint8_t track)
{
    return &seq_track_active_vp(layer_idx, track)->eg0;
}

seq_env_t *seq_track_eg1(uint8_t layer_idx, uint8_t track)
{
    return &seq_track_active_vp(layer_idx, track)->eg1;
}

static uint16_t voices_within_osc_budget(uint16_t patch, uint16_t num_voices)
{
    uint16_t oscs_per_voice = amy_patch_oscs_per_voice(patch);
    bool unknown_patch = oscs_per_voice == 0;
    if (unknown_patch) return num_voices;
    uint16_t max_voices = SEQ_TRACK_OSC_BUDGET / oscs_per_voice;
    if (max_voices < 1) max_voices = 1;
    if (num_voices > max_voices) {
        ESP_LOGW(TAG, "patch %u: %u oscs/voice, clamping %u -> %u voices "
                      "(budget %u oscs/track)",
                 (unsigned)patch, (unsigned)oscs_per_voice, (unsigned)num_voices,
                 (unsigned)max_voices, (unsigned)SEQ_TRACK_OSC_BUDGET);
        return max_voices;
    }
    return num_voices;
}

uint16_t sequencer_core_clamp_patch_voices(uint16_t patch, uint16_t wanted_voices)
{
    bool is_amy_patch_string = patch < SEQ_PATCH_WAVE_BASE;
    return is_amy_patch_string ? voices_within_osc_budget(patch, wanted_voices) : wanted_voices;
}

static bool build_preset_voice(const patch_load_t *load)
{
    uint16_t patch = load->patch;
    if (sequencer_core_is_bass_patch(patch)) {
        bass_preset_configure_track(load->synth, patch, load->num_voices);
        return true;
    }
#if CONFIG_SYNTH_CUSTOM_FM
    if (patch == SEQ_PATCH_FM_CUSTOM) {
        fm_voice_configure_track(load->synth, load->num_voices, &fm_custom_voice);
        return true;
    }
    if (sequencer_core_is_fm_patch(patch)) {
        fm_preset_configure_track(load->synth, patch, load->num_voices);
        return true;
    }
#endif
#if CONFIG_SYNTH_ADDITIVE
    if (patch == SEQ_PATCH_ADDITIVE_CUSTOM) {
        additive_voice_configure_track(load->synth, load->num_voices, &additive_custom_voice);
        return true;
    }
    if (sequencer_core_is_additive_patch(patch)) {
        additive_preset_configure_track(load->synth, patch, load->num_voices);
        return true;
    }
#endif
    return false;
}

static void load_patch_string(const patch_load_t *load)
{
    amy_send_patch(load->synth, load->patch,
                   voices_within_osc_budget(load->patch, load->num_voices),
                   load->patch_string_flags);
    if (load->unison && sequencer_core_is_juno_patch(load->patch))
        voice_push_unison_in_place(load->synth, load->patch, load->unison, FULL_VOICE_AMP);
}

typedef enum { BUS_FX_UNTOUCHED, BUS_FX_OVERWRITTEN } bus_fx_effect_t;

__attribute__((warn_unused_result))
static bus_fx_effect_t apply_patch(const patch_load_t *load)
{
    uint16_t patch = sequencer_core_patch_unavailable(load->patch) ? SEQ_PATCH_SINE
                                                                   : load->patch;
    if (sequencer_core_is_wave_patch(patch)) {
        build_wave_voice(load, patch);
        return BUS_FX_UNTOUCHED;
    }
    bool is_patch_string = !build_preset_voice(load);
    if (is_patch_string) load_patch_string(load);
    release_antialias_ladder(load->synth);
    return is_patch_string ? BUS_FX_OVERWRITTEN : BUS_FX_UNTOUCHED;
}

static void reload_synth_slot(const patch_load_t *load)
{
    seq_kill_synth_voices(load->synth);
    if (apply_patch(load) == BUS_FX_OVERWRITTEN) amy_fx_restore_bus_of_synth(load->synth);
}

static void push_portamento(const seq_layer_t *layer, uint8_t rows)
{
    for (uint8_t t = 0; t < rows; t++) {
        amy_event *e = amy_helpers_event_begin();
        e->synth         = layer->synth_id[t];
        e->portamento_ms = layer->portamento_ms;
        amy_helpers_event_send(e);
    }
}

void sequencer_core_push_melodic_portamento(uint8_t layer_idx)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    push_portamento(layer, layer->num_tracks);
}

static const uint8_t s_dx7_patch_algorithm[SEQ_PATCH_DX7_MAX - SEQ_PATCH_DX7_BASE + 1] = {
    22, 22, 18,  2,  2, 15,  2, 19, 18,  3,  5,  8, 16, 18, 16, 17,
    32, 19,  5,  3, 23,  7,  2, 16,  5,  5, 15, 16, 18,  7,  5, 10,
    18,  3, 12,  5,  5,  5, 31, 30,  3,  3,  4,  4, 29, 29,  5, 29,
     3, 25,  6, 16,  3,  8, 14, 14, 14,  3, 14,  8,  3,  3, 17, 17,
     5, 18,  3, 17, 18,  2,  2,  2, 15,  2,  2, 22,  2, 22,  8, 22,
     6,  1,  1,  7,  5,  7,  5,  7,  6, 16, 17, 27,  6, 18,  7, 14,
    22, 22, 22,  1, 16,  7,  2,  5, 22, 22, 22,  3, 25, 25,  3,  9,
     3,  5,  5,  5,  5,  3,  5,  1, 32, 18, 31,  1,  7, 17, 17, 16,
};

static bool is_dx7_patch(uint16_t patch)
{
    return patch >= SEQ_PATCH_DX7_BASE && patch <= SEQ_PATCH_DX7_MAX;
}

static bool is_fm_preset(uint16_t patch)
{
#if CONFIG_SYNTH_CUSTOM_FM
    return patch >= SEQ_PATCH_FM_BASE && patch < SEQ_PATCH_FM_CUSTOM;
#else
    return false;
#endif
}

static int fm_algo_of_patch(uint16_t patch)
{
    if (is_dx7_patch(patch)) return s_dx7_patch_algorithm[patch - SEQ_PATCH_DX7_BASE];
    if (is_fm_preset(patch)) return FM_ALGO_OF_PRESETS;
    return SEQ_FM_ALGO_NONE;
}

static int current_fm_algo(const seq_layer_t *layer)
{
    for (uint8_t t = 0; t < layer->num_tracks; t++) {
        int patch_algo = fm_algo_of_patch(layer->track_patch[t]);
        if (patch_algo == SEQ_FM_ALGO_NONE) continue;
        return (layer->fm_algo_override != SEQ_FM_ALGO_FROM_PATCH) ? layer->fm_algo_override
                                                                   : patch_algo;
    }
    return SEQ_FM_ALGO_NONE;
}

static void undo_dx7_eg_type_forced_by_algorithm(amy_event *e)
{
    e->eg_type[SEQ_EG0] = ENVELOPE_NORMAL;
}

static void push_fm_algo_override(const seq_layer_t *layer, uint8_t rows)
{
    if (layer->fm_algo_override == SEQ_FM_ALGO_FROM_PATCH) return;
    for (uint8_t t = 0; t < rows; t++) {
        uint16_t patch = layer->track_patch[t];
        if (fm_algo_of_patch(patch) == SEQ_FM_ALGO_NONE) continue;
        amy_event *e = amy_helpers_event_begin();
        e->synth     = layer->synth_id[t];
        e->osc       = FM_CONTROL_OSC;
        e->algorithm = layer->fm_algo_override;
        if (is_fm_preset(patch)) undo_dx7_eg_type_forced_by_algorithm(e);
        amy_helpers_event_send(e);
    }
}

static void configure_drum_pcm_rows(uint8_t layer_idx, uint8_t rows)
{
    drum_cache_load_used_release_unused_presets();
    for (uint8_t t = 0; t < rows; t++) {
        allocate_drum_pcm_voices(layer_idx, t);
        point_drum_osc_at_loaded_sample(layer_idx, t);
    }
    for (uint8_t t = 0; t < rows; t++) {
        configure_drum_pcm_voice_params(layer_idx, t);
    }
}

typedef enum { VOICES_AS_STORED, VOICES_WITHIN_OSC_BUDGET } drum_synth_voices_t;

static void load_drum_synth_patch(const seq_layer_t *layer, uint8_t track,
                                  drum_synth_voices_t voices)
{
    uint16_t patch      = layer->track_patch[track];
    uint16_t num_voices = layer->num_voices;
    seq_kill_synth_voices(layer->synth_id[track]);
    if (voices == VOICES_WITHIN_OSC_BUDGET) num_voices = voices_within_osc_budget(patch, num_voices);
    amy_send_patch(layer->synth_id[track], patch, num_voices, layer->synth_flags);
}

static void configure_drum_synth_rows(uint8_t layer_idx, uint8_t rows)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    for (uint8_t t = 0; t < rows; t++) {
        load_drum_synth_patch(layer, t, VOICES_AS_STORED);
    }
    amy_fx_restore_bus_of_synth(layer->synth_id[0]);
}

static bus_fx_effect_t apply_melodic_track_patch(uint8_t layer_idx, uint8_t track)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    uint8_t voices = track_num_voices(layer, track);
    seq_kill_synth_voices(layer->synth_id[track]);

    uint16_t patch = layer->track_patch[track];
    const voice_params_t *vp = seq_track_active_vp(layer_idx, track);
    voice_unison_t unison = sequencer_core_get_track_unison(layer_idx, track);
    unison.count = effective_unison_copies(patch, &unison, voices);

    bus_fx_effect_t bus_fx = apply_patch(&(patch_load_t){
        .synth                = layer->synth_id[track],
        .patch                = patch,
        .num_voices           = voices,
        .patch_string_flags   = layer->synth_flags,
        .ks_feedback_authored = vp->filter_authored,
        .ks_feedback          = vp->filter.ks_feedback,
        .ks_pluck_duty_offset = vp->filter.ks_pluck_duty_offset,
        .unison               = &unison,
    });
    s_built_voice_count[layer_idx][track] = voices;
    return bus_fx;
}

static void configure_melodic_rows(uint8_t layer_idx, uint8_t rows)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    bus_fx_effect_t bus_fx = BUS_FX_UNTOUCHED;
    for (uint8_t t = 0; t < rows; t++) {
        if (apply_melodic_track_patch(layer_idx, t) == BUS_FX_OVERWRITTEN)
            bus_fx = BUS_FX_OVERWRITTEN;
    }
    if (bus_fx == BUS_FX_OVERWRITTEN) amy_fx_restore_bus_of_synth(layer->synth_id[0]);
    configure_melodic_eg0(layer_idx, rows);
    configure_melodic_eg1(layer_idx, rows);
    configure_melodic_filter(layer_idx, rows);
    configure_melodic_dist(layer_idx, rows);
    sequencer_configure_melodic_lfo(layer_idx, rows);
    push_portamento(layer, rows);
    push_fm_algo_override(layer, rows);
}

void seq_configure_layer_synths(uint8_t layer_idx)
{
    seq_configure_layer_synths_up_to(layer_idx, s_layers[layer_idx].num_tracks);
}

void seq_configure_layer_synths_up_to(uint8_t layer_idx, uint8_t rows)
{
    if (s_layers[layer_idx].type != SEQ_LAYER_DRUM) {
        configure_melodic_rows(layer_idx, rows);
    } else if (s_drum_engine == SEQ_DRUM_PCM) {
        configure_drum_pcm_rows(layer_idx, rows);
    } else {
        configure_drum_synth_rows(layer_idx, rows);
    }
}

void seq_rebuild_layer(uint8_t layer_idx)
{
    /* Keep the schedule empty meanwhile: a note-on here leaves an oscillator no kill reaches. */
    seq_clear_layer_schedule(layer_idx);
    seq_configure_layer_synths(layer_idx);
    seq_resync_layer(layer_idx);
}

static bool every_track_plays(const seq_layer_t *layer, uint16_t patch)
{
    for (uint8_t t = 0; t < SEQ_MAX_TRACKS; t++) {
        if (layer->track_patch[t] != patch) return false;
    }
    return true;
}

uint16_t sequencer_core_get_layer_patch(uint8_t layer_idx)
{
    if (layer_idx >= s_num_layers) return s_last_chosen_melodic_patch;
    return s_layers[layer_idx].patch;
}

void sequencer_core_set_layer_patch(uint8_t layer_idx, uint16_t patch_number)
{
    if (layer_idx >= s_num_layers) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return;
    patch_number = SEQ_CLAMP_U16(patch_number, 0, SEQ_PATCH_MAX);
    if (layer->patch == patch_number && every_track_plays(layer, patch_number)) return;
    layer->patch = patch_number;
    for (uint8_t t = 0; t < SEQ_MAX_TRACKS; t++) layer->track_patch[t] = patch_number;
    layer->fm_algo_override = SEQ_FM_ALGO_FROM_PATCH;
    s_last_chosen_melodic_patch = patch_number;
    seq_rebuild_layer(layer_idx);
    ESP_LOGI(TAG, "L%u patch -> %u", (unsigned)layer_idx + 1u, (unsigned)patch_number);
}

uint16_t sequencer_core_get_melodic_track_patch(uint8_t layer_idx, uint8_t track)
{
    if (!seq_track_exists(layer_idx, track)) return s_last_chosen_melodic_patch;
    return s_layers[layer_idx].track_patch[track];
}

void sequencer_core_set_melodic_track_patch(uint8_t layer_idx, uint8_t track,
                                            uint16_t patch_number)
{
    if (!seq_track_exists(layer_idx, track)) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return;
    patch_number = SEQ_CLAMP_U16(patch_number, 0, SEQ_PATCH_MAX);
    if (layer->track_patch[track] == patch_number) return;
    layer->track_patch[track] = patch_number;
    if (track == 0) layer->patch = patch_number;
    layer->fm_algo_override = SEQ_FM_ALGO_FROM_PATCH;
    s_last_chosen_melodic_patch = patch_number;
    seq_rebuild_layer(layer_idx);
    ESP_LOGI(TAG, "L%u T%u patch -> %u", (unsigned)layer_idx + 1u,
             (unsigned)track + 1u, (unsigned)patch_number);
}

seq_patch_scope_t sequencer_core_get_patch_scope(uint8_t layer_idx)
{
    if (layer_idx >= s_num_layers) return SEQ_PATCH_SCOPE_LAYER;
    return (seq_patch_scope_t)s_layers[layer_idx].patch_scope;
}

static void give_every_track_the_layer_sound(uint8_t layer_idx)
{
    const seq_layer_t *layer = &s_layers[layer_idx];
    voice_unison_t first_track_unison = sequencer_core_get_track_unison(layer_idx, 0);
    unison_change_t change = store_unison(layer_idx, 0u, SEQ_MAX_TRACKS, &first_track_unison);
    if (every_track_plays(layer, layer->patch)) {
        apply_unison_change(layer_idx, change);
    } else {
        sequencer_core_set_layer_patch(layer_idx, layer->patch);
    }
}

void sequencer_core_set_patch_scope(uint8_t layer_idx, seq_patch_scope_t scope)
{
    if (layer_idx >= s_num_layers) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return;
    if (scope > SEQ_PATCH_SCOPE_TRACK) return;
    layer->patch_scope = (uint8_t)scope;
    if (scope == SEQ_PATCH_SCOPE_LAYER) give_every_track_the_layer_sound(layer_idx);
    ESP_LOGI(TAG, "L%u patch scope -> %s", (unsigned)layer_idx + 1u,
             scope == SEQ_PATCH_SCOPE_TRACK ? "TRACK" : "LAYER");
}

void sequencer_core_reload_layer_synth(uint8_t layer_idx)
{
    if (layer_idx >= s_num_layers) return;
    if (s_layers[layer_idx].type != SEQ_LAYER_MELODIC) return;
    seq_rebuild_layer(layer_idx);
    ESP_LOGI(TAG, "L%u synth reloaded (preview cancel)", (unsigned)layer_idx + 1u);
}

#if CONFIG_SYNTH_CUSTOM_FM
void sequencer_core_fm_voice_changed(fm_push_scope_t fm_push_scope)
{
    for (uint8_t i = 0; i < s_num_layers; i++) {
        seq_layer_t *layer = &s_layers[i];
        if (layer->type != SEQ_LAYER_MELODIC) continue;
        for (uint8_t t = 0; t < layer->num_tracks; t++) {
            if (layer->track_patch[t] != SEQ_PATCH_FM_CUSTOM) continue;
            fm_voice_push(layer->synth_id[t], &fm_custom_voice, fm_push_scope);
        }
    }
    arp_core_fm_voice_changed(fm_push_scope);
    drone_core_fm_voice_changed(fm_push_scope);
    drop_core_fm_voice_changed(fm_push_scope);
#if CONFIG_SYNTH_WIRELESS
    live_play_fm_voice_changed(fm_push_scope);
#endif
}

static bool any_track_plays(const seq_layer_t *layer, uint16_t patch)
{
    for (uint8_t t = 0; t < layer->num_tracks; t++) {
        if (layer->track_patch[t] == patch) return true;
    }
    return false;
}
#endif

_Static_assert(SEQ_FM_ALGO_CUSTOM == DISPLAY_BANNER_ALGO_CUSTOM,
               "the UI shows the returned algorithm as a banner code");

int sequencer_core_cycle_layer_fm_algo(uint8_t layer_idx, int dir)
{
    if (layer_idx >= s_num_layers) return SEQ_FM_ALGO_NONE;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_MELODIC) return SEQ_FM_ALGO_NONE;

    int step = (dir > 0) ? 1 : -1;

#if CONFIG_SYNTH_CUSTOM_FM
    if (any_track_plays(layer, SEQ_PATCH_FM_CUSTOM)) {
        uint8_t algo = fm_voice_step_algorithm(&fm_custom_voice, step);
        sequencer_core_fm_voice_changed(FM_PUSH_ROUTING);
        return (algo == FM_ALGO_CUSTOM) ? SEQ_FM_ALGO_CUSTOM : (int)algo;
    }
#endif
    int current = current_fm_algo(layer);
    if (current == SEQ_FM_ALGO_NONE) return SEQ_FM_ALGO_NONE;

    int algo = (current + step + (int)amy_num_algorithms) % (int)amy_num_algorithms;
    layer->fm_algo_override = (uint8_t)algo;
    push_fm_algo_override(layer, layer->num_tracks);
    ESP_LOGI(TAG, "L%u FM algo -> %d", (unsigned)layer_idx + 1u, algo);
    return algo;
}

#if CONFIG_SYNTH_ADDITIVE
void sequencer_core_additive_voice_changed(void)
{
    for (uint8_t i = 0; i < s_num_layers; i++) {
        seq_layer_t *layer = &s_layers[i];
        if (layer->type != SEQ_LAYER_MELODIC) continue;
        for (uint8_t t = 0; t < layer->num_tracks; t++) {
            if (layer->track_patch[t] != SEQ_PATCH_ADDITIVE_CUSTOM) continue;
            additive_voice_push_ratios_and_levels(layer->synth_id[t], &additive_custom_voice);
        }
    }
    arp_core_additive_voice_changed();
    drone_core_additive_voice_changed();
}
#endif

void sequencer_core_set_drum_patch(uint8_t layer_idx, uint8_t track,
                                   uint16_t patch_number)
{
    if (!seq_track_exists(layer_idx, track)) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_DRUM) return;
    if (layer->track_patch[track] == patch_number) return;

    layer->track_patch[track] = patch_number;
    if (track == 0) layer->patch = patch_number;

    if (s_drum_engine == SEQ_DRUM_PCM) {
        ESP_LOGI(TAG, "drum L%u T%u patch -> %u (stored; PCM active)",
                 layer_idx + 1u, track + 1u, (unsigned)patch_number);
        return;
    }

    seq_clear_layer_step_tags(layer_idx);
    load_drum_synth_patch(layer, track, VOICES_WITHIN_OSC_BUDGET);
    seq_resync_layer(layer_idx);

    amy_fx_restore_bus_of_synth(layer->synth_id[track]);

    ESP_LOGI(TAG, "drum L%u T%u patch -> %u",
             layer_idx + 1u, track + 1u, (unsigned)patch_number);
}

uint16_t sequencer_core_get_drum_patch(uint8_t layer_idx, uint8_t track)
{
    if (!seq_track_exists(layer_idx, track)) return 0;
    return s_layers[layer_idx].track_patch[track];
}

uint16_t sequencer_core_cycle_drum_patch(uint8_t layer_idx, uint8_t track,
                                         int dir)
{
#if CONFIG_SYNTH_DRUM_SYNTH_MODE
    if (!seq_track_exists(layer_idx, track)) return 0;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_DRUM) return 0;

    uint16_t next = patch_domain_step(&s_drum_synth_patch_domain, layer->track_patch[track], dir);
    sequencer_core_set_drum_patch(layer_idx, track, next);
    return next;
#else
    (void)layer_idx; (void)track; (void)dir;
    return 0;
#endif
}

void sequencer_core_set_drum_engine(seq_drum_engine_t engine)
{
    if (engine != SEQ_DRUM_SYNTH && engine != SEQ_DRUM_PCM) return;
#if !CONFIG_SYNTH_DRUM_SYNTH_MODE
    engine = SEQ_DRUM_PCM;
#endif
    if (s_drum_engine == engine) return;
    s_drum_engine = engine;

    for (uint8_t i = 0; i < s_num_layers; i++) {
        if (s_layers[i].type == SEQ_LAYER_DRUM) {
            seq_rebuild_layer(i);
        }
    }
    ESP_LOGI(TAG, "drum engine -> %s",
             engine == SEQ_DRUM_PCM ? "PCM" : "SYNTH");
}

seq_drum_engine_t sequencer_core_get_drum_engine(void)
{
    return s_drum_engine;
}

static void reload_drum_pcm_track(uint8_t layer_idx, uint8_t track)
{
    drum_cache_load_used_release_unused_presets();
    bool has_synth = track < s_layers[layer_idx].num_tracks;
    if (s_drum_engine == SEQ_DRUM_PCM && has_synth) {
        reset_drum_pcm_osc(layer_idx, track);
        point_drum_osc_at_loaded_sample(layer_idx, track);
        configure_drum_pcm_voice_params(layer_idx, track);
    }
    ESP_LOGI(TAG, "drum L%u T%u PCM preset -> %u", layer_idx + 1u, track + 1u,
             (unsigned)s_layers[layer_idx].track_pcm_preset[track]);
}

void sequencer_core_set_drum_pcm_preset(uint8_t layer_idx, uint8_t track,
                                        uint16_t preset_number)
{
    if (!seq_track_exists(layer_idx, track)) return;
    if (s_layers[layer_idx].type != SEQ_LAYER_DRUM) return;

    s_layers[layer_idx].track_pcm_preset[track] = preset_number;
    reload_drum_pcm_track(layer_idx, track);
}

void sequencer_core_set_drum_pcm_mode(uint8_t layer_idx, uint8_t track,
                                      uint8_t amy_pcm_mode)
{
    if (!seq_track_exists(layer_idx, track)) return;
    seq_layer_t *layer = &s_layers[layer_idx];
    if (layer->type != SEQ_LAYER_DRUM) return;
    if (layer->track_pcm_mode[track] == amy_pcm_mode) return;

    layer->track_pcm_mode[track] = amy_pcm_mode;

    if (s_drum_engine == SEQ_DRUM_PCM) reload_drum_pcm_track(layer_idx, track);
}

uint8_t sequencer_core_get_drum_pcm_mode(uint8_t layer_idx, uint8_t track)
{
    if (!seq_track_exists(layer_idx, track)) return DRUM_PCM_MODE_AFTER_OSC_RESET;
    return s_layers[layer_idx].track_pcm_mode[track];
}

uint16_t sequencer_core_cycle_drum_pcm_preset(uint8_t layer_idx, uint8_t track,
                                              int dir)
{
    if (!seq_track_exists(layer_idx, track)) return 0;
    if (s_layers[layer_idx].type != SEQ_LAYER_DRUM) return 0;

    int rom_count = rom_drum_preset_count();
    if (rom_count == 0) return 0;
    const preset_range_t gamma = playable_gamma9001_presets();
    int count = rom_count + gamma.count;

    int step        = (dir > 0) ? 1 : -1;
    int current     = s_layers[layer_idx].track_pcm_preset[track];
    int gamma_index = current - gamma.first;
    int next_index;
    if (current < rom_count) {
        next_index = current + step;
    } else if (gamma_index >= 0 && gamma_index < gamma.count) {
        next_index = rom_count + gamma_index + step;
    } else {
        next_index = (dir > 0) ? 0 : count - 1;
    }
    next_index = (next_index + count) % count;

    uint16_t next = (uint16_t)((next_index < rom_count)
        ? next_index
        : gamma.first + next_index - rom_count);
    sequencer_core_set_drum_pcm_preset(layer_idx, track, next);
    return next;
}

#if CONFIG_SYNTH_DRUM_SYNTH_MODE
enum { DRUM_SOURCE_SYNTH, DRUM_SOURCE_FIRST_BANK };
#else
enum { DRUM_SOURCE_FIRST_BANK };
#endif

uint8_t sequencer_core_drum_source_count(void)
{
    uint8_t banks = drum_gamma_available() ? SEQ_DRUM_BANK_COUNT : ROM_DRUM_BANK_COUNT;
    return (uint8_t)(DRUM_SOURCE_FIRST_BANK + banks);
}

const char *sequencer_core_drum_source_name(uint8_t idx)
{
#if CONFIG_SYNTH_DRUM_SYNTH_MODE
    if (idx == DRUM_SOURCE_SYNTH) return "Synth";
#endif
    uint8_t bank = (uint8_t)(idx - DRUM_SOURCE_FIRST_BANK);
    if (bank >= SEQ_DRUM_BANK_COUNT) return "?";
    return s_drum_banks[bank].name;
}

uint8_t sequencer_core_get_drum_source(void)
{
#if CONFIG_SYNTH_DRUM_SYNTH_MODE
    if (s_drum_engine == SEQ_DRUM_SYNTH) return DRUM_SOURCE_SYNTH;
#endif
    return (uint8_t)(DRUM_SOURCE_FIRST_BANK + s_selected_drum_bank);
}

uint8_t sequencer_core_get_drum_bank(void)
{
    return s_selected_drum_bank;
}

void sequencer_core_restore_drum_bank(uint8_t bank)
{
    if (DRUM_SOURCE_FIRST_BANK + bank >= sequencer_core_drum_source_count())
        bank = ROM_DRUM_BANK;
    s_selected_drum_bank = bank;
}

void sequencer_core_set_drum_source(uint8_t idx)
{
    if (idx >= sequencer_core_drum_source_count()) return;

#if CONFIG_SYNTH_DRUM_SYNTH_MODE
    if (idx == DRUM_SOURCE_SYNTH) {
        sequencer_core_set_drum_engine(SEQ_DRUM_SYNTH);
        return;
    }
#endif
    s_selected_drum_bank = (uint8_t)(idx - DRUM_SOURCE_FIRST_BANK);
    const seq_drum_bank_t *bank = &s_drum_banks[s_selected_drum_bank];

    for (uint8_t i = 0; i < s_num_layers; i++) {
        if (s_layers[i].type != SEQ_LAYER_DRUM) continue;
        for (uint8_t t = 0; t < s_layers[i].num_tracks; t++) {
            seq_drum_role_t role = seq_track_drum_role(t);
            sequencer_core_set_drum_pcm_preset(i, t, bank->presets[role]);
            sequencer_core_set_track_midi_note(i, t, bank->notes[role]);
        }
    }
    sequencer_core_set_drum_engine(SEQ_DRUM_PCM);
    ESP_LOGI(TAG, "drum bank -> %s (presets %u..%u)", bank->name,
             (unsigned)bank->first_preset,
             (unsigned)(bank->first_preset + bank->preset_count - 1));
}

uint16_t sequencer_core_get_drum_pcm_preset(uint8_t layer_idx, uint8_t track)
{
    if (!seq_track_exists(layer_idx, track)) return 0;
    return s_layers[layer_idx].track_pcm_preset[track];
}

uint8_t sequencer_core_arp_synth(void)  { return SEQ_ARP_SYNTH; }
uint8_t sequencer_core_arp_voices(void) { return SEQ_ARP_VOICES; }
uint32_t sequencer_core_arp_tag_base(void) { return SEQ_ARP_TAG_BASE; }

uint32_t sequencer_core_drop_tag_base(void) { return SEQ_DROP_TAG_BASE; }

uint8_t sequencer_core_clamp_melodic_note(int32_t midi_note)
{
    return SEQ_CLAMP_U8(midi_note, SEQ_MELODIC_NOTE_MIN, SEQ_MELODIC_NOTE_MAX);
}

int sequencer_core_patch_voice_osc_or_all(uint16_t patch)
{
    return sequencer_core_is_fm_patch(patch) ? FM_CONTROL_OSC : SEQ_ALL_OSCS;
}

void sequencer_core_push_eg0(uint8_t synth, const seq_env_t *env)
{
    sequencer_core_push_eg0_osc(synth, SEQ_ALL_OSCS, env);
}

static float sustain_level(const seq_env_t *env)
{
    return (float)env->sustain_pct / (float)VOICE_ENV_SUSTAIN_MAX_PCT;
}

static void fill_adsr_breakpoints(const seq_env_t *env, float sustain,
                                  uint32_t times_ms[], float levels[])
{
    times_ms[0] = SEQ_CLAMP_U32(env->attack_ms, VOICE_ENV_ATTACK_MIN_MS, VOICE_ENV_TIME_MAX_MS);
    levels[0]   = 1.0f;
    times_ms[1] = env->decay_ms;
    levels[1]   = sustain;
    times_ms[2] = SEQ_CLAMP_U32(env->release_ms, VOICE_ENV_RELEASE_MIN_MS, VOICE_ENV_TIME_MAX_MS);
    levels[2]   = 0.0f;
}

void sequencer_core_push_eg0_osc(uint8_t synth, int osc_or_all, const seq_env_t *env)
{
    if (env == NULL) return;
    bool all_oscs = osc_or_all == SEQ_ALL_OSCS;
    float sustain = sustain_level(env);
    amy_event *e = amy_helpers_event_begin();
    e->synth              = synth;
    if (!all_oscs) e->osc = (uint16_t)osc_or_all;
    e->bp_is_set[SEQ_EG0] = 1;
    e->eg_type[SEQ_EG0]   = env->eg_type;
    fill_adsr_breakpoints(env, sustain, e->eg0_times, e->eg0_values);
    amy_helpers_event_send(e);
}

void sequencer_core_push_eg1(uint8_t synth, uint8_t osc, const seq_env_t *env)
{
    if (env == NULL) return;
    float sustain = sustain_level(env);
    amy_event *e = amy_helpers_event_begin();
    e->synth              = synth;
    e->osc                = osc;
    e->bp_is_set[SEQ_EG1] = 1;
    e->eg_type[SEQ_EG1]   = env->eg_type;
    fill_adsr_breakpoints(env, sustain, e->eg1_times, e->eg1_values);
    amy_helpers_event_send(e);
}

void sequencer_core_arp_configure(uint16_t patch_number, uint8_t num_voices,
                                  bool ks_feedback_authored, float ks_feedback,
                                  float ks_pluck_duty_offset, const voice_unison_t *clamped_unison)
{
    patch_number = SEQ_CLAMP_U16(patch_number, 0, SEQ_PATCH_MAX);
    reload_synth_slot(&(patch_load_t){
        .synth                = SEQ_ARP_SYNTH,
        .patch                = patch_number,
        .num_voices           = num_voices,
        .ks_feedback_authored = ks_feedback_authored,
        .ks_feedback          = ks_feedback,
        .ks_pluck_duty_offset = ks_pluck_duty_offset,
        .unison               = clamped_unison,
    });
    ESP_LOGI(TAG, "arp synth %u patch -> %u (%u voices)",
             (unsigned)SEQ_ARP_SYNTH, (unsigned)patch_number, (unsigned)num_voices);
}

void sequencer_core_drop_configure(uint8_t synth, uint16_t patch_number,
                                   uint8_t num_voices, bool ks_feedback_authored,
                                   float ks_feedback, float ks_pluck_duty_offset,
                                   const voice_unison_t *clamped_unison)
{
    if (synth != DROP_SYNTH && synth != DROP_SUB_SYNTH) return;
    patch_number = SEQ_CLAMP_U16(patch_number, 0, SEQ_PATCH_MAX);
    reload_synth_slot(&(patch_load_t){
        .synth                = synth,
        .patch                = patch_number,
        .num_voices           = num_voices,
        .ks_feedback_authored = ks_feedback_authored,
        .ks_feedback          = ks_feedback,
        .ks_pluck_duty_offset = ks_pluck_duty_offset,
        .unison               = clamped_unison,
    });
    amy_event *e = amy_helpers_event_begin();
    e->synth       = synth;
    e->synth_flags = SYNTH_FLAGS_NO_NOTE_WARNINGS;
    amy_helpers_event_send_unscheduled(e);
    ESP_LOGI(TAG, "drop synth %u patch -> %u (%u voices)",
             (unsigned)synth, (unsigned)patch_number, (unsigned)num_voices);
}

uint8_t sequencer_core_get_track_synth(uint8_t layer_idx, uint8_t track)
{
    if (layer_idx >= SEQ_MAX_LAYERS || track >= SEQ_MAX_TRACKS) {
        return SYNTH_SLOT_NONE;
    }
    return s_layers[layer_idx].synth_id[track];
}

void sequencer_core_configure_synth_slot(uint8_t synth_id, uint16_t patch_number,
                                         uint8_t num_voices,
                                         const voice_unison_t *clamped_unison)
{
    patch_number = SEQ_CLAMP_U16(patch_number, 0, SEQ_PATCH_MAX);
    reload_synth_slot(&(patch_load_t){
        .synth                = synth_id,
        .patch                = patch_number,
        .num_voices           = num_voices,
        .unison               = clamped_unison,
    });
    ESP_LOGI(TAG, "synth %u patch -> %u (%u voices)",
             (unsigned)synth_id, (unsigned)patch_number, (unsigned)num_voices);
}

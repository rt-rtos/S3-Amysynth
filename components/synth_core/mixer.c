#include "mixer.h"
#include "synth_level.h"
#include "synth_slots.h"
#include "sequencer_core.h"
#include "amy_fx.h"
#include "custompatches/drone_core.h"
#include "custompatches/clip_player.h"
#include "seq_core_config.h"
#include "sequencer.h"
#include "sdkconfig.h"
#if CONFIG_SYNTH_WIRELESS
#include "live_play.h"
#endif
#include <math.h>
#include <string.h>

_Static_assert(CLIP_SLOT_COUNT == MIX_MISC_CLIP1 - MIX_MISC_CLIP0 + 1, "one misc entry per clip slot");
_Static_assert(SEQ_MAX_LAYERS <= 8 && SEQ_MAX_TRACKS <= 8 && MIX_MISC_COUNT <= 8, "mute masks are 8-bit");

#define ALL_LAYERS_MASK ((uint8_t)((1u << SEQ_MAX_LAYERS) - 1u))
#define ALL_TRACKS_MASK ((uint8_t)((1u << SEQ_MAX_TRACKS) - 1u))
#define ALL_MISC_MASK   ((uint8_t)((1u << MIX_MISC_COUNT) - 1u))

#define UNITY_GAIN 1.0f
#define PATCH_RESET_RESENDS_PER_FRAME 8u

enum {
    SRC_INDEX_NONE        = -1,
    SRC_INDEX_MASTER      = 0,
    SRC_INDEX_FIRST_LAYER = 1,
    SRC_INDEX_FIRST_TRACK = SRC_INDEX_FIRST_LAYER + SEQ_MAX_LAYERS,
    SRC_INDEX_FIRST_MISC  = SRC_INDEX_FIRST_TRACK + SEQ_MAX_LAYERS * SEQ_MAX_TRACKS,
    SRC_INDEX_COUNT       = SRC_INDEX_FIRST_MISC + MIX_MISC_COUNT
};

typedef struct {
    uint8_t  active;
    uint8_t  from_pos, to_pos;
    uint32_t start_tick;
    uint32_t len_ticks;
} mix_fade_t;

typedef uint8_t synth_bitset_t[(SYNTH_SLOT_COUNT + 7) / 8];

static const uint8_t s_fade_bars[MIXER_FADE_BARS_COUNT] = { 1, 2, 4, 8, 16, 32 };

static mixer_levels_t s_mix;
static mix_fade_t s_fade[SRC_INDEX_COUNT];
static uint8_t    s_pos_before_fade_out[SRC_INDEX_COUNT];
static uint8_t    s_link_group[SRC_INDEX_COUNT];

static uint8_t s_dirty_layers;
static uint8_t s_dirty_tracks[SEQ_MAX_LAYERS];
static uint8_t s_dirty_misc;

static float          s_synth_gain[SYNTH_SLOT_COUNT];
static float          s_last_sent_gain[SYNTH_SLOT_COUNT];
static synth_bitset_t s_synth_present;
static synth_bitset_t s_synth_present_last_frame;
static synth_bitset_t s_synth_dirty;
static uint16_t       s_resend_cursor;

static inline bool bitset_has(const uint8_t *set, uint16_t i) { return (set[i >> 3] >> (i & 7u)) & 1u; }
static inline void bitset_add(uint8_t *set, uint16_t i)       { set[i >> 3] |= (uint8_t)(1u << (i & 7u)); }

static inline bool mask_has(uint8_t mask, uint8_t bit) { return (mask >> bit) & 1u; }
static inline void mask_add(uint8_t *mask, uint8_t bit) { *mask |= (uint8_t)(1u << bit); }

static void mask_assign(uint8_t *mask, uint8_t bit, bool on)
{
    uint8_t cleared = (uint8_t)(*mask & ~(1u << bit));
    *mask = (uint8_t)(cleared | ((on ? 1u : 0u) << bit));
}

static uint8_t mask_with_bit_removed(uint8_t mask, uint8_t bit)
{
    uint8_t below = (uint8_t)(mask & ((1u << bit) - 1u));
    uint8_t above = (uint8_t)((mask >> (bit + 1u)) << bit);
    return (uint8_t)(below | above);
}

static uint8_t clamp_pos(uint8_t pos)
{
    return (pos > MIXER_POS_MAX) ? (uint8_t)MIXER_POS_MAX : pos;
}

static uint8_t clamp_link_group(uint8_t group)
{
    return (group > MIXER_LINK_GROUP_MAX) ? (uint8_t)MIXER_LINK_GROUP_MAX : group;
}

float mixer_pos_gain(uint8_t pos)
{
    float unit = (float)pos * (1.0f / (float)MIXER_POS_MAX);
    return unit * unit;
}

static uint8_t pos_of_gain(float gain)
{
    if (gain > UNITY_GAIN) gain = UNITY_GAIN;
    if (gain < 0.0f) gain = 0.0f;
    return (uint8_t)((float)MIXER_POS_MAX * sqrtf(gain) + 0.5f);
}

static int layer_index(uint8_t layer)
{
    return SRC_INDEX_FIRST_LAYER + layer;
}

static int track_index(uint8_t layer, uint8_t track)
{
    return SRC_INDEX_FIRST_TRACK + layer * SEQ_MAX_TRACKS + track;
}

static uint8_t misc_of_src(mix_src_t src)
{
    switch (src.kind) {
        case MIX_SRC_ARP:   return MIX_MISC_ARP;
        case MIX_SRC_DRONE: return MIX_MISC_DRONE;
        case MIX_SRC_LIVE:  return MIX_MISC_LIVE;
        case MIX_SRC_CLIP:
            return (src.clip_slot < CLIP_SLOT_COUNT) ? (uint8_t)(MIX_MISC_CLIP0 + src.clip_slot)
                                                     : (uint8_t)MIX_MISC_COUNT;
        default:            return MIX_MISC_COUNT;
    }
}

static int index_of_src(mix_src_t src)
{
    switch (src.kind) {
        case MIX_SRC_MASTER: return SRC_INDEX_MASTER;
        case MIX_SRC_LAYER:  return (src.layer < SEQ_MAX_LAYERS) ? layer_index(src.layer) : SRC_INDEX_NONE;
        case MIX_SRC_TRACK:
            return (src.layer < SEQ_MAX_LAYERS && src.track < SEQ_MAX_TRACKS) ? track_index(src.layer, src.track)
                                                                              : SRC_INDEX_NONE;
        default: {
            uint8_t misc = misc_of_src(src);
            return (misc < MIX_MISC_COUNT) ? SRC_INDEX_FIRST_MISC + misc : SRC_INDEX_NONE;
        }
    }
}

static mix_src_t src_of_index(int index)
{
    if (index == SRC_INDEX_MASTER) return (mix_src_t){ .kind = MIX_SRC_MASTER };
    if (index < SRC_INDEX_FIRST_TRACK) {
        return (mix_src_t){ .kind = MIX_SRC_LAYER, .layer = (uint8_t)(index - SRC_INDEX_FIRST_LAYER) };
    }
    if (index < SRC_INDEX_FIRST_MISC) {
        int track_number = index - SRC_INDEX_FIRST_TRACK;
        return (mix_src_t){ .kind = MIX_SRC_TRACK, .layer = (uint8_t)(track_number / SEQ_MAX_TRACKS),
                            .track = (uint8_t)(track_number % SEQ_MAX_TRACKS) };
    }
    int misc = index - SRC_INDEX_FIRST_MISC;
    switch (misc) {
        case MIX_MISC_ARP:   return (mix_src_t){ .kind = MIX_SRC_ARP };
        case MIX_MISC_DRONE: return (mix_src_t){ .kind = MIX_SRC_DRONE };
        case MIX_MISC_LIVE:  return (mix_src_t){ .kind = MIX_SRC_LIVE };
        default:
            return (mix_src_t){ .kind = MIX_SRC_CLIP, .clip_slot = (uint8_t)(misc - MIX_MISC_CLIP0) };
    }
}

static void levels_defaults(mixer_levels_t *defaults)
{
    memset(defaults, 0, sizeof(*defaults));
    memset(defaults->layer_pos, MIXER_POS_MAX, sizeof(defaults->layer_pos));
    memset(defaults->track_pos, MIXER_POS_MAX, sizeof(defaults->track_pos));
    memset(defaults->misc_pos, MIXER_POS_MAX, sizeof(defaults->misc_pos));
    defaults->fade_bars_idx = MIXER_FADE_BARS_IDX_DEFAULT;
}

void mixer_params_file_defaults(mixer_snapshot_t *defaults)
{
    memset(defaults, 0, sizeof(*defaults));
    levels_defaults(&defaults->levels);
}

static void reset_layer_levels_and_mutes(uint8_t layer)
{
    mixer_levels_t defaults;
    levels_defaults(&defaults);
    s_mix.layer_pos[layer] = defaults.layer_pos[layer];
    mask_assign(&s_mix.layer_mute, layer, mask_has(defaults.layer_mute, layer));
    memcpy(s_mix.track_pos[layer], defaults.track_pos[layer], sizeof(s_mix.track_pos[layer]));
    s_mix.track_mute[layer] = defaults.track_mute[layer];
}

static void reset_fade(int index)
{
    s_fade[index].active = 0;
    s_pos_before_fade_out[index] = 0;
}

static void reset_layer_fades(uint8_t layer)
{
    reset_fade(layer_index(layer));
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) reset_fade(track_index(layer, track));
}

static void reset_all_fades(void)
{
    memset(s_fade, 0, sizeof(s_fade));
    memset(s_pos_before_fade_out, 0, sizeof(s_pos_before_fade_out));
}

static void clear_layer_links(uint8_t layer)
{
    s_link_group[layer_index(layer)] = MIXER_LINK_NONE;
    memset(&s_link_group[track_index(layer, 0)], MIXER_LINK_NONE, SEQ_MAX_TRACKS);
}

void mixer_clear_links(void)
{
    memset(s_link_group, MIXER_LINK_NONE, sizeof(s_link_group));
}

static void mark_all_dirty(void)
{
    s_dirty_layers = ALL_LAYERS_MASK;
    s_dirty_misc   = ALL_MISC_MASK;
}

static void clear_all_dirty(void)
{
    s_dirty_layers = 0;
    memset(s_dirty_tracks, 0, sizeof(s_dirty_tracks));
    s_dirty_misc = 0;
}

void mixer_init(void)
{
    levels_defaults(&s_mix);
    reset_all_fades();
    mixer_clear_links();
    clear_all_dirty();
    memset(s_synth_present_last_frame, 0, sizeof(s_synth_present_last_frame));
    for (uint16_t synth = 0; synth < SYNTH_SLOT_COUNT; synth++) s_last_sent_gain[synth] = UNITY_GAIN;
    s_resend_cursor = 0;
}

static uint8_t existing_layer_count(void)
{
    uint8_t count = sequencer_core_get_num_layers();
    return (count > SEQ_MAX_LAYERS) ? (uint8_t)SEQ_MAX_LAYERS : count;
}

static uint8_t existing_track_count(uint8_t layer)
{
    uint8_t count = sequencer_core_get_layer_tracks(layer);
    return (count > SEQ_MAX_TRACKS) ? (uint8_t)SEQ_MAX_TRACKS : count;
}

static bool live_play_present(void)
{
#if CONFIG_SYNTH_WIRELESS
    return live_play_is_ready();
#else
    return false;
#endif
}

static bool clip_present(uint8_t clip_slot)
{
    return clip_player_slot_state(clip_slot) == CLIP_SLOT_ALLOCATED;
}

bool mixer_src_present(mix_src_t src)
{
    uint8_t layer_count = sequencer_core_get_num_layers();
    switch (src.kind) {
        case MIX_SRC_MASTER: return true;
        case MIX_SRC_LAYER:  return src.layer < layer_count;
        case MIX_SRC_TRACK:
            return src.layer < layer_count && src.track < sequencer_core_get_layer_tracks(src.layer);
        case MIX_SRC_ARP:    return true;
        case MIX_SRC_DRONE:  return drone_get_enabled();
        case MIX_SRC_LIVE:   return live_play_present();
        case MIX_SRC_CLIP:   return src.clip_slot < CLIP_SLOT_COUNT && clip_present(src.clip_slot);
        default:             return false;
    }
}

static bool any_track_plays_synth(uint8_t synth)
{
    uint8_t layer_count = existing_layer_count();
    for (uint8_t layer = 0; layer < layer_count; layer++) {
        uint8_t track_count = existing_track_count(layer);
        for (uint8_t track = 0; track < track_count; track++) {
            if (sequencer_core_get_track_synth(layer, track) == synth) return true;
        }
    }
    return false;
}

bool mixer_synth_present(uint8_t synth)
{
    if (synth == SYNTH_SLOT_NONE || synth >= SYNTH_SLOT_COUNT) return false;
    if (any_track_plays_synth(synth)) return true;
    switch (synth) {
        case SEQ_ARP_SYNTH:    return true;
        case DRONE_SYNTH_MAIN: return drone_get_enabled();
        case DRONE_SYNTH_SUB:  return drone_get_enabled() && drone_get_sub_enabled();
        case LIVE_SYNTH:       return live_play_present();
        default: break;
    }
    bool is_clip_synth = synth >= CLIP_SYNTH_BASE && synth < CLIP_SYNTH_BASE + CLIP_SLOT_COUNT;
    return is_clip_synth && clip_present((uint8_t)(synth - CLIP_SYNTH_BASE));
}

uint8_t mixer_get_pos(mix_src_t src)
{
    switch (src.kind) {
        case MIX_SRC_MASTER:
            return pos_of_gain(amy_fx_get_master_volume());
        case MIX_SRC_LAYER:
            return (src.layer < SEQ_MAX_LAYERS) ? s_mix.layer_pos[src.layer] : (uint8_t)MIXER_POS_MAX;
        case MIX_SRC_TRACK:
            return (src.layer < SEQ_MAX_LAYERS && src.track < SEQ_MAX_TRACKS) ? s_mix.track_pos[src.layer][src.track]
                                                                              : (uint8_t)MIXER_POS_MAX;
        default: {
            uint8_t misc = misc_of_src(src);
            return (misc < MIX_MISC_COUNT) ? s_mix.misc_pos[misc] : (uint8_t)MIXER_POS_MAX;
        }
    }
}

static void set_pos_keeping_fade(mix_src_t src, uint8_t pos)
{
    pos = clamp_pos(pos);
    switch (src.kind) {
        case MIX_SRC_MASTER:
            amy_fx_set_master_volume(mixer_pos_gain(pos));
            return;
        case MIX_SRC_LAYER:
            if (src.layer >= SEQ_MAX_LAYERS) return;
            s_mix.layer_pos[src.layer] = pos;
            mask_add(&s_dirty_layers, src.layer);
            return;
        case MIX_SRC_TRACK:
            if (src.layer >= SEQ_MAX_LAYERS || src.track >= SEQ_MAX_TRACKS) return;
            s_mix.track_pos[src.layer][src.track] = pos;
            mask_add(&s_dirty_tracks[src.layer], src.track);
            return;
        default: {
            uint8_t misc = misc_of_src(src);
            if (misc >= MIX_MISC_COUNT) return;
            s_mix.misc_pos[misc] = pos;
            mask_add(&s_dirty_misc, misc);
            return;
        }
    }
}

void mixer_set_pos(mix_src_t src, uint8_t pos)
{
    int index = index_of_src(src);
    if (index != SRC_INDEX_NONE) s_fade[index].active = 0;
    set_pos_keeping_fade(src, pos);
}

bool mixer_has_mute(mix_src_t src)
{
    return src.kind != MIX_SRC_MASTER && index_of_src(src) != SRC_INDEX_NONE;
}

bool mixer_get_mute(mix_src_t src)
{
    if (!mixer_has_mute(src)) return false;
    switch (src.kind) {
        case MIX_SRC_LAYER: return mask_has(s_mix.layer_mute, src.layer);
        case MIX_SRC_TRACK: return mask_has(s_mix.track_mute[src.layer], src.track);
        default:            return mask_has(s_mix.misc_mute, misc_of_src(src));
    }
}

void mixer_set_mute(mix_src_t src, bool on)
{
    if (!mixer_has_mute(src)) return;
    switch (src.kind) {
        case MIX_SRC_LAYER:
            mask_assign(&s_mix.layer_mute, src.layer, on);
            mask_add(&s_dirty_layers, src.layer);
            return;
        case MIX_SRC_TRACK:
            mask_assign(&s_mix.track_mute[src.layer], src.track, on);
            mask_add(&s_dirty_tracks[src.layer], src.track);
            return;
        default: {
            uint8_t misc = misc_of_src(src);
            mask_assign(&s_mix.misc_mute, misc, on);
            mask_add(&s_dirty_misc, misc);
            return;
        }
    }
}

uint8_t mixer_get_fade_bars_idx(void)
{
    return s_mix.fade_bars_idx;
}

void mixer_set_fade_bars_idx(uint8_t idx)
{
    s_mix.fade_bars_idx = (idx < MIXER_FADE_BARS_COUNT) ? idx : (uint8_t)(MIXER_FADE_BARS_COUNT - 1);
}

uint8_t mixer_fade_bars(uint8_t idx)
{
    return s_fade_bars[(idx < MIXER_FADE_BARS_COUNT) ? idx : MIXER_FADE_BARS_COUNT - 1];
}

static uint8_t fade_in_target(int index)
{
    return s_pos_before_fade_out[index] ? s_pos_before_fade_out[index] : (uint8_t)MIXER_POS_MAX;
}

static void start_fade_on_next_bar(int index, uint8_t pos)
{
    mix_fade_t *fade = &s_fade[index];
    if (pos > 0u) s_pos_before_fade_out[index] = pos;
    fade->from_pos = pos;
    fade->to_pos   = (pos > 0u) ? 0u : fade_in_target(index);
    uint32_t next_bar_tick = sequencer_core_next_bar_tick();
    fade->start_tick = next_bar_tick != SEQ_TICK_NOW ? next_bar_tick : sequencer_ticks();
    fade->active = 1;
}

static void jump_to_far_end_and_fade_back(int index, mix_src_t src)
{
    mix_fade_t *fade = &s_fade[index];
    bool was_fading_out = fade->to_pos == 0u;
    fade->from_pos = was_fading_out ? 0u : fade_in_target(index);
    fade->to_pos   = was_fading_out ? fade_in_target(index) : 0u;
    set_pos_keeping_fade(src, fade->from_pos);
}

static void turn_running_fade_around(int index, uint8_t pos)
{
    mix_fade_t *fade = &s_fade[index];
    fade->from_pos   = pos;
    fade->to_pos     = (fade->to_pos != 0u) ? 0u : fade_in_target(index);
    fade->start_tick = sequencer_ticks();
}

static bool fade_has_not_moved_yet(const mix_fade_t *fade, uint8_t pos)
{
    return pos == fade->from_pos;
}

static void toggle_fade(int index, mix_src_t src)
{
    mix_fade_t *fade = &s_fade[index];
    uint8_t pos = mixer_get_pos(src);
    fade->len_ticks = (uint32_t)mixer_fade_bars(s_mix.fade_bars_idx) * SEQ_TICKS_PER_BAR;
    if (!fade->active) {
        start_fade_on_next_bar(index, pos);
    } else if (fade_has_not_moved_yet(fade, pos)) {
        jump_to_far_end_and_fade_back(index, src);
    } else {
        turn_running_fade_around(index, pos);
    }
}

static bool toggle_would_fade_out(int index, mix_src_t src)
{
    if (s_fade[index].active) return s_fade[index].to_pos != 0u;
    return mixer_get_pos(src) > 0u;
}

void mixer_fade_toggle(mix_src_t src)
{
    int index = index_of_src(src);
    if (index == SRC_INDEX_NONE) return;
    toggle_fade(index, src);
    if (s_link_group[index] == MIXER_LINK_NONE) return;

    bool fading_out = s_fade[index].to_pos == 0u;
    for (int other = 0; other < SRC_INDEX_COUNT; other++) {
        if (other == index || s_link_group[other] != s_link_group[index]) continue;
        mix_src_t other_src = src_of_index(other);
        if (!mixer_src_present(other_src)) continue;
        if (toggle_would_fade_out(other, other_src) == fading_out) toggle_fade(other, other_src);
    }
}

uint8_t mixer_get_link(mix_src_t src)
{
    int index = index_of_src(src);
    return (index == SRC_INDEX_NONE) ? (uint8_t)MIXER_LINK_NONE : s_link_group[index];
}

void mixer_set_link(mix_src_t src, uint8_t group)
{
    int index = index_of_src(src);
    if (index == SRC_INDEX_NONE) return;
    s_link_group[index] = clamp_link_group(group);
}

bool mixer_fade_active(mix_src_t src, uint8_t *to_pos)
{
    int index = index_of_src(src);
    if (index == SRC_INDEX_NONE || !s_fade[index].active) return false;
    if (to_pos) *to_pos = s_fade[index].to_pos;
    return true;
}

static int32_t divide_to_nearest(int32_t numerator, int32_t denominator)
{
    int32_t half = (numerator >= 0) ? denominator / 2 : -denominator / 2;
    return (numerator + half) / denominator;
}

uint8_t mixer_fade_pos(uint8_t from_pos, uint8_t to_pos, uint32_t start_tick,
                       uint32_t len_ticks, uint32_t now_tick, bool *done)
{
    *done = false;
    if ((int32_t)(now_tick - start_tick) < 0) return from_pos;
    uint32_t elapsed_ticks = now_tick - start_tick;
    if (elapsed_ticks >= len_ticks) {
        *done = true;
        return to_pos;
    }
    int32_t distance = (int32_t)to_pos - (int32_t)from_pos;
    int32_t moved    = divide_to_nearest(distance * (int32_t)elapsed_ticks, (int32_t)len_ticks);
    int32_t pos      = (int32_t)from_pos + moved;
    int32_t lowest   = (distance >= 0) ? from_pos : to_pos;
    int32_t highest  = (distance >= 0) ? to_pos : from_pos;
    return (uint8_t)((pos < lowest) ? lowest : (pos > highest) ? highest : pos);
}

static void advance_fades(void)
{
    uint32_t now_tick = sequencer_ticks();
    for (int index = 0; index < SRC_INDEX_COUNT; index++) {
        mix_fade_t *fade = &s_fade[index];
        if (!fade->active) continue;
        mix_src_t src = src_of_index(index);
        bool done;
        uint8_t pos = mixer_fade_pos(fade->from_pos, fade->to_pos, fade->start_tick, fade->len_ticks,
                                     now_tick, &done);
        if (done) fade->active = 0;
        if (pos != mixer_get_pos(src)) set_pos_keeping_fade(src, pos);
    }
}

static float track_gain(uint8_t layer, uint8_t track)
{
    if (mask_has(s_mix.layer_mute, layer) || mask_has(s_mix.track_mute[layer], track)) return 0.0f;
    return mixer_pos_gain(s_mix.layer_pos[layer]) * mixer_pos_gain(s_mix.track_pos[layer][track]);
}

static float misc_gain(uint8_t misc)
{
    return mask_has(s_mix.misc_mute, misc) ? 0.0f : mixer_pos_gain(s_mix.misc_pos[misc]);
}

static void collect_synth(uint8_t synth, float gain, bool dirty)
{
    if (synth == SYNTH_SLOT_NONE || synth >= SYNTH_SLOT_COUNT) return;
    bitset_add(s_synth_present, synth);
    s_synth_gain[synth] = gain;
    if (dirty) bitset_add(s_synth_dirty, synth);
}

static void collect_track_synths(void)
{
    uint8_t layer_count = existing_layer_count();
    for (uint8_t layer = 0; layer < layer_count; layer++) {
        uint8_t track_count = existing_track_count(layer);
        for (uint8_t track = 0; track < track_count; track++) {
            bool dirty = mask_has(s_dirty_layers, layer) || mask_has(s_dirty_tracks[layer], track);
            collect_synth(sequencer_core_get_track_synth(layer, track), track_gain(layer, track), dirty);
        }
    }
}

static void collect_misc_synth(uint8_t misc, uint8_t synth, bool present)
{
    if (present) collect_synth(synth, misc_gain(misc), mask_has(s_dirty_misc, misc));
}

static void collect_misc_synths(void)
{
    collect_misc_synth(MIX_MISC_ARP, SEQ_ARP_SYNTH, true);
    bool drone_on = drone_get_enabled();
    collect_misc_synth(MIX_MISC_DRONE, DRONE_SYNTH_MAIN, drone_on);
    collect_misc_synth(MIX_MISC_DRONE, DRONE_SYNTH_SUB, drone_on && drone_get_sub_enabled());
    collect_misc_synth(MIX_MISC_LIVE, LIVE_SYNTH, live_play_present());
    for (uint8_t slot = 0; slot < CLIP_SLOT_COUNT; slot++) {
        collect_misc_synth((uint8_t)(MIX_MISC_CLIP0 + slot), (uint8_t)(CLIP_SYNTH_BASE + slot),
                           clip_present(slot));
    }
}

static void send_gain(uint16_t synth)
{
    synth_level_set_mix((uint8_t)synth, s_synth_gain[synth]);
    s_last_sent_gain[synth] = s_synth_gain[synth];
}

static void send_changed_gains(synth_bitset_t sent)
{
    for (uint16_t synth = SYNTH_SLOT_NONE + 1; synth < SYNTH_SLOT_COUNT; synth++) {
        if (!bitset_has(s_synth_present, synth)) continue;
        bool appeared = !bitset_has(s_synth_present_last_frame, synth);
        if (!appeared && !bitset_has(s_synth_dirty, synth)) continue;
        if (s_synth_gain[synth] == UNITY_GAIN && s_last_sent_gain[synth] == UNITY_GAIN) continue;
        send_gain(synth);
        bitset_add(sent, synth);
    }
}

static void resend_gains_a_patch_load_may_have_reset(const synth_bitset_t already_sent)
{
    uint8_t  resends = 0;
    uint16_t visited;
    for (visited = 0; visited < SYNTH_SLOT_COUNT && resends < PATCH_RESET_RESENDS_PER_FRAME; visited++) {
        uint16_t synth = (uint16_t)((s_resend_cursor + visited) % SYNTH_SLOT_COUNT);
        if (!bitset_has(s_synth_present, synth) || bitset_has(already_sent, synth)) continue;
        if (s_synth_gain[synth] == UNITY_GAIN) continue;
        send_gain(synth);
        resends++;
    }
    s_resend_cursor = (uint16_t)((s_resend_cursor + visited) % SYNTH_SLOT_COUNT);
}

void mixer_service(void)
{
    advance_fades();

    memset(s_synth_present, 0, sizeof(s_synth_present));
    memset(s_synth_dirty, 0, sizeof(s_synth_dirty));
    collect_track_synths();
    collect_misc_synths();
    clear_all_dirty();

    synth_bitset_t sent = { 0 };
    send_changed_gains(sent);
    memcpy(s_synth_present_last_frame, s_synth_present, sizeof(s_synth_present_last_frame));
    resend_gains_a_patch_load_may_have_reset(sent);
}

void mixer_on_layer_added(uint8_t layer)
{
    if (layer >= SEQ_MAX_LAYERS) return;
    reset_layer_levels_and_mutes(layer);
    reset_layer_fades(layer);
    clear_layer_links(layer);
    mask_add(&s_dirty_layers, layer);
}

static void copy_fades_and_links(int to, int from, size_t count)
{
    memcpy(&s_fade[to], &s_fade[from], count * sizeof(s_fade[0]));
    memcpy(&s_pos_before_fade_out[to], &s_pos_before_fade_out[from], count);
    memcpy(&s_link_group[to], &s_link_group[from], count);
}

static void copy_layer_except_layer_mute(uint8_t to, uint8_t from)
{
    s_mix.layer_pos[to] = s_mix.layer_pos[from];
    memcpy(s_mix.track_pos[to], s_mix.track_pos[from], sizeof(s_mix.track_pos[to]));
    s_mix.track_mute[to] = s_mix.track_mute[from];
    copy_fades_and_links(layer_index(to), layer_index(from), 1);
    copy_fades_and_links(track_index(to, 0), track_index(from, 0), SEQ_MAX_TRACKS);
}

void mixer_on_layer_deleted(uint8_t deleted)
{
    if (deleted >= SEQ_MAX_LAYERS) return;
    const uint8_t last = SEQ_MAX_LAYERS - 1;
    for (uint8_t layer = deleted; layer < last; layer++) {
        copy_layer_except_layer_mute(layer, (uint8_t)(layer + 1u));
    }
    s_mix.layer_mute = mask_with_bit_removed(s_mix.layer_mute, deleted);
    reset_layer_levels_and_mutes(last);
    reset_layer_fades(last);
    clear_layer_links(last);
    for (uint8_t layer = deleted; layer < SEQ_MAX_LAYERS; layer++) mask_add(&s_dirty_layers, layer);
}

void mixer_export(mixer_snapshot_t *out)
{
    if (!out) return;
    out->levels = s_mix;
    out->master_link = s_link_group[SRC_INDEX_MASTER];
    memcpy(out->layer_link, &s_link_group[SRC_INDEX_FIRST_LAYER], sizeof(out->layer_link));
    memcpy(out->track_link, &s_link_group[SRC_INDEX_FIRST_TRACK], sizeof(out->track_link));
    memcpy(out->misc_link, &s_link_group[SRC_INDEX_FIRST_MISC], sizeof(out->misc_link));
    out->master_pos_before_fade_out = s_pos_before_fade_out[SRC_INDEX_MASTER];
    memcpy(out->layer_pos_before_fade_out, &s_pos_before_fade_out[SRC_INDEX_FIRST_LAYER],
           sizeof(out->layer_pos_before_fade_out));
    memcpy(out->track_pos_before_fade_out, &s_pos_before_fade_out[SRC_INDEX_FIRST_TRACK],
           sizeof(out->track_pos_before_fade_out));
    memcpy(out->misc_pos_before_fade_out, &s_pos_before_fade_out[SRC_INDEX_FIRST_MISC],
           sizeof(out->misc_pos_before_fade_out));
}

static void import_link_and_stop_fade(int index, uint8_t link_group, uint8_t pos_before_fade_out)
{
    s_fade[index].active         = 0;
    s_link_group[index]          = clamp_link_group(link_group);
    s_pos_before_fade_out[index] = clamp_pos(pos_before_fade_out);
}

static void import_layer(const mixer_snapshot_t *in, uint8_t layer)
{
    s_mix.layer_pos[layer] = clamp_pos(in->levels.layer_pos[layer]);
    mask_assign(&s_mix.layer_mute, layer, mask_has(in->levels.layer_mute, layer));
    s_mix.track_mute[layer] = (uint8_t)(in->levels.track_mute[layer] & ALL_TRACKS_MASK);
    import_link_and_stop_fade(layer_index(layer), in->layer_link[layer],
                              in->layer_pos_before_fade_out[layer]);
    for (uint8_t track = 0; track < SEQ_MAX_TRACKS; track++) {
        s_mix.track_pos[layer][track] = clamp_pos(in->levels.track_pos[layer][track]);
        import_link_and_stop_fade(track_index(layer, track), in->track_link[layer][track],
                                  in->track_pos_before_fade_out[layer][track]);
    }
}

static void import_existing_layers_reset_others(const mixer_snapshot_t *in)
{
    uint8_t layer_count = sequencer_core_get_num_layers();
    for (uint8_t layer = 0; layer < SEQ_MAX_LAYERS; layer++) {
        if (layer < layer_count) {
            import_layer(in, layer);
        } else {
            reset_layer_levels_and_mutes(layer);
            reset_layer_fades(layer);
            clear_layer_links(layer);
        }
    }
}

static void import_misc(const mixer_snapshot_t *in, uint8_t misc)
{
    s_mix.misc_pos[misc] = clamp_pos(in->levels.misc_pos[misc]);
    mask_assign(&s_mix.misc_mute, misc, mask_has(in->levels.misc_mute, misc));
    import_link_and_stop_fade(SRC_INDEX_FIRST_MISC + misc, in->misc_link[misc],
                              in->misc_pos_before_fade_out[misc]);
}

void mixer_import(const mixer_snapshot_t *in)
{
    if (!in) return;
    import_existing_layers_reset_others(in);
    for (uint8_t misc = 0; misc < MIX_MISC_COUNT; misc++) import_misc(in, misc);
    import_link_and_stop_fade(SRC_INDEX_MASTER, in->master_link, in->master_pos_before_fade_out);
    mixer_set_fade_bars_idx(in->levels.fade_bars_idx);
    mark_all_dirty();
}

void mixer_import_bounced_sources(const mixer_snapshot_t *in)
{
    if (!in) return;
    import_existing_layers_reset_others(in);
    import_misc(in, MIX_MISC_ARP);
    import_misc(in, MIX_MISC_DRONE);
    s_dirty_layers = ALL_LAYERS_MASK;
    mask_add(&s_dirty_misc, MIX_MISC_ARP);
    mask_add(&s_dirty_misc, MIX_MISC_DRONE);
}

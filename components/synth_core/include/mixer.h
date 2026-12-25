#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "seq_model.h"
#include "param_range.h"

typedef enum {
    MIX_SRC_MASTER = 0, MIX_SRC_LAYER, MIX_SRC_TRACK, MIX_SRC_ARP,
    MIX_SRC_DRONE, MIX_SRC_LIVE, MIX_SRC_CLIP,
} mix_src_kind_t;

typedef struct {
    uint8_t kind;
    union { uint8_t layer; uint8_t clip_slot; };
    uint8_t track;
} mix_src_t;

enum {
    MIX_MISC_ARP,
    MIX_MISC_DRONE,
    MIX_MISC_LIVE,
    MIX_MISC_CLIP0,
    MIX_MISC_CLIP1,
    MIX_MISC_COUNT
};
_Static_assert(MIX_MISC_ARP == 0 && MIX_MISC_DRONE == 1 && MIX_MISC_LIVE == 2 &&
               MIX_MISC_CLIP0 == 3 && MIX_MISC_CLIP1 == 4 && MIX_MISC_COUNT == 5,
               "projects store these numbers: bump MIXR_VERSION");

#define MIXER_POS_MAX 100u
static const param_range_t PARAM_RANGE_MIX_POS = {
    0.0f, (float)MIXER_POS_MAX, PARAM_LIN };
#define MIXER_FADE_BARS_COUNT 6
#define MIXER_FADE_BARS_IDX_DEFAULT 2
#define MIXER_LINK_NONE 0u
#define MIXER_LINK_GROUP_MAX 3u

typedef struct {
    uint8_t layer_pos[SEQ_MAX_LAYERS];
    uint8_t layer_mute;
    uint8_t track_pos[SEQ_MAX_LAYERS][SEQ_MAX_TRACKS];
    uint8_t track_mute[SEQ_MAX_LAYERS];
    uint8_t misc_pos[MIX_MISC_COUNT];
    uint8_t misc_mute;
    uint8_t fade_bars_idx;
} mixer_levels_t;

typedef struct {
    mixer_levels_t levels;
    uint8_t master_link;
    uint8_t layer_link[SEQ_MAX_LAYERS];
    uint8_t track_link[SEQ_MAX_LAYERS][SEQ_MAX_TRACKS];
    uint8_t misc_link[MIX_MISC_COUNT];
    uint8_t master_pos_before_fade_out;
    uint8_t layer_pos_before_fade_out[SEQ_MAX_LAYERS];
    uint8_t track_pos_before_fade_out[SEQ_MAX_LAYERS][SEQ_MAX_TRACKS];
    uint8_t misc_pos_before_fade_out[MIX_MISC_COUNT];
} mixer_snapshot_t;

void    mixer_init(void);
void    mixer_service(void);

bool    mixer_src_present(mix_src_t src);
bool    mixer_synth_present(uint8_t synth);

uint8_t mixer_get_pos(mix_src_t src);
void    mixer_set_pos(mix_src_t src, uint8_t pos);
float   mixer_pos_gain(uint8_t pos);
bool    mixer_has_mute(mix_src_t src);
bool    mixer_get_mute(mix_src_t src);
void    mixer_set_mute(mix_src_t src, bool on);

void    mixer_fade_toggle(mix_src_t src);
bool    mixer_fade_active(mix_src_t src, uint8_t *to_pos);
uint8_t mixer_fade_pos(uint8_t from_pos, uint8_t to_pos, uint32_t start_tick,
                       uint32_t len_ticks, uint32_t now_tick, bool *done);
uint8_t mixer_get_fade_bars_idx(void);
void    mixer_set_fade_bars_idx(uint8_t idx);
uint8_t mixer_fade_bars(uint8_t idx);

uint8_t mixer_get_link(mix_src_t src);
void    mixer_set_link(mix_src_t src, uint8_t group);
void    mixer_clear_links(void);

void    mixer_on_layer_added(uint8_t layer);
void    mixer_on_layer_deleted(uint8_t deleted);

void    mixer_params_file_defaults(mixer_snapshot_t *defaults);
void    mixer_export(mixer_snapshot_t *out);
void    mixer_import(const mixer_snapshot_t *in);
void    mixer_import_bounced_sources(const mixer_snapshot_t *in);

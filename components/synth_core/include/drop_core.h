#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "seq_model.h"
#include "note_div.h"
#include "arp_core.h"
#include "voice_config.h"
#include "custompatches/fm_voice.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DROP_COLS       15
#define DROP_ROWS       8
#define DROP_CELL_W_PX  8
#define DROP_CELL_H_PX  6
#define DROP_FIELD_W_PX (DROP_COLS * DROP_CELL_W_PX)
#define DROP_FIELD_H_PX (DROP_ROWS * DROP_CELL_H_PX)
#define DROP_SPAWN_COL  7

#define DROP_SEG_MAX        16
#define DROP_SEG_ANGLES     8
#define DROP_VIEW_BALLS_MAX 8

#define DROP_DEGREES_PER_ROW_MAX  4
#define DROP_LOOP_BARS_MAX        8
#define DROP_IMPACT_POLYPHONY_MAX DROP_ROWS
#define DROP_PORTAMENTO_MAX_MS    GLIDE_MAX_MS
#define DROP_GATE_PCT_MIN         10
#define DROP_GATE_PCT_MAX         100
#define DROP_GATE_PCT_DEFAULT     75

#define DROP_RESTITUTION_Q8(fraction) ((uint8_t)((fraction) * 256 + 0.5))
#define DROP_BOUNCE_MIN_Q8            DROP_RESTITUTION_Q8(0.10)
#define DROP_BOUNCE_MAX_Q8            DROP_RESTITUTION_Q8(0.95)
#define DROP_BOUNCE_DEFAULT_Q8        DROP_RESTITUTION_Q8(0.70)

typedef enum {
    DROP_SEG_PLAIN = 0,
    DROP_SEG_SPLIT = 1,
    DROP_SEG_DAMP  = 2,
    DROP_SEG_TYPE_COUNT
} drop_seg_type_t;

typedef struct {
    uint8_t col;
    uint8_t row;
    uint8_t angle_index;
    uint8_t type;
    uint8_t split_left_percent;
    int8_t  pitch_ofs;
    int8_t  vel_adj_pct;
} drop_seg_t;

#define DROP_JACKPOT_BYTES ((DROP_COLS * DROP_ROWS + 7) / 8)

typedef enum {
    DROP_VOICE_MAIN = 0,
    DROP_VOICE_SUB  = 1,
    DROP_VOICE_COUNT
} drop_voice_id_t;

typedef struct {
    uint16_t       patch;
    uint16_t       portamento_ms;
    voice_params_t vp;
    voice_unison_t unison;
    bool           muted;
    uint8_t        gate_pct;
} drop_voice_params_t;

typedef struct {
    bool       enabled;
    note_div_t rate;
    uint8_t    loop_bars, degrees_per_row;
    uint32_t   seed;
    bool       seed_frozen;
    uint8_t    scale_index, root_note, sub_root_note, quant_mode;
    uint8_t    seg_count;
    drop_seg_t segs[DROP_SEG_MAX];
    uint8_t    jackpot[DROP_JACKPOT_BYTES];
    drop_voice_params_t voice[DROP_VOICE_COUNT];
    uint8_t    bounce_q8;
    uint8_t    impact_polyphony;
} drop_params_t;

void drop_params_file_defaults(drop_params_t *file_defaults);

void drop_core_init(void);
void drop_core_service(void);
void drop_core_request_reschedule(void);
/* Also cancels the pending note-offs: kill the voices of both drop synths right after. */
void drop_core_cancel_schedule(void);
void drop_core_fm_voice_changed(fm_push_scope_t fm_push_scope);
unsigned drop_core_dump(void);

bool             drop_get_enabled(void);
void             drop_set_enabled(bool enabled);
note_div_t       drop_get_rate(void);
void             drop_set_rate(note_div_t rate);
uint8_t          drop_get_loop_bars(void);
void             drop_set_loop_bars(uint8_t bars);
uint32_t         drop_loop_ticks(void);
uint8_t          drop_get_degrees_per_row(void);
void             drop_set_degrees_per_row(uint8_t degrees_per_row);
uint8_t          drop_get_bounce_q8(void);
void             drop_set_bounce_q8(uint8_t restitution_q8);
uint32_t         drop_get_seed(void);
void             drop_set_seed(uint32_t seed);
void             drop_reroll_seed(void);
bool             drop_get_seed_frozen(void);
void             drop_set_seed_frozen(bool frozen);
arp_quant_mode_t drop_get_quant_mode(void);
void             drop_set_quant_mode(arp_quant_mode_t mode);
uint8_t          drop_get_scale(void);
void             drop_set_scale(uint8_t scale_index);
uint8_t          drop_get_root_note(void);
void             drop_set_root_note(uint8_t root_note);
uint8_t          drop_get_sub_root_note(void);
void             drop_set_sub_root_note(uint8_t root_note);

uint8_t drop_get_seg_count(void);
bool    drop_get_seg(uint8_t index, drop_seg_t *out);
int     drop_find_seg(uint8_t col, uint8_t row);
bool    drop_get_seg_at(uint8_t col, uint8_t row, drop_seg_t *out);
bool    drop_set_seg(const drop_seg_t *seg);
bool    drop_remove_seg(uint8_t col, uint8_t row);
bool    drop_jackpot_at(uint8_t col, uint8_t row);
void    drop_jackpot_set(uint8_t col, uint8_t row, bool on);
void    drop_jackpot_get_map(uint8_t out[DROP_JACKPOT_BYTES]);
void    drop_jackpot_set_map(const uint8_t map[DROP_JACKPOT_BYTES]);

typedef struct { uint8_t x, y; } drop_ball_pos_t;

uint8_t  drop_view_balls(uint32_t loop_tick, drop_ball_pos_t out[DROP_VIEW_BALLS_MAX]);
uint16_t drop_scheduled_impact_count(void);
uint16_t drop_scheduled_jackpot_count(void);

drop_voice_id_t drop_get_focus(void);
void            drop_set_focus(drop_voice_id_t which);

uint8_t  drop_get_impact_polyphony(void);
void     drop_set_impact_polyphony(uint8_t impact_voices);

bool     drop_get_muted(drop_voice_id_t which);
void     drop_set_muted(drop_voice_id_t which, bool muted);
void     drop_set_solo_muted(drop_voice_id_t which, bool muted);
uint8_t  drop_get_gate_pct(drop_voice_id_t which);
void     drop_set_gate_pct(drop_voice_id_t which, uint8_t gate_pct);
uint16_t drop_get_patch(drop_voice_id_t which);
void     drop_set_patch(drop_voice_id_t which, uint16_t patch);
float    drop_get_amp_trim(drop_voice_id_t which);
void     drop_set_amp_trim(drop_voice_id_t which, float amp_scale);
uint16_t drop_get_portamento_ms(drop_voice_id_t which);
void     drop_set_portamento_ms(drop_voice_id_t which, uint16_t ms);

void     drop_get_unison(drop_voice_id_t which, voice_unison_t *out);
void     drop_set_unison(drop_voice_id_t which, const voice_unison_t *unison);
uint8_t  drop_unison_max(drop_voice_id_t which);

void     drop_get_eg0(drop_voice_id_t which, seq_env_t *out);
void     drop_set_eg0(drop_voice_id_t which, const seq_env_t *env);
void     drop_preview_eg0(drop_voice_id_t which, const seq_env_t *env);
void     drop_get_eg1(drop_voice_id_t which, seq_env_t *out);
void     drop_set_eg1(drop_voice_id_t which, const seq_env_t *env);
void     drop_preview_eg1(drop_voice_id_t which, const seq_env_t *env);

void     drop_get_filter(drop_voice_id_t which, seq_filter_t *out);
void     drop_set_filter(drop_voice_id_t which, const seq_filter_t *filter);
void     drop_preview_filter(drop_voice_id_t which, const seq_filter_t *filter);

void     drop_get_dist(drop_voice_id_t which, seq_dist_t *out);
void     drop_set_dist(drop_voice_id_t which, const seq_dist_t *dist);
void     drop_preview_dist(drop_voice_id_t which, const seq_dist_t *dist);
void     drop_reapply_dist(drop_voice_id_t which);

void     drop_get_lfo(drop_voice_id_t which, seq_lfo_t *out);
void     drop_set_lfo(drop_voice_id_t which, const seq_lfo_t *lfo);
bool     drop_lfo1_on_shared_synth(drop_voice_id_t which);
bool     drop_get_lfo2(drop_voice_id_t which, seq_lfo_t *out);
void     drop_set_lfo2(drop_voice_id_t which, const seq_lfo_t *lfo, bool authored);
bool     drop_lfo2_on_shared_synth(drop_voice_id_t which);

void     drop_get_voice_params(drop_voice_id_t which, voice_params_t *out);
void     drop_set_voice(drop_voice_id_t which, uint16_t patch, uint16_t portamento_ms,
                        const voice_params_t *vp, const voice_unison_t *unison);

#ifdef __cplusplus
}
#endif

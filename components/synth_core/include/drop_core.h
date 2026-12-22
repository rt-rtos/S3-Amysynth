#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "seq_model.h"     /* voice_params_t, voice_unison_t */
#include "note_div.h"
#include "arp_core.h"      /* arp_quant_mode_t: the drop snaps as the arp does */

#ifdef __cplusplus
extern "C" {
#endif

/* ── Ball drop engine ────────────────────────────────────────────────────
 * An arp-shaped engine whose pattern comes from a ball game: balls drop from
 * a spawner onto a field of line segments; every impact is one note on the
 * DROP synth (pitch from the segment's row, velocity from the impact speed,
 * gate from the air time to the ball's next impact), and a ball crossing the
 * jackpot cells fires the SUB synth at its root. The loop is simulated once
 * from a seed on the UI task and handed to AMY as repeating tagged events,
 * exactly as the arp's slots are; nothing here runs on the render task.
 *
 * The loop is seamless: balls never meet, so each ball the spawner drops in
 * the loop is simulated alone for up to one loop length and its notes are
 * folded onto the loop, the balls of one pass landing on into the next.
 * Past SEQ_DROP_IMPACT_MAX impacts or SEQ_DROP_JACKPOT_MAX crossings a loop
 * keeps the hardest-hit ones, ties spread over the loop.
 *
 * Field: DROP_COLS x DROP_ROWS cells over the OLED's blue band, DROP_CELL_W x
 * DROP_CELL_H pixels each, the header in the yellow band. Row DROP_ROWS-1 (the
 * bottom) plays the root; each row up is `octaves` scale degrees higher.
 * The sim runs in integer fixed point (DROP_Q fractional bits), so the same
 * seed gives the same loop on the host and the target.
 *
 * Execution context: UI task only, through the amy_helpers ingress FIFO.
 * Setters mark the loop dirty; drop_core_service() re-simulates and re-emits
 * once per UI frame. */

#define DROP_COLS       15
#define DROP_ROWS       8
#define DROP_CELL_W     8
#define DROP_CELL_H     6
#define DROP_FIELD_W    (DROP_COLS * DROP_CELL_W)   /* 120 px */
#define DROP_FIELD_H    (DROP_ROWS * DROP_CELL_H)   /* 48 px: the blue band */

#define DROP_SEG_MAX    16
#define DROP_BALL_MAX   8      /* balls the view draws at once */
#define DROP_SEG_ANGLES 8      /* 22.5 degree steps, 0 = horizontal */
#define DROP_OCT_MAX    4
#define DROP_LOOP_BARS_MAX 8
#define DROP_SPAWN_COL  7      /* the spawner's column */
/* Ceiling of the impact voice count: AMY keeps one voice per sounding pitch.
 * With segment pitch offsets up to DROP_SEG_MAX distinct pitches can sound,
 * and past the voice count a held note is cut. */
#define DROP_VOICES_MAX DROP_ROWS
#define DROP_PORTAMENTO_MAX_MS 100u   /* as ARP_PORTAMENTO_MAX_MS */
/* Bounciness: the restitution of PLAIN and SPLIT segments in Q8 (256 = 1).
 * A bounce's air time is the previous one's times this, so 128 (0.5) halves
 * it every bounce: after the one-beat first fall the bounces run 1, 1/2,
 * 1/4, 1/8 beat. */
#define DROP_BOUNCE_MIN     26u    /* 0.10 */
#define DROP_BOUNCE_MAX     243u   /* 0.95 */
#define DROP_BOUNCE_DEFAULT 179u   /* 0.70 */

typedef enum {
    DROP_SEG_PLAIN = 0,   /* reflect, restitution: the drop's bounce */
    DROP_SEG_SPLIT = 1,   /* reflect left or right by `ratio` from the PRNG */
    DROP_SEG_DAMP  = 2,   /* reflect at a fifth of the speed: ends a ball */
    DROP_SEG_TYPE_COUNT
} drop_seg_type_t;

typedef struct {
    uint8_t col;      /* 0..DROP_COLS-1 */
    uint8_t row;      /* 0..DROP_ROWS-1, 0 = top */
    uint8_t angle;    /* 0..DROP_SEG_ANGLES-1 */
    uint8_t type;     /* drop_seg_type_t */
    uint8_t ratio;    /* SPLIT: percent of balls sent left, 0..100 */
    /* Chromatic semitones added to the row's note, never re-quantized,
     * +-SEQ_STEP_PITCH_OFS_MAX. */
    int8_t  pitch_ofs;
    /* Percentage points of full scale added to the impact velocity,
     * +-SEQ_STEP_VEL_ADJ_MAX; the sum is clamped to 0..1, so 0 can silence a
     * hit. */
    int8_t  vel_adj;
} drop_seg_t;

/* Jackpot cells: one bit per cell, row-major (bit col + row * DROP_COLS).
 * Any number of cells, placed one at a time; adjacent cells form one region
 * (a ball inside the set fires again only after leaving it). */
#define DROP_JACKPOT_BYTES ((DROP_COLS * DROP_ROWS + 7) / 8)

/* The two synths: the impact voice and the jackpot (sub) voice. */
typedef enum { DROP_VOICE_MAIN = 0, DROP_VOICE_SUB = 1, DROP_VOICE_COUNT } drop_which_t;

/* One drop voice's persisted state (part of the project's DROP section). */
typedef struct {
    uint16_t       patch;
    uint16_t       portamento_ms;
    voice_params_t vp;
    voice_unison_t unison;          /* count 0 = never set */
    bool           muted;
    uint8_t        gate_pct;
} drop_voice_params_t;

/* The drop's persisted state (the project's DROP section). */
typedef struct {
    bool       enabled;
    note_div_t rate;
    uint8_t    loop_bars, octaves;
    uint32_t   seed;
    bool       seed_frozen;
    uint8_t    scale, root, sub_root, quant_mode;   /* quant_mode: arp_quant_mode_t */
    uint8_t    seg_count;
    drop_seg_t segs[DROP_SEG_MAX];
    uint8_t    jackpot[DROP_JACKPOT_BYTES];
    drop_voice_params_t voice[DROP_VOICE_COUNT];
    uint8_t    bounce;      /* DROP_BOUNCE_MIN..MAX, Q8 */
    uint8_t    voices;      /* impact voice count, 1..DROP_VOICES_MAX */
} drop_params_t;

/* Fallback values of the project format for the drop: off, 1/4 over two
 * bars, the boot field (a floor under the spawner and one jackpot cell),
 * root C3 with the sub an octave down, PULSE and SINE voices. Pure; any
 * task; fills every field. Never reads Kconfig - drop_core_init() applies
 * the CONFIG_SEQ_DROP_* overlay at boot. */
void drop_params_defaults(drop_params_t *out);

/* ── Lifecycle ── */
void drop_core_init(void);

/* Re-simulate the loop and re-emit it now; setters mark dirty instead and
 * let drop_core_service() coalesce. */
void drop_core_refresh(void);

/* Cancel every scheduled drop event without re-emitting (transport stop),
 * leaving the configuration alone. Does NOT silence a note mid-gate: follow
 * with sequencer_kill_synth_voices() on both slots, as the transport does. */
void drop_core_clear_all(void);

/* Drain a pending coalesced refresh; cheap no-op otherwise. Once per UI
 * frame. */
void drop_core_service(void);

/* Request a coalesced refresh (the transport on resume, OOM resync). */
void drop_core_mark_dirty(void);

/* ── Loop parameters (each marks dirty) ── */
void       drop_set_enabled(bool enabled);
bool       drop_get_enabled(void);
/* Per synth. The user mute, apart from
 * enabled: muting clears and kills at once, the other synth re-emits.
 * Persisted. Out-of-range `w` is ignored (get: false). */
void       drop_set_muted(drop_which_t w, bool muted);
bool       drop_get_muted(drop_which_t w);
/* Solo duck from the sequencer's solo hook, per synth; not persisted. */
void       drop_set_solo_muted(drop_which_t w, bool muted);
void       drop_set_rate(note_div_t rate);        /* ids >= NOTE_DIV_STD_COUNT ignored */
note_div_t drop_get_rate(void);
void       drop_set_loop_bars(uint8_t bars);      /* clamped 1..DROP_LOOP_BARS_MAX */
uint8_t    drop_get_loop_bars(void);
void       drop_set_octaves(uint8_t octaves);     /* clamped 1..DROP_OCT_MAX */
uint8_t    drop_get_octaves(void);
/* Restitution of PLAIN and SPLIT segments, Q8, clamped to
 * DROP_BOUNCE_MIN..DROP_BOUNCE_MAX (DAMP keeps its own 0.2). */
void       drop_set_bounce(uint8_t q8);
uint8_t    drop_get_bounce(void);
/* Per synth: the share of a note's span it sounds, clamped 10..100. DROP: of
 * the air time to the ball's next impact; SUB: of the spawn interval. */
void       drop_set_gate_pct(drop_which_t w, uint8_t gate_pct);
uint8_t    drop_get_gate_pct(drop_which_t w);
/* The seed the loop is simulated from. reroll draws a new one unless the
 * seed is frozen; set takes any value (a loaded project). */
void       drop_set_seed(uint32_t seed);
uint32_t   drop_get_seed(void);
void       drop_reroll_seed(void);
void       drop_set_seed_frozen(bool frozen);
bool       drop_get_seed_frozen(void);
void       drop_set_scale(uint8_t scale_index);
uint8_t    drop_get_scale(void);
void       drop_set_root_note(uint8_t root_note);     /* DROP synth, bottom row */
uint8_t    drop_get_root_note(void);
void       drop_set_sub_root_note(uint8_t root_note); /* SUB synth */
uint8_t    drop_get_sub_root_note(void);
/* What the rows snap to, with the arp's three sources (arp_set_quant_mode). */
void       drop_set_quant_mode(arp_quant_mode_t mode);
arp_quant_mode_t drop_get_quant_mode(void);

/* ── Field (each marks dirty) ── */
uint8_t drop_get_seg_count(void);
bool    drop_get_seg(uint8_t idx, drop_seg_t *out);
/* Index of the segment on a cell, or -1. */
int     drop_find_seg(uint8_t col, uint8_t row);
/* Place `seg` on its cell, replacing the one there; false when the field is
 * full or a field is out of range. Angle, type, ratio, pitch_ofs and vel_adj
 * are clamped. */
bool    drop_set_seg(const drop_seg_t *seg);
bool    drop_remove_seg(uint8_t col, uint8_t row);
bool    drop_jackpot_at(uint8_t col, uint8_t row);
void    drop_jackpot_set(uint8_t col, uint8_t row, bool on);
uint8_t drop_jackpot_count(void);
void    drop_jackpot_get_map(uint8_t out[DROP_JACKPOT_BYTES]);
void    drop_jackpot_set_map(const uint8_t map[DROP_JACKPOT_BYTES]);

/* ── Per-synth voice (DROP_VOICE_MAIN / DROP_VOICE_SUB) ── */
void     drop_set_patch(drop_which_t w, uint16_t patch);   /* rebuilds the slot */
uint16_t drop_get_patch(drop_which_t w);
/* Live FM voice edits: the arp's contract (arp_core.h,
 * arp_core_fm_voice_changed()), for each voice on SEQ_PATCH_FM_CUSTOM. */
void     drop_core_fm_voice_changed(uint8_t what);
/* Impact voice count of the DROP slot, 1..DROP_VOICES_MAX (clamped); the SUB
 * slot always has SEQ_DROP_SUB_VOICES. Default SEQ_DROP_VOICES; saved in the
 * project's DROP section. A change rebuilds the DROP slot as drop_set_patch()
 * does, which ends sounding notes, and the loop re-emits on the next service
 * frame. The patch's osc budget can hold the built count below this
 * (sequencer_core_clamp_patch_voices()). */
void     drop_set_voices(uint8_t n);
uint8_t  drop_get_voices(void);
void     drop_set_portamento_ms(drop_which_t w, uint16_t ms);
uint16_t drop_get_portamento_ms(drop_which_t w);
void     drop_set_amp_scale(drop_which_t w, float v);     /* 0..1, marks dirty */
float    drop_get_amp_scale(drop_which_t w);
void     drop_get_vp(drop_which_t w, voice_params_t *out);
void     drop_get_unison(drop_which_t w, voice_unison_t *out);
uint8_t  drop_unison_max(drop_which_t w);
/* As arp_set_unison(): clamps, stores, rebuilds the slot when the effective
 * count (bypass ? 1 : count) or (while it carries copies) the stereo flag
 * moved, else pushes the rest live (voice_push_unison_live()). */
void     drop_set_unison(drop_which_t w, const voice_unison_t *u);

/* ── The shared editors (ADSR, EG1, filter, LFO, LFO2, DIST), per synth,
 * with the arp's contracts (arp_core.h): set stores, marks the group
 * authored and pushes; preview pushes only; reapply re-asserts the stored
 * dist after a rebuild. */
void     drop_get_envelope(drop_which_t w, seq_env_t *out);
void     drop_set_envelope(drop_which_t w, const seq_env_t *env);
void     drop_preview_envelope(drop_which_t w, const seq_env_t *env);
void     drop_get_envelope2(drop_which_t w, seq_env_t *out);
void     drop_set_envelope2(drop_which_t w, const seq_env_t *env);
void     drop_preview_envelope2(drop_which_t w, const seq_env_t *env);
void     drop_get_filter(drop_which_t w, seq_filter_t *out);
void     drop_set_filter(drop_which_t w, const seq_filter_t *f);
void     drop_preview_filter(drop_which_t w, const seq_filter_t *f);
void     drop_get_dist(drop_which_t w, seq_dist_t *out);
void     drop_set_dist(drop_which_t w, const seq_dist_t *d);
void     drop_preview_dist(drop_which_t w, const seq_dist_t *d);
void     drop_reapply_dist(drop_which_t w);
void     drop_get_lfo(drop_which_t w, seq_lfo_t *out);
void     drop_set_lfo(drop_which_t w, const seq_lfo_t *lfo);
bool     drop_lfo_bound(drop_which_t w);
bool     drop_get_lfo2(drop_which_t w, seq_lfo_t *out);   /* returns: open */
void     drop_set_lfo2(drop_which_t w, const seq_lfo_t *lfo, bool open);
bool     drop_lfo2_bound(drop_which_t w);
/* The whole voice at once (a loaded project): stores patch, glide, voice
 * block and unison, clamps, and rebuilds the slot once. */
void     drop_set_voice(drop_which_t w, uint16_t patch, uint16_t portamento_ms,
                        const voice_params_t *vp, const voice_unison_t *uni);

/* Screen focus: which synth the patch gesture and the status row address.
 * Session state, not persisted. */
drop_which_t drop_get_focus(void);
void         drop_set_focus(drop_which_t w);

/* ── View ── */
typedef struct { uint8_t x, y; } drop_ball_pos_t;   /* field pixels */

/* Ball positions at `loop_tick` (0..drop_loop_ticks()-1) of the current
 * loop, the balls of the previous pass included: the deterministic sim
 * stepped on from the last call (a playhead that moved back has wrapped).
 * At most DROP_BALL_MAX are tracked; the rest still play, undrawn. Returns
 * the count written. UI task only. */
uint8_t  drop_view_balls(uint32_t loop_tick, drop_ball_pos_t out[DROP_BALL_MAX]);
/* The loop length in sequencer ticks (loop_bars x SEQ_TICKS_PER_BAR). */
uint32_t drop_loop_ticks(void);
/* Impacts and jackpot crossings the last refresh emitted (0 while the loop
 * is not playing). */
uint16_t drop_last_impact_count(void);
uint16_t drop_last_jackpot_count(void);

/* Print the loop state and the last emitted loop (one line per impact and
 * crossing: tick, note, velocity, gate) to the console, for the DEV
 * sequencer dump; returns the lines printed. UI task only. */
unsigned drop_core_dump(void);

/* Segment direction for drawing: unit vector of `angle` in DROP_Q fixed
 * point (x right, y down). */
#define DROP_Q 12
void     drop_seg_dir(uint8_t angle, int32_t *dx, int32_t *dy);

#ifdef __cplusplus
}
#endif

#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "sequencer_core.h"
#include "display_ratchet.h"
#include "amy.h"              /* AMY_SEQUENCER_PPQ behind SEQ_TICKS_PER_STEP */
#include "seq_core_config.h"  /* SEQ_TICKS_PER_STEP */
#include "seq_clamp.h"
#include <string.h>

/* ════════════════════════════════════════════════════════════════════════
 *  Ratchet grid — the Step Trig step's hits by tick column and pitch row
 * ════════════════════════════════════════════════════════════════════════
 * Contract and gestures: synth_ui.h. Addressed by the same grid cursor as
 * Step Trig. The hit list lives in the core only: every handler reads it
 * back, edits a copy and writes the whole list through
 * sequencer_core_set_step_ratchet_hits(); whether an add is refused is
 * sequencer_core_ratchet_hits_valid()'s call (rg_add_candidate). */

_Static_assert(SEQ_MAX_RATCHET <= TICKLANE_MAX_MARKS, "every hit fits the lane's marks");
_Static_assert(SEQ_TICKS_PER_STEP <= 16, "blocked columns fit the lane's 16-bit mask");

#define RG_REFUSE_MS 250u

static bool       s_rg_active       = false;
static uint8_t    s_rg_col          = 0;   /* cursor column, 0..SEQ_TICKS_PER_STEP-1 */
/* Refusal flash: the cursor column draws inverted until this tick. The
 * derived flag is folded into the view signature, so the frame redraws when
 * the window closes. */
static TickType_t s_rg_refuse_until = 0;

static bool rg_refuse_active(void)
{
    return (int32_t)(s_rg_refuse_until - xTaskGetTickCount()) > 0;
}

static void rg_refuse(void)
{
    s_rg_refuse_until = xTaskGetTickCount() + pdMS_TO_TICKS(RG_REFUSE_MS);
}

/* Index of the hit on `col`, or -1. */
static int rg_hit_at(const uint8_t *hits, uint8_t n, uint8_t col)
{
    for (uint8_t k = 0; k < n; k++) {
        if (SEQ_RHIT_COL(hits[k]) == col) return k;
    }
    return -1;
}

/* The list with a pitch-0 hit added on empty column `col`, into out[0..n].
 * False when the add is refused: the list is full or the candidate fails
 * the core's validation (a neighbour closer than SEQ_RHIT_MIN_GAP). The click
 * and the blocked-column mask both ask this. */
static bool rg_add_candidate(const uint8_t *hits, uint8_t n, uint8_t col,
                             uint8_t out[SEQ_MAX_RATCHET])
{
    if (n >= SEQ_MAX_RATCHET) return false;
    uint8_t at = 0;
    while (at < n && SEQ_RHIT_COL(hits[at]) < col) at++;
    memcpy(out, hits, at);
    out[at] = SEQ_RHIT_MAKE(col, 0);
    memcpy(&out[at + 1u], &hits[at], (size_t)(n - at));
    return sequencer_core_ratchet_hits_valid(out, (uint8_t)(n + 1u));
}

bool synth_ui_ratchet_is_active(void)
{
    return s_rg_active && synth_ui_stepedit_is_active();
}

void synth_ui_ratchet_open(void)
{
    if (!synth_ui_stepedit_is_active()) return;
    uint8_t hits[SEQ_MAX_RATCHET];
    (void)sequencer_core_get_step_ratchet_hits(seq_state.active_layer_idx,
                                               seq_state.selected_track,
                                               seq_state.selected_step, hits);
    s_rg_col          = SEQ_RHIT_COL(hits[0]);
    s_rg_refuse_until = 0;
    s_rg_active       = true;
    s_force_redraw    = true;
}

void synth_ui_ratchet_close(void)
{
    s_rg_active    = false;
    s_force_redraw = true;
}

bool synth_ui_ratchet_handle_encoder(long steps, bool shift)
{
    if (!synth_ui_ratchet_is_active()) return false;
    if (!shift) {
        int c = (int)s_rg_col + (int)steps;
        s_rg_col = (uint8_t)SEQ_CLAMP_INT(c, 0, SEQ_TICKS_PER_STEP - 1);
        s_force_redraw = true;
        return true;
    }
    uint8_t li = seq_state.active_layer_idx;
    uint8_t t  = seq_state.selected_track;
    uint8_t s  = seq_state.selected_step;
    uint8_t hits[SEQ_MAX_RATCHET];
    uint8_t n = sequencer_core_get_step_ratchet_hits(li, t, s, hits);
    int k = rg_hit_at(hits, n, s_rg_col);
    if (k < 0) {
        rg_refuse();
    } else {
        int p = (int)SEQ_RHIT_PITCH(hits[k]) + (int)steps;
        p = SEQ_CLAMP_INT(p, -SEQ_RHIT_PITCH_MAX, SEQ_RHIT_PITCH_MAX);
        hits[k] = SEQ_RHIT_MAKE(s_rg_col, p);
        (void)sequencer_core_set_step_ratchet_hits(li, t, s, hits, n);
    }
    s_force_redraw = true;
    return true;
}

bool synth_ui_ratchet_handle_button(void)
{
    if (!synth_ui_ratchet_is_active()) return false;
    uint8_t li = seq_state.active_layer_idx;
    uint8_t t  = seq_state.selected_track;
    uint8_t s  = seq_state.selected_step;
    uint8_t hits[SEQ_MAX_RATCHET];
    uint8_t n = sequencer_core_get_step_ratchet_hits(li, t, s, hits);
    int k = rg_hit_at(hits, n, s_rg_col);
    if (k >= 0) {
        /* A step keeps at least one hit: turning it off is the grid page's job. */
        if (n <= 1) {
            rg_refuse();
        } else {
            memmove(&hits[k], &hits[k + 1], (size_t)(n - 1u - (uint8_t)k));
            (void)sequencer_core_set_step_ratchet_hits(li, t, s, hits, (uint8_t)(n - 1u));
        }
    } else {
        uint8_t cand[SEQ_MAX_RATCHET];
        if (rg_add_candidate(hits, n, s_rg_col, cand))
            (void)sequencer_core_set_step_ratchet_hits(li, t, s, cand, (uint8_t)(n + 1u));
        else
            rg_refuse();
    }
    s_force_redraw = true;
    return true;
}

void synth_ui_ratchet_handle_shoulder(void)
{
    (void)synth_ui_ratchet_handle_button();
}

void ratchet_build_view(ratchet_view_t *out)
{
    uint8_t li = seq_state.active_layer_idx;
    uint8_t t  = seq_state.selected_track;
    uint8_t s  = seq_state.selected_step;
    uint8_t hits[SEQ_MAX_RATCHET];
    uint8_t n    = sequencer_core_get_step_ratchet_hits(li, t, s, hits);
    uint8_t play = sequencer_core_get_step_ratchet_playable(li, t, s);

    memset(out, 0, sizeof(*out));   /* unused marks hash as zeros */
    out->layer_idx = li;
    out->track_idx = t;
    out->step_idx  = s;
    ticklane_view_t *lane = &out->lane;
    lane->cols       = SEQ_TICKS_PER_STEP;
    lane->origin_col = 0;
    lane->row_min    = -SEQ_RHIT_PITCH_MAX;
    lane->row_max    = SEQ_RHIT_PITCH_MAX;
    lane->n_marks    = n;
    for (uint8_t k = 0; k < n; k++) {
        lane->marks[k].col = SEQ_RHIT_COL(hits[k]);
        lane->marks[k].row = SEQ_RHIT_PITCH(hits[k]);
        lane->marks[k].dim = k >= play ? 1u : 0u;
    }
    /* Columns where a click would be refused draw no free cells. */
    uint16_t blocked = 0;
    for (uint8_t c = 0; c < SEQ_TICKS_PER_STEP; c++) {
        uint8_t cand[SEQ_MAX_RATCHET];
        if (rg_hit_at(hits, n, c) < 0 && !rg_add_candidate(hits, n, c, cand))
            blocked |= (uint16_t)(1u << c);
    }
    lane->blocked_lo = (uint8_t)(blocked & 0xFFu);
    lane->blocked_hi = (uint8_t)(blocked >> 8);
    lane->cursor_col   = s_rg_col;
    lane->cursor_flash = rg_refuse_active() ? 1u : 0u;
    int k = rg_hit_at(hits, n, s_rg_col);
    out->cursor_pitch = k >= 0 ? SEQ_RHIT_PITCH(hits[k]) : (int8_t)RATCHET_PITCH_NONE;
}

uint32_t ratchet_view_signature(ratchet_view_t *out)
{
    ratchet_build_view(out);
    return fnv1a_bytes(FNV1A_OFFSET, out, sizeof(*out));
}

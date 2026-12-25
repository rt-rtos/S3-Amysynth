#include "drop_core.h"
#include "sequencer_core.h"
#include "sequencer.h"
#include "amy_helpers.h"
#include "voice_config.h"
#include "lfo_bank.h"
#include "lfo_targets.h"
#include "seq_core_config.h"
#include "synth_slots.h"
#include "custompatches/fm_voice.h"
#include "quantizer.h"
#include "seq_clamp.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "diag_heap.h"
#include <string.h>
#include <stdio.h>

#ifndef CONFIG_SEQ_DROP_DEFAULT_ENABLED
#define CONFIG_SEQ_DROP_DEFAULT_ENABLED 0
#endif

#define SCALE_INDEX_CHROMATIC 0
#define MIDI_NOTE_C2          36
#define MIDI_NOTE_C3          48
#define MIDI_NOTE_MAX         127
#define SEMITONES_PER_OCTAVE  12

#define FULL_SPEED_VELOCITY   0.9f
#define TAGS_PER_VOICE        2u

#define OLED_W_PX             128
#define OLED_H_PX             64
#define SCREEN_HEADER_H_PX    16

typedef int32_t q12_t;
#define Q12_BITS              12
#define Q12(n)                ((q12_t)(n) << Q12_BITS)

#define FULL_FALL_TICKS       AMY_SEQUENCER_PPQ
#define GRAVITY               ((2 * Q12(DROP_FIELD_H_PX)) / (FULL_FALL_TICKS * FULL_FALL_TICKS))
#define FULL_FALL_SPEED       (GRAVITY * FULL_FALL_TICKS)
#define STANDSTILL_SPEED      (Q12(1) / 4)
#define SEGMENT_HALF_LENGTH   Q12(DROP_CELL_W_PX / 2)
#define CLEARANCES_PER_PX     16
#define SURFACE_CLEARANCE     (Q12(1) / CLEARANCES_PER_PX)

#define RESTITUTION_BITS      8
#define RESTITUTION_ONE_Q8    (1 << RESTITUTION_BITS)
#define DAMP_RESTITUTION_Q8   DROP_RESTITUTION_Q8(0.20)

#define GOLDEN_RATIO_U32      0x9E3779B9u

static const char *TAG = "drop_core";

_Static_assert(NOTE_DIV_PPQ == AMY_SEQUENCER_PPQ, "note_div ticks are AMY sequencer ticks");
_Static_assert(DROP_FIELD_W_PX <= OLED_W_PX && DROP_FIELD_H_PX + SCREEN_HEADER_H_PX <= OLED_H_PX,
               "field fits under the header");
_Static_assert(SEQ_DROP_VOICES >= 1 && SEQ_DROP_VOICES <= DROP_IMPACT_POLYPHONY_MAX,
               "boot voice count outside the settable range");
_Static_assert(SEQ_DROP_TAG_COUNT == DROP_VOICE_COUNT * TAGS_PER_VOICE,
               "one note-off and one note-on tag per voice");
_Static_assert(CONFIG_SEQ_DROP_DEFAULT_PATCH <= SEQ_PATCH_MAX &&
               CONFIG_SEQ_DROP_SUB_DEFAULT_PATCH <= SEQ_PATCH_MAX,
               "boot patch outside the settable range");
_Static_assert(CONFIG_SEQ_DROP_DEFAULT_ROOT_NOTE <= MIDI_NOTE_MAX,
               "boot root outside the MIDI range");

typedef struct {
    uint16_t       patch;
    voice_params_t vp;
    uint16_t       portamento_ms;
    voice_unison_t unison;
    uint8_t        gate_pct;
    bool           muted;
    bool           solo_muted;
} drop_voice_t;

typedef struct {
    bool       enabled;
    uint8_t    focus;
    note_div_t rate;
    uint8_t    loop_bars;
    uint8_t    degrees_per_row;
    uint8_t    bounce_q8;
    uint32_t   seed;
    bool       seed_frozen;
    uint8_t    scale_index;
    uint8_t    root_note;
    uint8_t    sub_root_note;
    arp_quant_mode_t quant_mode;
    drop_seg_t segs[DROP_SEG_MAX];
    uint8_t    seg_count;
    uint8_t    jackpot_map[DROP_JACKPOT_BYTES];
    drop_voice_t voice[DROP_VOICE_COUNT];
} drop_state_t;

static drop_state_t s_drop;
static uint8_t s_impact_polyphony = SEQ_DROP_VOICES;

static volatile bool s_reschedule_requested = false;
static uint32_t s_wanted_view_generation = 1;

static uint16_t s_scheduled_impacts  = 0;
static uint16_t s_scheduled_jackpots = 0;

void drop_core_request_reschedule(void)
{
    s_reschedule_requested = true;
}

static inline void drop_mark_loop_and_view_dirty(void)
{
    s_wanted_view_generation++;
    drop_core_request_reschedule();
}

static inline bool voice_exists(drop_voice_id_t which)
{
    return (unsigned)which < DROP_VOICE_COUNT;
}

static inline uint8_t synth_of(drop_voice_id_t which)
{
    return (which == DROP_VOICE_SUB) ? DROP_SUB_SYNTH : DROP_SYNTH;
}

static inline uint32_t tag_base_of(drop_voice_id_t which)
{
    return sequencer_core_drop_tag_base() + (uint32_t)which * TAGS_PER_VOICE;
}

static inline uint8_t polyphony_of(drop_voice_id_t which)
{
    return (which == DROP_VOICE_SUB) ? SEQ_DROP_SUB_VOICES : s_impact_polyphony;
}

uint32_t drop_loop_ticks(void)
{
    return (uint32_t)s_drop.loop_bars * SEQ_TICKS_PER_BAR;
}

static inline uint32_t spawn_interval_ticks(void)
{
    return note_div_ticks(s_drop.rate);
}

static uint16_t jackpot_bit_index(uint8_t col, uint8_t row)
{
    return (uint16_t)(row * DROP_COLS + col);
}

static void jackpot_map_write(uint8_t map[DROP_JACKPOT_BYTES], uint8_t col, uint8_t row, bool on)
{
    uint16_t bit  = jackpot_bit_index(col, row);
    uint8_t  mask = (uint8_t)(1u << (bit % 8u));
    if (on) map[bit / 8u] |= mask;
    else    map[bit / 8u] &= (uint8_t)~mask;
}

bool drop_jackpot_at(uint8_t col, uint8_t row)
{
    if (col >= DROP_COLS || row >= DROP_ROWS) return false;
    uint16_t bit = jackpot_bit_index(col, row);
    return (s_drop.jackpot_map[bit / 8u] >> (bit % 8u)) & 1u;
}

static uint8_t drop_jackpot_count(void)
{
    uint8_t count = 0;
    for (uint8_t i = 0; i < DROP_JACKPOT_BYTES; i++)
        count += (uint8_t)__builtin_popcount(s_drop.jackpot_map[i]);
    return count;
}

typedef struct {
    q12_t x, y;
} vec2_q12_t;

static inline q12_t q12_mul(q12_t a, q12_t b)
{
    return (q12_t)(((int64_t)a * b) >> Q12_BITS);
}

static inline q12_t q12_abs(q12_t value)          { return (value < 0) ? -value : value; }
static inline q12_t q12_min(q12_t a, q12_t b)     { return (a < b) ? a : b; }
static inline q12_t q12_max(q12_t a, q12_t b)     { return (a < b) ? b : a; }
static inline int32_t q12_floor(q12_t value)      { return value >> Q12_BITS; }

static inline vec2_q12_t vec2_add(vec2_q12_t a, vec2_q12_t b)
{
    return (vec2_q12_t){ a.x + b.x, a.y + b.y };
}

static inline vec2_q12_t vec2_sub(vec2_q12_t a, vec2_q12_t b)
{
    return (vec2_q12_t){ a.x - b.x, a.y - b.y };
}

static inline int64_t vec2_dot_q24(vec2_q12_t a, vec2_q12_t b)
{
    return (int64_t)a.x * b.x + (int64_t)a.y * b.y;
}

static uint32_t xorshift32(uint32_t state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

static uint32_t murmur3_finalizer(uint32_t hash)
{
    hash ^= hash >> 16;
    hash *= 0x85EBCA6Bu;
    hash ^= hash >> 13;
    hash *= 0xC2B2AE35u;
    hash ^= hash >> 16;
    return hash;
}

typedef struct {
    vec2_q12_t position;
    vec2_q12_t velocity;
    uint32_t   rng_state;
    uint16_t   age_ticks;
    bool       alive;
    bool       in_jackpot;
} drop_ball_t;

typedef struct {
    bool    impact;
    uint8_t impact_segment;
    q12_t   impact_speed;
    bool    entered_jackpot;
    q12_t   jackpot_speed;
} drop_ball_events_t;

typedef struct {
    vec2_q12_t center;
    vec2_q12_t direction;
    vec2_q12_t normal;
    uint8_t    row;
    uint8_t    type;
    uint8_t    percent_left;
} drop_segment_geometry_t;

static struct {
    drop_segment_geometry_t segments[DROP_SEG_MAX];
    uint8_t                 segment_count;
    bool                    has_jackpots;
} s_field;

static const vec2_q12_t s_direction_of_angle[DROP_SEG_ANGLES] = {
    { 4096,    0 }, { 3784, 1567 }, { 2896, 2896 }, { 1567, 3784 },
    {    0, 4096 }, {-1567, 3784 }, {-2896, 2896 }, {-3784, 1567 },
};

static inline q12_t cell_center_x(uint8_t col)
{
    return Q12(col * DROP_CELL_W_PX) + Q12(DROP_CELL_W_PX) / 2;
}

static inline q12_t cell_center_y(uint8_t row)
{
    return Q12(row * DROP_CELL_H_PX) + Q12(DROP_CELL_H_PX) / 2;
}

static void field_prepare(void)
{
    s_field.segment_count = s_drop.seg_count;
    for (uint8_t i = 0; i < s_field.segment_count; i++) {
        const drop_seg_t *seg = &s_drop.segs[i];
        vec2_q12_t direction = s_direction_of_angle[seg->angle_index];
        s_field.segments[i] = (drop_segment_geometry_t){
            .center       = { cell_center_x(seg->col), cell_center_y(seg->row) },
            .direction    = direction,
            .normal       = { -direction.y, direction.x },
            .row          = seg->row,
            .type         = seg->type,
            .percent_left = seg->split_left_percent,
        };
    }
    s_field.has_jackpots = drop_jackpot_count() != 0;
}

static inline uint32_t ball_rand(drop_ball_t *ball)
{
    ball->rng_state = xorshift32(ball->rng_state);
    return ball->rng_state;
}

static drop_ball_t ball_spawn(uint32_t ball_index)
{
    uint32_t ball_seed = murmur3_finalizer(s_drop.seed + ball_index * GOLDEN_RATIO_U32);
    drop_ball_t ball = {
        .rng_state = ball_seed ? ball_seed : GOLDEN_RATIO_U32,
        .alive     = true,
    };
    q12_t half_cell = Q12(DROP_CELL_W_PX) / 2;
    q12_t jitter = (q12_t)(ball_rand(&ball) % (uint32_t)(2 * half_cell + 1)) - half_cell;
    ball.position.x = cell_center_x(DROP_SPAWN_COL) + jitter;
    return ball;
}

static bool move_comes_near_segment(vec2_q12_t from, vec2_q12_t to, vec2_q12_t center)
{
    const q12_t reach = SEGMENT_HALF_LENGTH + SURFACE_CLEARANCE;
    return q12_max(from.x, to.x) >= center.x - reach && q12_min(from.x, to.x) <= center.x + reach &&
           q12_max(from.y, to.y) >= center.y - reach && q12_min(from.y, to.y) <= center.y + reach;
}

static bool move_hits_segment(vec2_q12_t from, vec2_q12_t to,
                              const drop_segment_geometry_t *segment, vec2_q12_t *out_rebound_from)
{
    if (!move_comes_near_segment(from, to, segment->center)) return false;

    int64_t from_side = vec2_dot_q24(vec2_sub(from, segment->center), segment->normal);
    int64_t to_side   = vec2_dot_q24(vec2_sub(to, segment->center), segment->normal);
    bool crosses_line = (from_side > 0 && to_side <= 0) || (from_side < 0 && to_side >= 0);
    if (!crosses_line) return false;

    q12_t move_fraction = (q12_t)((from_side << Q12_BITS) / (from_side - to_side));
    vec2_q12_t move = vec2_sub(to, from);
    vec2_q12_t crossing = { from.x + q12_mul(move.x, move_fraction),
                            from.y + q12_mul(move.y, move_fraction) };
    int64_t along_segment =
        vec2_dot_q24(vec2_sub(crossing, segment->center), segment->direction) >> Q12_BITS;
    if (along_segment < -SEGMENT_HALF_LENGTH || along_segment > SEGMENT_HALF_LENGTH) return false;

    int32_t incoming_side = (from_side > 0) ? 1 : -1;
    out_rebound_from->x = crossing.x + incoming_side * (segment->normal.x / CLEARANCES_PER_PX);
    out_rebound_from->y = crossing.y + incoming_side * (segment->normal.y / CLEARANCES_PER_PX);
    return true;
}

static q12_t ball_reflect(drop_ball_t *ball, vec2_q12_t normal, int32_t restitution_q8)
{
    q12_t normal_velocity = (q12_t)(vec2_dot_q24(ball->velocity, normal) >> Q12_BITS);
    q12_t velocity_change = (q12_t)(((int64_t)(RESTITUTION_ONE_Q8 + restitution_q8) *
                                     normal_velocity) >> RESTITUTION_BITS);
    ball->velocity.x -= q12_mul(velocity_change, normal.x);
    ball->velocity.y -= q12_mul(velocity_change, normal.y);
    return q12_abs(normal_velocity);
}

static void ball_send_left_or_right(drop_ball_t *ball, uint8_t percent_left, q12_t min_speed)
{
    q12_t speed = q12_max(q12_abs(ball->velocity.x), min_speed);
    bool goes_left = (ball_rand(ball) % 100u) < percent_left;
    ball->velocity.x = goes_left ? -speed : speed;
}

static bool ball_bounce(drop_ball_t *ball, vec2_q12_t destination, drop_ball_events_t *events)
{
    for (uint8_t i = 0; i < s_field.segment_count; i++) {
        const drop_segment_geometry_t *segment = &s_field.segments[i];
        vec2_q12_t rebound_from;
        if (!move_hits_segment(ball->position, destination, segment, &rebound_from)) continue;

        int32_t restitution_q8 = (segment->type == DROP_SEG_DAMP) ? DAMP_RESTITUTION_Q8
                                                                  : (int32_t)s_drop.bounce_q8;
        q12_t impact_speed = ball_reflect(ball, segment->normal, restitution_q8);
        ball->position = rebound_from;
        if (segment->type == DROP_SEG_SPLIT)
            ball_send_left_or_right(ball, segment->percent_left, impact_speed / 4);

        events->impact         = true;
        events->impact_segment = i;
        events->impact_speed   = impact_speed;
        return true;
    }
    return false;
}

static bool ball_stands_still(const drop_ball_t *ball)
{
    return q12_abs(ball->velocity.x) < STANDSTILL_SPEED &&
           q12_abs(ball->velocity.y) < STANDSTILL_SPEED;
}

static bool ball_left_field(const drop_ball_t *ball)
{
    const q12_t ceiling = -Q12(DROP_FIELD_H_PX);
    return ball->position.x < 0 || ball->position.x >= Q12(DROP_FIELD_W_PX) ||
           ball->position.y < ceiling || ball->position.y >= Q12(DROP_FIELD_H_PX);
}

static bool ball_is_over_jackpot(const drop_ball_t *ball)
{
    uint8_t x_px = (uint8_t)q12_floor(ball->position.x);
    uint8_t y_px = (uint8_t)q12_floor(q12_max(ball->position.y, 0));
    return drop_jackpot_at(x_px / DROP_CELL_W_PX, y_px / DROP_CELL_H_PX);
}

static void ball_detect_jackpot(drop_ball_t *ball, drop_ball_events_t *events)
{
    bool was_in_jackpot = ball->in_jackpot;
    ball->in_jackpot = ball_is_over_jackpot(ball);
    if (ball->in_jackpot && !was_in_jackpot) {
        events->entered_jackpot = true;
        events->jackpot_speed   = q12_abs(ball->velocity.y);
    }
}

static drop_ball_events_t ball_step(drop_ball_t *ball, uint32_t max_age_ticks)
{
    drop_ball_events_t events = { 0 };
    ball->velocity.y += GRAVITY;
    vec2_q12_t destination = vec2_add(ball->position, ball->velocity);
    bool bounced = ball_bounce(ball, destination, &events);
    if (!bounced) ball->position = destination;
    ball->age_ticks++;

    bool came_to_rest = bounced && ball_stands_still(ball);
    if (came_to_rest || ball_left_field(ball) || ball->age_ticks >= max_age_ticks) {
        ball->alive = false;
        return events;
    }
    if (s_field.has_jackpots) ball_detect_jackpot(ball, &events);
    return events;
}

typedef struct {
    uint16_t tick;
    uint16_t air_ticks;
    uint16_t speed;
    uint8_t  row;
    uint8_t  segment;
} drop_impact_t;

typedef struct {
    uint16_t tick;
    uint16_t speed;
} drop_jackpot_hit_t;

typedef struct {
    uint16_t           impact_count;
    uint16_t           jackpot_count;
    uint16_t           softest_impact_when_full;
    uint16_t           softest_jackpot_when_full;
    drop_impact_t      impacts[SEQ_DROP_MAX_IMPACTS_PER_LOOP];
    drop_jackpot_hit_t jackpots[SEQ_DROP_MAX_JACKPOTS_PER_LOOP];
} drop_recording_t;

static drop_recording_t s_recording;

static uint32_t loudness_rank(uint16_t speed, uint16_t tick, uint8_t row)
{
    uint32_t hash = ((uint32_t)tick * 31u + row) * GOLDEN_RATIO_U32;
    hash ^= hash >> 15;
    hash *= 0x2C1B3C6Du;
    hash ^= hash >> 12;
    uint32_t coarse_speed = speed >> 6;
    uint32_t tie_breaker  = hash & 0xFFFFu;
    return (coarse_speed << 16) | tie_breaker;
}

static inline uint32_t impact_rank(const drop_impact_t *impact)
{
    return loudness_rank(impact->speed, impact->tick, impact->row);
}

static inline uint32_t jackpot_rank(const drop_jackpot_hit_t *hit)
{
    return loudness_rank(hit->speed, hit->tick, 0);
}

static uint16_t find_softest_impact(const drop_recording_t *recording)
{
    uint16_t softest = 0;
    for (uint16_t i = 1; i < recording->impact_count; i++) {
        if (impact_rank(&recording->impacts[i]) < impact_rank(&recording->impacts[softest]))
            softest = i;
    }
    return softest;
}

static uint16_t find_softest_jackpot(const drop_recording_t *recording)
{
    uint16_t softest = 0;
    for (uint16_t i = 1; i < recording->jackpot_count; i++) {
        if (jackpot_rank(&recording->jackpots[i]) < jackpot_rank(&recording->jackpots[softest]))
            softest = i;
    }
    return softest;
}

static void record_impact(drop_recording_t *recording, drop_impact_t impact)
{
    if (recording->impact_count < SEQ_DROP_MAX_IMPACTS_PER_LOOP) {
        recording->impacts[recording->impact_count++] = impact;
        if (recording->impact_count < SEQ_DROP_MAX_IMPACTS_PER_LOOP) return;
    } else {
        drop_impact_t *softest = &recording->impacts[recording->softest_impact_when_full];
        if (impact_rank(&impact) <= impact_rank(softest)) return;
        *softest = impact;
    }
    recording->softest_impact_when_full = find_softest_impact(recording);
}

static void record_jackpot(drop_recording_t *recording, drop_jackpot_hit_t hit)
{
    if (recording->jackpot_count < SEQ_DROP_MAX_JACKPOTS_PER_LOOP) {
        recording->jackpots[recording->jackpot_count++] = hit;
        if (recording->jackpot_count < SEQ_DROP_MAX_JACKPOTS_PER_LOOP) return;
    } else {
        drop_jackpot_hit_t *softest = &recording->jackpots[recording->softest_jackpot_when_full];
        if (jackpot_rank(&hit) <= jackpot_rank(softest)) return;
        *softest = hit;
    }
    recording->softest_jackpot_when_full = find_softest_jackpot(recording);
}

static void sort_impacts_by_tick(drop_recording_t *recording)
{
    drop_impact_t *impacts = recording->impacts;
    for (uint16_t i = 1; i < recording->impact_count; i++) {
        drop_impact_t inserted = impacts[i];
        uint16_t slot = i;
        for (; slot > 0 && impacts[slot - 1].tick > inserted.tick; slot--)
            impacts[slot] = impacts[slot - 1];
        impacts[slot] = inserted;
    }
}

static void sort_jackpots_by_tick(drop_recording_t *recording)
{
    drop_jackpot_hit_t *jackpots = recording->jackpots;
    for (uint16_t i = 1; i < recording->jackpot_count; i++) {
        drop_jackpot_hit_t inserted = jackpots[i];
        uint16_t slot = i;
        for (; slot > 0 && jackpots[slot - 1].tick > inserted.tick; slot--)
            jackpots[slot] = jackpots[slot - 1];
        jackpots[slot] = inserted;
    }
}

static inline uint16_t saturate_u16(uint32_t value)
{
    return SEQ_CLAMP_U16(value, 0, UINT16_MAX);
}

static void simulate_ball(drop_recording_t *recording, uint32_t ball_index, uint32_t loop_ticks)
{
    uint32_t spawn_tick = ball_index * spawn_interval_ticks();
    drop_ball_t ball = ball_spawn(ball_index);

    drop_impact_t last_impact = { 0 };
    uint32_t last_impact_tick = 0;
    bool     has_impact       = false;
    while (ball.alive) {
        uint32_t tick         = spawn_tick + ball.age_ticks;
        uint16_t wrapped_tick = (uint16_t)(tick % loop_ticks);
        drop_ball_events_t events = ball_step(&ball, loop_ticks);
        if (events.impact) {
            if (has_impact) {
                last_impact.air_ticks = saturate_u16(tick - last_impact_tick);
                record_impact(recording, last_impact);
            }
            last_impact = (drop_impact_t){
                .tick    = wrapped_tick,
                .speed   = saturate_u16((uint32_t)events.impact_speed),
                .row     = s_field.segments[events.impact_segment].row,
                .segment = events.impact_segment,
            };
            last_impact_tick = tick;
            has_impact       = true;
        }
        if (events.entered_jackpot) {
            record_jackpot(recording, (drop_jackpot_hit_t){
                .tick  = wrapped_tick,
                .speed = saturate_u16((uint32_t)events.jackpot_speed),
            });
        }
    }
    if (has_impact) {
        uint32_t end_tick = spawn_tick + ball.age_ticks;
        last_impact.air_ticks = saturate_u16(end_tick - last_impact_tick);
        record_impact(recording, last_impact);
    }
}

static void simulate_loop(drop_recording_t *recording)
{
    uint32_t loop_ticks = drop_loop_ticks();
    uint32_t interval   = spawn_interval_ticks();
    memset(recording, 0, sizeof(*recording));
    field_prepare();
    for (uint32_t ball_index = 0; ball_index * interval < loop_ticks; ball_index++)
        simulate_ball(recording, ball_index, loop_ticks);
    sort_impacts_by_tick(recording);
    sort_jackpots_by_tick(recording);
}

static struct {
    drop_ball_t balls[DROP_VIEW_BALLS_MAX];
    uint32_t    next_tick;
    uint32_t    generation;
} s_view;

static void view_spawn_ball(uint32_t ball_index)
{
    for (uint8_t i = 0; i < DROP_VIEW_BALLS_MAX; i++) {
        if (s_view.balls[i].alive) continue;
        s_view.balls[i] = ball_spawn(ball_index);
        return;
    }
}

static void view_step(uint32_t loop_ticks)
{
    uint32_t interval = spawn_interval_ticks();
    if (s_view.next_tick % interval == 0) view_spawn_ball(s_view.next_tick / interval);
    for (uint8_t i = 0; i < DROP_VIEW_BALLS_MAX; i++) {
        if (s_view.balls[i].alive) (void)ball_step(&s_view.balls[i], loop_ticks);
    }
    s_view.next_tick = (s_view.next_tick + 1u) % loop_ticks;
}

static void view_simulate_previous_pass(uint32_t loop_ticks)
{
    for (uint32_t tick = 0; tick < loop_ticks; tick++) view_step(loop_ticks);
}

static void view_restart(uint32_t loop_ticks)
{
    memset(&s_view, 0, sizeof(s_view));
    s_view.generation = s_wanted_view_generation;
    field_prepare();
    view_simulate_previous_pass(loop_ticks);
}

static void view_advance_to(uint32_t loop_tick, uint32_t loop_ticks)
{
    uint32_t shown_tick  = (s_view.next_tick + loop_ticks - 1u) % loop_ticks;
    uint32_t ticks_ahead = (loop_tick + loop_ticks - shown_tick) % loop_ticks;
    for (; ticks_ahead > 0; ticks_ahead--) view_step(loop_ticks);
}

uint8_t drop_view_balls(uint32_t loop_tick, drop_ball_pos_t out[DROP_VIEW_BALLS_MAX])
{
    uint32_t loop_ticks = drop_loop_ticks();
    if (loop_tick >= loop_ticks) loop_tick = loop_ticks - 1;
    if (s_view.generation != s_wanted_view_generation) view_restart(loop_ticks);
    view_advance_to(loop_tick, loop_ticks);

    uint8_t visible_count = 0;
    for (uint8_t i = 0; i < DROP_VIEW_BALLS_MAX; i++) {
        const drop_ball_t *ball = &s_view.balls[i];
        bool above_field = ball->position.y < 0;
        if (!ball->alive || above_field) continue;
        out[visible_count++] = (drop_ball_pos_t){
            .x = (uint8_t)q12_floor(ball->position.x),
            .y = (uint8_t)q12_floor(ball->position.y),
        };
    }
    return visible_count;
}

uint16_t drop_scheduled_impact_count(void)  { return s_scheduled_impacts; }
uint16_t drop_scheduled_jackpot_count(void) { return s_scheduled_jackpots; }

static uint8_t pitch_class_near(uint8_t note, uint8_t pitch_class)
{
    int32_t octave_start = (int32_t)note - note % SEMITONES_PER_OCTAVE;
    int32_t candidate    = octave_start + pitch_class;
    if (candidate > (int32_t)note + SEMITONES_PER_OCTAVE / 2) candidate -= SEMITONES_PER_OCTAVE;
    return SEQ_CLAMP_U8(candidate, 0, MIDI_NOTE_MAX);
}

static void drop_active_scale(uint8_t *root_note, uint8_t *scale_index)
{
    *root_note   = s_drop.root_note;
    *scale_index = s_drop.scale_index;
    if (s_drop.quant_mode == ARP_QUANT_OWN) return;

    uint8_t chord_pitch_class;
    if (s_drop.quant_mode == ARP_QUANT_CHORD &&
        sequencer_core_progression_applied_scale(&chord_pitch_class, scale_index)) {
        *root_note = pitch_class_near(s_drop.root_note, chord_pitch_class);
        return;
    }

    if (!sequencer_core_get_quantizer_enabled()) {
        *scale_index = SCALE_INDEX_CHROMATIC;
        return;
    }
    uint8_t global_root = sequencer_core_get_quantizer_root_note();
    *root_note   = pitch_class_near(s_drop.root_note, global_root % SEMITONES_PER_OCTAVE);
    *scale_index = sequencer_core_get_quantizer_scale();
}

static uint8_t drop_row_note(uint8_t row)
{
    uint8_t root_note, scale_index;
    drop_active_scale(&root_note, &scale_index);
    const quantizer_scale_t *scale = quantizer_get_scale(scale_index);

    uint8_t  degrees_per_octave = (scale && scale->size) ? scale->size : SEMITONES_PER_OCTAVE;
    uint32_t rows_above_bottom  = DROP_ROWS - 1u - row;
    uint32_t degree             = rows_above_bottom * s_drop.degrees_per_row;
    uint32_t octave             = degree / degrees_per_octave;
    uint32_t degree_in_octave   = degree % degrees_per_octave;
    uint32_t interval           = scale ? scale->intervals[degree_in_octave] : degree_in_octave;
    return sequencer_core_clamp_melodic_note(
        (int32_t)(root_note + octave * SEMITONES_PER_OCTAVE + interval));
}

void drop_core_cancel_schedule(void)
{
    sequencer_core_drop_clear_note(tag_base_of(DROP_VOICE_MAIN));
    sequencer_core_drop_clear_note(tag_base_of(DROP_VOICE_SUB));
    s_scheduled_impacts  = 0;
    s_scheduled_jackpots = 0;
}

static void drop_kill_voices(uint8_t synth)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth    = synth;
    e->velocity = 0.0f;
    amy_helpers_event_send(e);
}

static void drop_unschedule_and_silence(void)
{
    drop_core_cancel_schedule();
    drop_kill_voices(DROP_SYNTH);
    drop_kill_voices(DROP_SUB_SYNTH);
}

static float velocity_of_speed(uint16_t speed, float amp_trim)
{
    float fraction_of_full = (float)speed / (float)FULL_FALL_SPEED;
    if (fraction_of_full > 1.0f) fraction_of_full = 1.0f;
    float velocity = fraction_of_full * FULL_SPEED_VELOCITY * amp_trim;
    return (velocity > 1.0f) ? 1.0f : velocity;
}

static const drop_seg_t *impact_segment_or_null(const drop_impact_t *impact)
{
    bool removed_since_recording = impact->segment >= s_drop.seg_count;
    return removed_since_recording ? NULL : &s_drop.segs[impact->segment];
}

static uint8_t impact_note(const drop_impact_t *impact)
{
    const drop_seg_t *seg = impact_segment_or_null(impact);
    int32_t semitones = seg ? seg->pitch_ofs : 0;
    return sequencer_core_clamp_melodic_note((int32_t)drop_row_note(impact->row) + semitones);
}

static float impact_velocity(const drop_impact_t *impact)
{
    const drop_seg_t *seg = impact_segment_or_null(impact);
    int32_t percent_louder = seg ? seg->vel_adj_pct : 0;
    float velocity = velocity_of_speed(impact->speed, s_drop.voice[DROP_VOICE_MAIN].vp.amp_trim);
    return SEQ_CLAMP_F32(velocity + (float)percent_louder * 0.01f, 0.0f, 1.0f);
}

static float jackpot_velocity(const drop_jackpot_hit_t *hit)
{
    return velocity_of_speed(hit->speed, s_drop.voice[DROP_VOICE_SUB].vp.amp_trim);
}

static bool repeats_note_on_same_tick(const drop_recording_t *recording, const uint8_t *notes,
                                      uint16_t index)
{
    const drop_impact_t *impacts = recording->impacts;
    for (uint16_t i = index; i > 0 && impacts[i - 1].tick == impacts[index].tick; i--) {
        if (notes[i - 1] == notes[index]) return true;
    }
    return false;
}

static uint32_t ticks_to_same_pitch_retrigger(const drop_recording_t *recording,
                                              const uint8_t *notes, uint16_t index,
                                              uint32_t loop_ticks)
{
    uint32_t tick           = recording->impacts[index].tick;
    uint32_t retrigger_tick = tick + loop_ticks;
    for (uint16_t i = 0; i < recording->impact_count; i++) {
        if (i == index || notes[i] != notes[index]) continue;
        uint32_t other_tick = recording->impacts[i].tick;
        if (other_tick <= tick) other_tick += loop_ticks;
        if (other_tick < retrigger_tick) retrigger_tick = other_tick;
    }
    return retrigger_tick - tick;
}

static uint32_t gate_released_before_same_pitch_retrigger(uint32_t gate_ticks,
                                                          uint32_t ticks_to_retrigger)
{
    if (gate_ticks >= ticks_to_retrigger) gate_ticks = ticks_to_retrigger - 1u;
    return (gate_ticks < 1u) ? 1u : gate_ticks;
}

static void schedule_impacts(const drop_recording_t *recording)
{
    uint32_t loop_ticks = drop_loop_ticks();
    uint32_t tag_base   = tag_base_of(DROP_VOICE_MAIN);
    uint8_t  gate_pct   = s_drop.voice[DROP_VOICE_MAIN].gate_pct;

    uint8_t notes[SEQ_DROP_MAX_IMPACTS_PER_LOOP];
    for (uint16_t i = 0; i < recording->impact_count; i++)
        notes[i] = impact_note(&recording->impacts[i]);

    for (uint16_t i = 0; i < recording->impact_count; i++) {
        if (repeats_note_on_same_tick(recording, notes, i)) continue;
        const drop_impact_t *impact = &recording->impacts[i];
        uint32_t full_gate  = ((uint32_t)impact->air_ticks * gate_pct) / 100u;
        uint32_t gate_ticks = gate_released_before_same_pitch_retrigger(
            full_gate, ticks_to_same_pitch_retrigger(recording, notes, i, loop_ticks));
        sequencer_core_drop_emit_note(DROP_SYNTH, tag_base, notes[i], impact_velocity(impact),
                                      SEQ_LOOP_POS_OF_STEP_0 + impact->tick,
                                      gate_ticks, loop_ticks);
    }
    s_scheduled_impacts = recording->impact_count;
}

static void schedule_jackpots(const drop_recording_t *recording)
{
    uint32_t loop_ticks = drop_loop_ticks();
    uint32_t tag_base   = tag_base_of(DROP_VOICE_SUB);
    uint32_t full_gate  = (spawn_interval_ticks() * s_drop.voice[DROP_VOICE_SUB].gate_pct) / 100u;
    uint8_t  note       = sequencer_core_clamp_melodic_note((int32_t)s_drop.sub_root_note);

    const drop_jackpot_hit_t *hits = recording->jackpots;
    for (uint16_t i = 0; i < recording->jackpot_count; i++) {
        bool     is_last            = i + 1u == recording->jackpot_count;
        uint32_t retrigger_tick     = is_last ? loop_ticks + hits[0].tick : hits[i + 1].tick;
        uint32_t ticks_to_retrigger = retrigger_tick - hits[i].tick;
        bool     replaced_by_next   = ticks_to_retrigger == 0;
        if (replaced_by_next) continue;
        uint32_t gate_ticks =
            gate_released_before_same_pitch_retrigger(full_gate, ticks_to_retrigger);
        sequencer_core_drop_emit_note(DROP_SUB_SYNTH, tag_base, note, jackpot_velocity(&hits[i]),
                                      SEQ_LOOP_POS_OF_STEP_0 + hits[i].tick,
                                      gate_ticks, loop_ticks);
    }
    s_scheduled_jackpots = recording->jackpot_count;
}

static bool voice_is_audible(drop_voice_id_t which)
{
    return !s_drop.voice[which].muted && !s_drop.voice[which].solo_muted;
}

static void drop_reschedule_now(void)
{
    drop_unschedule_and_silence();
    if (!s_drop.enabled || !sequencer_core_get_playing()) return;

    bool field_is_empty = s_drop.seg_count == 0 && drop_jackpot_count() == 0;
    bool main_audible   = voice_is_audible(DROP_VOICE_MAIN);
    bool sub_audible    = voice_is_audible(DROP_VOICE_SUB);
    if (field_is_empty || (!main_audible && !sub_audible)) return;

    simulate_loop(&s_recording);
    if (main_audible) schedule_impacts(&s_recording);
    if (sub_audible)  schedule_jackpots(&s_recording);
}

void drop_core_service(void)
{
    if (!s_reschedule_requested) return;
    s_reschedule_requested = false;
    drop_reschedule_now();
}

static unsigned dump_settings(void)
{
    const drop_voice_t *main_voice = &s_drop.voice[DROP_VOICE_MAIN];
    const drop_voice_t *sub_voice  = &s_drop.voice[DROP_VOICE_SUB];
    printf("DROP en=%u mute=%u/%u rate=%u bars=%u oct=%u bounce=%u gate=%u/%u seed=%08X%s root=%u"
           " sub=%u q=%u patch=%u/%u segs=%u jpcells=%u loop=%u\n",
           (unsigned)s_drop.enabled, (unsigned)main_voice->muted, (unsigned)sub_voice->muted,
           (unsigned)s_drop.rate, (unsigned)s_drop.loop_bars, (unsigned)s_drop.degrees_per_row,
           (unsigned)s_drop.bounce_q8, (unsigned)main_voice->gate_pct,
           (unsigned)sub_voice->gate_pct, (unsigned)s_drop.seed, s_drop.seed_frozen ? "*" : "",
           (unsigned)s_drop.root_note, (unsigned)s_drop.sub_root_note,
           (unsigned)s_drop.quant_mode, (unsigned)main_voice->patch, (unsigned)sub_voice->patch,
           (unsigned)s_drop.seg_count, (unsigned)drop_jackpot_count(),
           (unsigned)drop_loop_ticks());
    return 1;
}

static unsigned dump_field(void)
{
    unsigned lines = 0;
    for (uint8_t row = 0; row < DROP_ROWS; row++) {
        for (uint8_t col = 0; col < DROP_COLS; col++) {
            if (!drop_jackpot_at(col, row)) continue;
            printf("  JPC c=%u r=%u\n", col, row);
            lines++;
        }
    }
    for (uint8_t i = 0; i < s_drop.seg_count; i++, lines++) {
        const drop_seg_t *seg = &s_drop.segs[i];
        printf("  SEG%u c=%u r=%u a=%u t=%u ratio=%u pofs=%d vadj=%d\n", i, seg->col, seg->row,
               seg->angle_index, seg->type, seg->split_left_percent, (int)seg->pitch_ofs,
               (int)seg->vel_adj_pct);
    }
    return lines;
}

static unsigned dump_schedule(void)
{
    for (uint16_t i = 0; i < s_scheduled_impacts; i++) {
        const drop_impact_t *impact = &s_recording.impacts[i];
        printf("  IMP%u tick=%u row=%u note=%u vel=%.2f air=%u\n", i, impact->tick, impact->row,
               (unsigned)impact_note(impact), (double)impact_velocity(impact),
               (unsigned)impact->air_ticks);
    }
    for (uint16_t i = 0; i < s_scheduled_jackpots; i++) {
        const drop_jackpot_hit_t *hit = &s_recording.jackpots[i];
        printf("  JP%u tick=%u vel=%.2f\n", i, hit->tick, (double)jackpot_velocity(hit));
    }
    return (unsigned)s_scheduled_impacts + s_scheduled_jackpots;
}

unsigned drop_core_dump(void)
{
    unsigned lines = dump_settings();
    lines += dump_field();
    lines += dump_schedule();
    return lines;
}

static bool drop_unison_stereo(drop_voice_id_t which)
{
    voice_unison_t unison;
    drop_get_unison(which, &unison);
    return unison.stereo != 0u;
}

static uint8_t drop_effective_unison_copies(drop_voice_id_t which)
{
    const drop_voice_t *voice = &s_drop.voice[which];
    return sequencer_core_unison_copies_for(voice->patch,
                                            voice->unison.bypass ? 1u : voice->unison.count,
                                            polyphony_of(which), drop_unison_stereo(which));
}

static voice_unison_t drop_effective_unison(drop_voice_id_t which)
{
    voice_unison_t unison;
    drop_get_unison(which, &unison);
    unison.count = drop_effective_unison_copies(which);
    return unison;
}

static bool drop_voice_layout(drop_voice_id_t which, seq_voice_layout_t *out)
{
    return sequencer_core_voice_layout(s_drop.voice[which].patch,
                                       drop_effective_unison_copies(which),
                                       drop_unison_stereo(which), out);
}

static void drop_push_eg0(drop_voice_id_t which, const seq_env_t *env)
{
    sequencer_core_push_eg0_osc(synth_of(which),
                                sequencer_core_patch_voice_osc_or_all(s_drop.voice[which].patch),
                                env);
}

static void drop_push_eg1(drop_voice_id_t which, const seq_env_t *env)
{
    sequencer_core_push_eg1(synth_of(which), VOICE_BASE_OSC, env);
}

static void drop_push_dist(drop_voice_id_t which, const seq_dist_t *dist)
{
    uint8_t synth = synth_of(which);
    seq_voice_layout_t layout;
    uint8_t unison_osc_mask = drop_voice_layout(which, &layout) ? layout.unison_head_osc_mask : 0u;
    if (!unison_osc_mask) {
        voice_apply_dist_base_osc(synth, dist);
        return;
    }
    for (uint8_t osc = 0; (uint8_t)(unison_osc_mask >> osc) != 0u; osc++)
        if (unison_osc_mask & (uint8_t)(1u << osc))
            voice_apply_dist_osc(synth, osc, dist);
}

static void drop_push_filter_stage(drop_voice_id_t which, const seq_filter_t *filter)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth = synth_of(which);
    if (filter->enabled) {
        e->filter_type = filter->filter_type;
        e->filter_freq_coefs[COEF_CONST] = sequencer_core_filter_hz_at_zero_note(filter);
        e->resonance = filter->resonance;
    } else {
        e->filter_type = FILTER_NONE;
    }
    if (s_drop.voice[which].patch == SEQ_PATCH_KS) {
        bool feedback_authored = filter->ks_feedback > 0.0f;
        if (feedback_authored)
            e->feedback = SEQ_CLAMP_F32(filter->ks_feedback, 0.0f, 1.0f);
        e->duty_coefs[COEF_CONST] = KS_PLUCK_DUTY_CENTER + filter->ks_pluck_duty_offset;
    }
    amy_helpers_event_send(e);
}

static void drop_push_filter_eg_routing(drop_voice_id_t which, const seq_filter_t *filter)
{
    const drop_voice_t *voice = &s_drop.voice[which];
    uint8_t synth = synth_of(which);
    sequencer_core_push_eg_depths(synth, sequencer_core_patch_voice_osc_or_all(voice->patch), filter,
                                  voice->vp.filter_authored);
    if (sequencer_core_is_wavetable_patch(voice->patch)) {
        seq_voice_layout_t layout;
        uint8_t scan_osc_mask = drop_voice_layout(which, &layout) ? layout.audible_osc_mask
                                                                  : VOICE_BASE_OSC_MASK;
        sequencer_core_push_eg_scan(synth, scan_osc_mask, filter, voice->vp.filter_authored);
    }
    if (seq_filter_routes_eg1(filter)) drop_push_eg1(which, &voice->vp.eg1);
}

static void drop_push_filter(drop_voice_id_t which, const seq_filter_t *filter)
{
    drop_push_filter_stage(which, filter);
    drop_push_filter_eg_routing(which, filter);
}

#if CONFIG_SEQ_LFO_SHARED
static uint8_t s_lfo1_bank_ref[DROP_VOICE_COUNT] = { LFO_BANK_NONE, LFO_BANK_NONE };
static uint8_t s_lfo2_bank_ref[DROP_VOICE_COUNT] = { LFO_BANK_NONE, LFO_BANK_NONE };

static bool drop_lfo_target_map(drop_voice_id_t which, lfo_target_map_t *out)
{
    seq_voice_layout_t layout;
    if (drop_voice_layout(which, &layout)) {
        *out = (lfo_target_map_t){
            .filter_amp_pan_dist_osc_mask = layout.filter_amp_osc_mask,
            .pitch_osc_mask = layout.audible_osc_mask,
            .scan_osc_mask  = layout.audible_osc_mask,
        };
        return true;
    }
    return lfo_targets_of_patch(s_drop.voice[which].patch, out);
}

static void drop_connect_shared_lfo(drop_voice_id_t which, uint8_t mod_slot,
                                    const seq_lfo_t *lfo_or_null, uint8_t *bank_ref)
{
    lfo_target_map_t map;
    if (drop_lfo_target_map(which, &map))
        (void)lfo_bank_bind(synth_of(which), mod_slot, &map, lfo_or_null,
                            sequencer_core_get_bpm(), bank_ref);
    else
        lfo_bank_release_keep_wiring(bank_ref);
}

static void drop_connect_lfo1(drop_voice_id_t which, const seq_lfo_t *lfo_or_null)
{
    drop_connect_shared_lfo(which, VOICE_LFO_SLOT_LFO1, lfo_or_null, &s_lfo1_bank_ref[which]);
}

static void drop_connect_lfo2(drop_voice_id_t which, const seq_lfo_t *lfo_or_null)
{
    drop_connect_shared_lfo(which, VOICE_LFO_SLOT_LFO2, lfo_or_null, &s_lfo2_bank_ref[which]);
}

static void drop_release_lfo2_keep_patch_wiring(drop_voice_id_t which)
{
    lfo_bank_release_keep_wiring(&s_lfo2_bank_ref[which]);
}

bool drop_lfo1_on_shared_synth(drop_voice_id_t which)
{
    return voice_exists(which) && s_lfo1_bank_ref[which] != LFO_BANK_NONE;
}

bool drop_lfo2_on_shared_synth(drop_voice_id_t which)
{
    return voice_exists(which) && s_lfo2_bank_ref[which] != LFO_BANK_NONE;
}

#else

static void drop_connect_lfo1(drop_voice_id_t which, const seq_lfo_t *lfo_or_null)
{
    (void)which;
    (void)lfo_or_null;
}

static void drop_connect_lfo2(drop_voice_id_t which, const seq_lfo_t *lfo_or_null)
{
    (void)which;
    (void)lfo_or_null;
}

static void drop_release_lfo2_keep_patch_wiring(drop_voice_id_t which) { (void)which; }

bool drop_lfo1_on_shared_synth(drop_voice_id_t which) { (void)which; return false; }
bool drop_lfo2_on_shared_synth(drop_voice_id_t which) { (void)which; return false; }
#endif

static void drop_disconnect_lfo1(drop_voice_id_t which) { drop_connect_lfo1(which, NULL); }
static void drop_disconnect_lfo2(drop_voice_id_t which) { drop_connect_lfo2(which, NULL); }

static void drop_apply_stored_lfo1(drop_voice_id_t which)
{
    const voice_params_t *vp = &s_drop.voice[which].vp;
    bool lfo_on = vp->lfo_authored && vp->lfo.enabled;
    if (lfo_on) drop_connect_lfo1(which, &vp->lfo);
    else        drop_disconnect_lfo1(which);
}

static void drop_apply_stored_lfo2(drop_voice_id_t which)
{
    const voice_params_t *vp = &s_drop.voice[which].vp;
    if (vp->lfo2_authored) drop_connect_lfo2(which, &vp->lfo2);
    else                   drop_release_lfo2_keep_patch_wiring(which);
}

static void drop_push_portamento(drop_voice_id_t which)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth         = synth_of(which);
    e->portamento_ms = s_drop.voice[which].portamento_ms;
    amy_helpers_event_send(e);
}

static void drop_configure_synth(drop_voice_id_t which)
{
    const drop_voice_t *voice = &s_drop.voice[which];
    voice_unison_t unison = drop_effective_unison(which);
    sequencer_core_drop_configure(synth_of(which), voice->patch, polyphony_of(which),
                                  voice->vp.filter_authored, voice->vp.filter.ks_feedback,
                                  voice->vp.filter.ks_pluck_duty_offset,
                                  (unison.count > 1u) ? &unison : NULL);
}

static void drop_push_params_lost_in_configure(drop_voice_id_t which)
{
    const drop_voice_t   *voice = &s_drop.voice[which];
    const voice_params_t *vp    = &voice->vp;
    bool patch_has_own_envelope = !sequencer_core_is_wave_patch(voice->patch);
    if (!patch_has_own_envelope || vp->eg0_authored) drop_push_eg0(which, &vp->eg0);
    drop_apply_stored_lfo1(which);
    drop_apply_stored_lfo2(which);
    if (vp->filter_authored) drop_push_filter(which, &vp->filter);
    if (vp->eg1_authored)   drop_push_eg1(which, &vp->eg1);
    drop_reapply_dist(which);
    drop_push_portamento(which);
}

static void drop_rebuild_synth(drop_voice_id_t which)
{
    /* First: a scheduled note that fires while the voices are rebuilt rings forever. */
    drop_unschedule_and_silence();
    drop_configure_synth(which);
    drop_push_params_lost_in_configure(which);
    drop_core_request_reschedule();
}

static void drop_voice_file_defaults(drop_voice_params_t *voice, uint16_t patch)
{
    memset(voice, 0, sizeof(*voice));
    voice->patch         = patch;
    voice->gate_pct      = DROP_GATE_PCT_DEFAULT;
    voice->unison.count  = VOICE_UNISON_COUNT_UNSET;
    voice->unison.stereo = 1u;
    voice->unison.shift  = VOICE_UNISON_SHIFT_CENTER;

    voice_params_t *vp = &voice->vp;
    voice_params_init_defaults(vp);

    vp->eg0.attack_ms   = 4;
    vp->eg0.decay_ms    = 250;
    vp->eg0.sustain_pct = 30;
    vp->eg0.release_ms  = 200;

    vp->eg1.attack_ms   = 15;
    vp->eg1.decay_ms    = 400;
    vp->eg1.sustain_pct = 20;
    vp->eg1.release_ms  = 300;

    vp->filter.cutoff_hz = 800.0f;
    vp->filter.resonance = 1.0f;

    vp->lfo.wave    = LFO_WAVE_SINE;
    vp->lfo.rate    = NOTE_DIV_1_1;
    vp->lfo.depth   = 50;
    vp->lfo.targets = LFO_TARGET_BIT(LFO_TARGET_FILTER);
}

void drop_params_file_defaults(drop_params_t *file_defaults)
{
    memset(file_defaults, 0, sizeof(*file_defaults));
    file_defaults->enabled          = false;
    file_defaults->rate             = NOTE_DIV_1_4;
    file_defaults->loop_bars        = 2;
    file_defaults->degrees_per_row  = 1;
    file_defaults->seed             = 0x1D0B5EEDu;
    file_defaults->scale_index      = SCALE_INDEX_CHROMATIC;
    file_defaults->root_note        = MIDI_NOTE_C3;
    file_defaults->sub_root_note    = MIDI_NOTE_C2;
    file_defaults->quant_mode       = ARP_QUANT_CHORD;
    file_defaults->bounce_q8        = DROP_BOUNCE_DEFAULT_Q8;
    file_defaults->impact_polyphony = SEQ_DROP_VOICES;

    const drop_seg_t floor_under_spawner = {
        .col = DROP_SPAWN_COL,
        .row = DROP_ROWS - 1,
        .angle_index = 0,
        .type = DROP_SEG_PLAIN,
        .split_left_percent = 50,
    };
    file_defaults->segs[0]   = floor_under_spawner;
    file_defaults->seg_count = 1;
    const uint8_t row_halfway_to_floor = 3;
    jackpot_map_write(file_defaults->jackpot, DROP_SPAWN_COL, row_halfway_to_floor, true);

    drop_voice_file_defaults(&file_defaults->voice[DROP_VOICE_MAIN], SEQ_PATCH_PULSE);
    drop_voice_file_defaults(&file_defaults->voice[DROP_VOICE_SUB], SEQ_PATCH_SINE);
}

static void drop_state_from_params(const drop_params_t *p)
{
    memset(&s_drop, 0, sizeof(s_drop));
    s_drop.enabled         = p->enabled;
    s_drop.rate            = p->rate;
    s_drop.loop_bars       = p->loop_bars;
    s_drop.degrees_per_row = p->degrees_per_row;
    s_drop.bounce_q8       = p->bounce_q8;
    s_drop.seed            = p->seed;
    s_drop.seed_frozen     = p->seed_frozen;
    s_drop.scale_index     = p->scale_index;
    s_drop.root_note       = p->root_note;
    s_drop.sub_root_note   = p->sub_root_note;
    s_drop.quant_mode      = (arp_quant_mode_t)p->quant_mode;
    s_drop.seg_count       = p->seg_count;
    memcpy(s_drop.segs, p->segs, sizeof(s_drop.segs));
    memcpy(s_drop.jackpot_map, p->jackpot, sizeof(s_drop.jackpot_map));
    s_impact_polyphony = p->impact_polyphony;

    for (uint8_t which = 0; which < DROP_VOICE_COUNT; which++) {
        const drop_voice_params_t *from = &p->voice[which];
        drop_voice_t *voice = &s_drop.voice[which];
        voice->patch         = from->patch;
        voice->vp            = from->vp;
        voice->portamento_ms = from->portamento_ms;
        voice->unison        = from->unison;
        voice->gate_pct      = from->gate_pct;
        voice->muted         = from->muted;
    }
}

static void drop_override_from_kconfig_at_boot(drop_params_t *boot)
{
    boot->enabled       = CONFIG_SEQ_DROP_DEFAULT_ENABLED;
    boot->root_note     = CONFIG_SEQ_DROP_DEFAULT_ROOT_NOTE;
    boot->sub_root_note = (boot->root_note >= SEMITONES_PER_OCTAVE)
                        ? boot->root_note - SEMITONES_PER_OCTAVE : boot->root_note;
    boot->voice[DROP_VOICE_MAIN].patch = CONFIG_SEQ_DROP_DEFAULT_PATCH;
    boot->voice[DROP_VOICE_SUB].patch  = CONFIG_SEQ_DROP_SUB_DEFAULT_PATCH;
}

void drop_core_init(void)
{
    drop_params_t boot;
    drop_params_file_defaults(&boot);
    drop_override_from_kconfig_at_boot(&boot);
    drop_state_from_params(&boot);

    DIAG_HEAP_CHECK("drop_init: before configure");
    drop_rebuild_synth(DROP_VOICE_MAIN);
    drop_rebuild_synth(DROP_VOICE_SUB);
    DIAG_HEAP_CHECK("drop_init: after configure");
    drop_mark_loop_and_view_dirty();
    ESP_LOGI(TAG, "drop_core initialized (synths %u, %u)", DROP_SYNTH, DROP_SUB_SYNTH);
}

void drop_set_enabled(bool enabled)
{
    if (s_drop.enabled == enabled) return;
    s_drop.enabled = enabled;
    drop_mark_loop_and_view_dirty();
    ESP_LOGI(TAG, "drop %s", enabled ? "enabled" : "disabled");
}
bool drop_get_enabled(void) { return s_drop.enabled; }

void drop_set_muted(drop_voice_id_t which, bool muted)
{
    if (!voice_exists(which) || s_drop.voice[which].muted == muted) return;
    s_drop.voice[which].muted = muted;
    if (muted) drop_reschedule_now();
    else       drop_mark_loop_and_view_dirty();
}
bool drop_get_muted(drop_voice_id_t which)
{
    return voice_exists(which) && s_drop.voice[which].muted;
}

void drop_set_solo_muted(drop_voice_id_t which, bool muted)
{
    if (!voice_exists(which) || s_drop.voice[which].solo_muted == muted) return;
    s_drop.voice[which].solo_muted = muted;
    drop_reschedule_now();
}

void drop_set_rate(note_div_t rate)
{
    if (rate >= NOTE_DIV_STD_COUNT) return;
    if (s_drop.rate == rate) return;
    s_drop.rate = rate;
    drop_mark_loop_and_view_dirty();
}
note_div_t drop_get_rate(void) { return s_drop.rate; }

void drop_set_loop_bars(uint8_t bars)
{
    bars = SEQ_CLAMP_U8(bars, 1, DROP_LOOP_BARS_MAX);
    if (s_drop.loop_bars == bars) return;
    s_drop.loop_bars = bars;
    drop_mark_loop_and_view_dirty();
}
uint8_t drop_get_loop_bars(void) { return s_drop.loop_bars; }

void drop_set_degrees_per_row(uint8_t degrees_per_row)
{
    degrees_per_row = SEQ_CLAMP_U8(degrees_per_row, 1, DROP_DEGREES_PER_ROW_MAX);
    if (s_drop.degrees_per_row == degrees_per_row) return;
    s_drop.degrees_per_row = degrees_per_row;
    drop_mark_loop_and_view_dirty();
}
uint8_t drop_get_degrees_per_row(void) { return s_drop.degrees_per_row; }

void drop_set_bounce_q8(uint8_t restitution_q8)
{
    restitution_q8 = SEQ_CLAMP_U8(restitution_q8, DROP_BOUNCE_MIN_Q8, DROP_BOUNCE_MAX_Q8);
    if (s_drop.bounce_q8 == restitution_q8) return;
    s_drop.bounce_q8 = restitution_q8;
    drop_mark_loop_and_view_dirty();
}
uint8_t drop_get_bounce_q8(void) { return s_drop.bounce_q8; }

void drop_set_gate_pct(drop_voice_id_t which, uint8_t gate_pct)
{
    if (!voice_exists(which)) return;
    gate_pct = SEQ_CLAMP_U8(gate_pct, DROP_GATE_PCT_MIN, DROP_GATE_PCT_MAX);
    if (s_drop.voice[which].gate_pct == gate_pct) return;
    s_drop.voice[which].gate_pct = gate_pct;
    drop_mark_loop_and_view_dirty();
}
uint8_t drop_get_gate_pct(drop_voice_id_t which)
{
    return voice_exists(which) ? s_drop.voice[which].gate_pct : DROP_GATE_PCT_DEFAULT;
}

void drop_set_seed(uint32_t seed)
{
    if (s_drop.seed == seed) return;
    s_drop.seed = seed;
    drop_mark_loop_and_view_dirty();
}
uint32_t drop_get_seed(void) { return s_drop.seed; }

void drop_reroll_seed(void)
{
    if (s_drop.seed_frozen) return;
    uint32_t seed = xorshift32(s_drop.seed ? s_drop.seed : GOLDEN_RATIO_U32);
    seed += (uint32_t)sequencer_ticks() * GOLDEN_RATIO_U32;
    drop_set_seed(seed ? seed : 1);
}

void drop_set_seed_frozen(bool frozen) { s_drop.seed_frozen = frozen; }
bool drop_get_seed_frozen(void)        { return s_drop.seed_frozen; }

void drop_set_scale(uint8_t scale_index)
{
    if (scale_index >= QUANTIZER_SCALE_COUNT) scale_index = SCALE_INDEX_CHROMATIC;
    if (s_drop.scale_index == scale_index) return;
    s_drop.scale_index = scale_index;
    drop_mark_loop_and_view_dirty();
}
uint8_t drop_get_scale(void) { return s_drop.scale_index; }

void drop_set_root_note(uint8_t root_note)
{
    root_note = SEQ_CLAMP_U8(root_note, 0, MIDI_NOTE_MAX);
    if (s_drop.root_note == root_note) return;
    s_drop.root_note = root_note;
    drop_mark_loop_and_view_dirty();
}
uint8_t drop_get_root_note(void) { return s_drop.root_note; }

void drop_set_sub_root_note(uint8_t root_note)
{
    root_note = SEQ_CLAMP_U8(root_note, 0, MIDI_NOTE_MAX);
    if (s_drop.sub_root_note == root_note) return;
    s_drop.sub_root_note = root_note;
    drop_mark_loop_and_view_dirty();
}
uint8_t drop_get_sub_root_note(void) { return s_drop.sub_root_note; }

void drop_set_quant_mode(arp_quant_mode_t mode)
{
    if ((unsigned)mode >= ARP_QUANT_COUNT) mode = ARP_QUANT_CHORD;
    if (s_drop.quant_mode == mode) return;
    s_drop.quant_mode = mode;
    drop_mark_loop_and_view_dirty();
}
arp_quant_mode_t drop_get_quant_mode(void) { return s_drop.quant_mode; }

uint8_t drop_get_seg_count(void) { return s_drop.seg_count; }

bool drop_get_seg(uint8_t index, drop_seg_t *out)
{
    if (index >= s_drop.seg_count || !out) return false;
    *out = s_drop.segs[index];
    return true;
}

int drop_find_seg(uint8_t col, uint8_t row)
{
    for (uint8_t i = 0; i < s_drop.seg_count; i++) {
        if (s_drop.segs[i].col == col && s_drop.segs[i].row == row) return (int)i;
    }
    return -1;
}

bool drop_get_seg_at(uint8_t col, uint8_t row, drop_seg_t *out)
{
    int index = drop_find_seg(col, row);
    return index >= 0 && drop_get_seg((uint8_t)index, out);
}

bool drop_set_seg(const drop_seg_t *seg)
{
    if (!seg || seg->col >= DROP_COLS || seg->row >= DROP_ROWS) return false;
    drop_seg_t clamped = *seg;
    clamped.angle_index = SEQ_CLAMP_U8(clamped.angle_index, 0, DROP_SEG_ANGLES - 1);
    clamped.type = SEQ_CLAMP_U8(clamped.type, 0, DROP_SEG_TYPE_COUNT - 1);
    clamped.split_left_percent = SEQ_CLAMP_U8(clamped.split_left_percent, 0, 100);
    clamped.pitch_ofs = (int8_t)SEQ_CLAMP_INT(clamped.pitch_ofs,
                                              -SEQ_STEP_PITCH_OFS_MAX, SEQ_STEP_PITCH_OFS_MAX);
    clamped.vel_adj_pct = (int8_t)SEQ_CLAMP_INT(clamped.vel_adj_pct,
                                                -SEQ_STEP_VEL_ADJ_PCT_MAX, SEQ_STEP_VEL_ADJ_PCT_MAX);

    int index = drop_find_seg(clamped.col, clamped.row);
    bool cell_is_free = index < 0;
    if (cell_is_free) {
        if (s_drop.seg_count >= DROP_SEG_MAX) return false;
        index = s_drop.seg_count++;
    } else if (memcmp(&s_drop.segs[index], &clamped, sizeof(clamped)) == 0) {
        return true;
    }
    s_drop.segs[index] = clamped;
    drop_mark_loop_and_view_dirty();
    return true;
}

bool drop_remove_seg(uint8_t col, uint8_t row)
{
    int index = drop_find_seg(col, row);
    if (index < 0) return false;
    drop_seg_t *removed = &s_drop.segs[index];
    uint8_t following = (uint8_t)(s_drop.seg_count - index - 1);
    memmove(removed, removed + 1, following * sizeof(*removed));
    s_drop.seg_count--;
    memset(&s_drop.segs[s_drop.seg_count], 0, sizeof(drop_seg_t));
    drop_mark_loop_and_view_dirty();
    return true;
}

void drop_jackpot_set(uint8_t col, uint8_t row, bool on)
{
    if (col >= DROP_COLS || row >= DROP_ROWS) return;
    if (drop_jackpot_at(col, row) == on) return;
    jackpot_map_write(s_drop.jackpot_map, col, row, on);
    drop_mark_loop_and_view_dirty();
}

void drop_jackpot_get_map(uint8_t out[DROP_JACKPOT_BYTES])
{
    if (out) memcpy(out, s_drop.jackpot_map, DROP_JACKPOT_BYTES);
}

void drop_jackpot_set_map(const uint8_t map[DROP_JACKPOT_BYTES])
{
    if (!map || memcmp(s_drop.jackpot_map, map, DROP_JACKPOT_BYTES) == 0) return;
    memcpy(s_drop.jackpot_map, map, DROP_JACKPOT_BYTES);
    drop_mark_loop_and_view_dirty();
}

void drop_set_patch(drop_voice_id_t which, uint16_t patch)
{
    if (!voice_exists(which)) return;
    patch = SEQ_CLAMP_U16(patch, 0, SEQ_PATCH_MAX);
    if (s_drop.voice[which].patch == patch) return;
    s_drop.voice[which].patch = patch;
    drop_rebuild_synth(which);
}

uint16_t drop_get_patch(drop_voice_id_t which)
{
    return voice_exists(which) ? s_drop.voice[which].patch : 0u;
}

void drop_core_fm_voice_changed(fm_push_scope_t fm_push_scope)
{
#if CONFIG_SYNTH_CUSTOM_FM
    for (drop_voice_id_t which = 0; which < DROP_VOICE_COUNT; which++) {
        if (s_drop.voice[which].patch == SEQ_PATCH_FM_CUSTOM)
            fm_voice_push(synth_of(which), &fm_custom_voice, fm_push_scope);
    }
#else
    (void)fm_push_scope;
#endif
}

void drop_set_impact_polyphony(uint8_t impact_voices)
{
    impact_voices = SEQ_CLAMP_U8(impact_voices, 1u, DROP_IMPACT_POLYPHONY_MAX);
    if (s_impact_polyphony == impact_voices) return;
    s_impact_polyphony = impact_voices;
    drop_rebuild_synth(DROP_VOICE_MAIN);
}
uint8_t drop_get_impact_polyphony(void) { return s_impact_polyphony; }

void drop_set_portamento_ms(drop_voice_id_t which, uint16_t ms)
{
    if (!voice_exists(which)) return;
    ms = SEQ_CLAMP_U16(ms, 0, DROP_PORTAMENTO_MAX_MS);
    if (s_drop.voice[which].portamento_ms == ms) return;
    s_drop.voice[which].portamento_ms = ms;
    drop_push_portamento(which);
}

uint16_t drop_get_portamento_ms(drop_voice_id_t which)
{
    return voice_exists(which) ? s_drop.voice[which].portamento_ms : 0u;
}

void drop_set_amp_trim(drop_voice_id_t which, float amp_scale)
{
    if (!voice_exists(which)) return;
    s_drop.voice[which].vp.amp_trim = SEQ_CLAMP_F32(amp_scale, 0.0f, 1.0f);
    drop_mark_loop_and_view_dirty();
}

float drop_get_amp_trim(drop_voice_id_t which)
{
    return voice_exists(which) ? s_drop.voice[which].vp.amp_trim : 1.0f;
}

void drop_get_voice_params(drop_voice_id_t which, voice_params_t *out)
{
    if (!out) return;
    if (voice_exists(which)) *out = s_drop.voice[which].vp;
    else                     voice_params_init_defaults(out);
}

void drop_get_unison(drop_voice_id_t which, voice_unison_t *out)
{
    if (!out) return;
    bool was_ever_set = voice_exists(which) && s_drop.voice[which].unison.count != VOICE_UNISON_COUNT_UNSET;
    *out = was_ever_set ? s_drop.voice[which].unison : voice_unison_defaults();
}

uint8_t drop_unison_max(drop_voice_id_t which)
{
    if (!voice_exists(which)) return 0u;
    return sequencer_core_unison_max_for(s_drop.voice[which].patch, polyphony_of(which),
                                         drop_unison_stereo(which));
}

void drop_set_unison(drop_voice_id_t which, const voice_unison_t *unison)
{
    if (!voice_exists(which) || !unison) return;
    uint8_t old_copies = drop_effective_unison_copies(which);
    bool    old_stereo = drop_unison_stereo(which);
    s_drop.voice[which].unison = voice_unison_clamped(unison, VOICE_UNISON_COUNT_UNSET);

    uint8_t copies = drop_effective_unison_copies(which);
    bool    stereo = drop_unison_stereo(which);
    if (voice_unison_osc_layout_differs(old_copies, old_stereo, copies, stereo)) {
        drop_rebuild_synth(which);
    } else if (copies > 1u) {
        voice_unison_t effective = drop_effective_unison(which);
        voice_push_unison_in_place(synth_of(which), s_drop.voice[which].patch, &effective, 1.0f);
    }
}

static void drop_clamp_envelope(seq_env_t *env)
{
    env->attack_ms  = SEQ_CLAMP_U32(env->attack_ms,
                                    VOICE_ENV_ATTACK_MIN_MS, VOICE_ENV_TIME_MAX_MS);
    env->release_ms = SEQ_CLAMP_U32(env->release_ms,
                                    VOICE_ENV_RELEASE_MIN_MS, VOICE_ENV_TIME_MAX_MS);
}

void drop_get_eg0(drop_voice_id_t which, seq_env_t *out)
{
    if (out && voice_exists(which)) *out = s_drop.voice[which].vp.eg0;
}

void drop_set_eg0(drop_voice_id_t which, const seq_env_t *env)
{
    if (!voice_exists(which) || !env) return;
    voice_params_t *vp = &s_drop.voice[which].vp;
    vp->eg0 = *env;
    drop_clamp_envelope(&vp->eg0);
    vp->eg0_authored = true;
    drop_push_eg0(which, &vp->eg0);
}

void drop_preview_eg0(drop_voice_id_t which, const seq_env_t *env)
{
    if (voice_exists(which) && env) drop_push_eg0(which, env);
}

void drop_get_eg1(drop_voice_id_t which, seq_env_t *out)
{
    if (out && voice_exists(which)) *out = s_drop.voice[which].vp.eg1;
}

void drop_set_eg1(drop_voice_id_t which, const seq_env_t *env)
{
    if (!voice_exists(which) || !env) return;
    voice_params_t *vp = &s_drop.voice[which].vp;
    vp->eg1 = *env;
    drop_clamp_envelope(&vp->eg1);
    vp->eg1_authored = true;
    drop_push_eg1(which, &vp->eg1);
}

void drop_preview_eg1(drop_voice_id_t which, const seq_env_t *env)
{
    if (voice_exists(which) && env) drop_push_eg1(which, env);
}

void drop_get_filter(drop_voice_id_t which, seq_filter_t *out)
{
    if (out && voice_exists(which)) *out = s_drop.voice[which].vp.filter;
}

void drop_set_filter(drop_voice_id_t which, const seq_filter_t *filter)
{
    if (!voice_exists(which) || !filter) return;
    voice_params_t *vp = &s_drop.voice[which].vp;
    vp->filter = *filter;
    vp->filter_authored = true;
    drop_push_filter(which, &vp->filter);
}

void drop_preview_filter(drop_voice_id_t which, const seq_filter_t *filter)
{
    if (voice_exists(which) && filter) drop_push_filter(which, filter);
}

void drop_get_dist(drop_voice_id_t which, seq_dist_t *out)
{
    if (out && voice_exists(which)) *out = s_drop.voice[which].vp.dist;
}

void drop_set_dist(drop_voice_id_t which, const seq_dist_t *dist)
{
    if (!voice_exists(which) || !dist) return;
    voice_params_t *vp = &s_drop.voice[which].vp;
    vp->dist = *dist;
    voice_dist_clamp(&vp->dist);
    vp->dist_authored = true;
    drop_push_dist(which, &vp->dist);
}

void drop_preview_dist(drop_voice_id_t which, const seq_dist_t *dist)
{
    if (voice_exists(which) && dist) drop_push_dist(which, dist);
}

void drop_reapply_dist(drop_voice_id_t which)
{
    if (voice_exists(which) && s_drop.voice[which].vp.dist_authored)
        drop_push_dist(which, &s_drop.voice[which].vp.dist);
}

static bool remove_lfo2_targets_taken_by_lfo1(voice_params_t *vp)
{
    uint8_t taken = vp->lfo2.targets & vp->lfo.targets;
    vp->lfo2.targets &= (uint8_t)~taken;
    return taken != 0;
}

void drop_get_lfo(drop_voice_id_t which, seq_lfo_t *out)
{
    if (out && voice_exists(which)) *out = s_drop.voice[which].vp.lfo;
}

void drop_set_lfo(drop_voice_id_t which, const seq_lfo_t *lfo)
{
    if (!voice_exists(which) || !lfo) return;
    voice_params_t *vp = &s_drop.voice[which].vp;
    vp->lfo = *lfo;
    vp->lfo_authored = true;
    if (remove_lfo2_targets_taken_by_lfo1(vp)) drop_apply_stored_lfo2(which);
    drop_apply_stored_lfo1(which);
}

bool drop_get_lfo2(drop_voice_id_t which, seq_lfo_t *out)
{
    if (!voice_exists(which)) return false;
    if (out) *out = s_drop.voice[which].vp.lfo2;
    return s_drop.voice[which].vp.lfo2_authored;
}

void drop_set_lfo2(drop_voice_id_t which, const seq_lfo_t *lfo, bool authored)
{
    if (!voice_exists(which) || !lfo) return;
    voice_params_t *vp = &s_drop.voice[which].vp;
    bool gives_up_patch_lfo_slot = vp->lfo2_authored && !authored;
    vp->lfo2 = *lfo;
    (void)remove_lfo2_targets_taken_by_lfo1(vp);
    vp->lfo2_authored = authored;

    bool only_a_rebuild_restores_patch_lfo =
        gives_up_patch_lfo_slot && lfo_targets_patch_has_own_lfo(s_drop.voice[which].patch);
    if (only_a_rebuild_restores_patch_lfo) {
        drop_rebuild_synth(which);
        return;
    }
    if (gives_up_patch_lfo_slot) drop_disconnect_lfo2(which);
    else                         drop_apply_stored_lfo2(which);
}

void drop_set_voice(drop_voice_id_t which, uint16_t patch, uint16_t portamento_ms,
                    const voice_params_t *vp, const voice_unison_t *unison)
{
    if (!voice_exists(which) || !vp || !unison) return;
    drop_voice_t *voice = &s_drop.voice[which];
    voice->patch         = SEQ_CLAMP_U16(patch, 0, SEQ_PATCH_MAX);
    voice->portamento_ms = SEQ_CLAMP_U16(portamento_ms, 0, DROP_PORTAMENTO_MAX_MS);
    voice->vp            = *vp;
    voice_params_clamp(&voice->vp);
    voice->unison = voice_unison_clamped(unison, VOICE_UNISON_COUNT_UNSET);
    drop_rebuild_synth(which);
}

drop_voice_id_t drop_get_focus(void) { return (drop_voice_id_t)s_drop.focus; }

void drop_set_focus(drop_voice_id_t which)
{
    if (voice_exists(which)) s_drop.focus = (uint8_t)which;
}

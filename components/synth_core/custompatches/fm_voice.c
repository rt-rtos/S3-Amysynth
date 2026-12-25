#include "custompatches/fm_voice.h"
#include "amy.h"
#include "amy_helpers.h"
#include "voice_config.h"
#include "seq_clamp.h"
#include <math.h>
#include <string.h>

_Static_assert(FM_NUM_OPS == MAX_ALGO_OPS, "FM_NUM_OPS must equal AMY's MAX_ALGO_OPS");
_Static_assert(FM_OP1 == FM_NUM_OPS - 1, "every operator has a name");

#define FM_CONTROL_ATTACK_MS   5
#define FM_CONTROL_DECAY_MS    250
#define FM_CONTROL_SUSTAIN     0.6f
#define FM_CONTROL_RELEASE_MS  200

enum { FM_CONTROL_BP_ATTACK, FM_CONTROL_BP_DECAY, FM_CONTROL_BP_RELEASE };

#define FM_RATIO_DEFAULT       1.0f
#define FM_RATIO_MIN           0.25f
#define FM_RATIO_MAX           20.0f
#define FM_FIXED_HZ_DEFAULT    FM_A4_HZ
#define FM_FIXED_HZ_MIN        1.0f
#define FM_FIXED_HZ_MAX        9772.0f
#define FM_FINE_STEP_HZ        0.1f
#define FM_LEVEL_STEP          0.05f
#define FM_FEEDBACK_STEP       0.05f
#define FM_FEEDBACK_MAX        1.2f

fm_voice_t fm_custom_voice;

static const fm_op_env_t s_fm_op_env_default = {
    .rate    = { 77, 32, 40, 59 },
    .level   = { 99, 93, 93, 0 },
    .eg_type = ENVELOPE_DX7,
};

static uint16_t fm_operator_osc(uint8_t op)
{
    return (uint16_t)(FM_CONTROL_OSC + 1 + op);
}

float fm_eg_level_to_amp(uint8_t level)
{
    if (level == 0u) return 0.0f;
    if (level > FM_EG_LEVEL_MAX) level = FM_EG_LEVEL_MAX;
    return exp2f(((float)level - (float)FM_EG_LEVEL_MAX) / FM_EG_LEVELS_PER_DOUBLING);
}

#define DX7_RATE_STEPS_PER_DOUBLING             6.0f
#define DX7_ATTACK_START_LEVEL                  34.0f
#define DX7_ATTACK_RANGE                        75.0f
#define DX7_ATTACK_REFERENCE_RATE               65.0f
#define DX7_ATTACK_REFERENCE_TIME_CONSTANT_S    0.008f
#define DX7_LEVEL_DROP_IF_KEY_OFF_MID_DECAY     60.0f
#define DX7_FALL_FIXED_LEVELS_PER_S             0.5f
#define DX7_FALL_RATE_0_EXTRA_LEVELS_PER_S      0.5f

static float dx7_attack_seconds_to_level(float level, float time_constant_s)
{
    if (level < DX7_ATTACK_START_LEVEL) level = DX7_ATTACK_START_LEVEL;
    return -time_constant_s
           * logf((DX7_ATTACK_START_LEVEL + DX7_ATTACK_RANGE - level) / DX7_ATTACK_RANGE);
}

static float dx7_rise_seconds(float from_level, float to_level, float rate)
{
    float time_constant_s = DX7_ATTACK_REFERENCE_TIME_CONSTANT_S
                            * exp2f((DX7_ATTACK_REFERENCE_RATE - rate) / DX7_RATE_STEPS_PER_DOUBLING);
    return dx7_attack_seconds_to_level(to_level, time_constant_s)
           - dx7_attack_seconds_to_level(from_level, time_constant_s);
}

static float dx7_fall_seconds(float level_drop, float rate)
{
    float levels_per_second = DX7_FALL_FIXED_LEVELS_PER_S
                              + DX7_FALL_RATE_0_EXTRA_LEVELS_PER_S * exp2f(rate / DX7_RATE_STEPS_PER_DOUBLING);
    return level_drop / levels_per_second;
}

static uint32_t fm_eg_stage_min_ms(uint8_t stage)
{
    switch (stage) {
        case FM_EG_ATTACK:  return VOICE_ENV_ATTACK_MIN_MS;
        case FM_EG_RELEASE: return VOICE_ENV_RELEASE_MIN_MS;
        default:            return 0;
    }
}

void fm_voice_env_times_ms(const fm_op_env_t *env, uint32_t stage_ms[FM_EG_STAGES])
{
    uint8_t from_level = SEQ_CLAMP_U8(env->level[FM_EG_RELEASE], 0, FM_EG_LEVEL_MAX);
    for (uint8_t stage = 0; stage < FM_EG_STAGES; stage++) {
        uint8_t to_level = SEQ_CLAMP_U8(env->level[stage], 0, FM_EG_LEVEL_MAX);
        uint8_t rate = SEQ_CLAMP_U8(env->rate[stage], 0, FM_EG_RATE_MAX);
        bool release_holds_sustain_level = stage == FM_EG_RELEASE && to_level == from_level;
        float seconds;
        if (to_level > from_level) {
            seconds = dx7_rise_seconds(from_level, to_level, rate);
        } else if (release_holds_sustain_level) {
            seconds = dx7_fall_seconds(DX7_LEVEL_DROP_IF_KEY_OFF_MID_DECAY, rate);
        } else {
            seconds = dx7_fall_seconds((float)(from_level - to_level), rate);
        }
        float ms = seconds * 1000.0f;
        stage_ms[stage] = (ms >= (float)VOICE_ENV_TIME_MAX_MS)
            ? VOICE_ENV_TIME_MAX_MS
            : SEQ_CLAMP_U32((uint32_t)ms, fm_eg_stage_min_ms(stage), VOICE_ENV_TIME_MAX_MS);
        from_level = to_level;
    }
}

typedef struct {
    uint8_t algorithm;
    uint8_t slot_operator[FM_NUM_OPS];
} fm_routing_t;

static uint8_t fm_publish_custom_algorithm(const fm_program_t *program)
{
    static fm_program_t s_published_program;
    static uint8_t      s_published_row = 0;
    static bool         s_has_published = false;

    if (!s_has_published || memcmp(&s_published_program, program, sizeof(*program)) != 0) {
        /* render_algo() reads the rows without a lock: never rewrite the published one. */
        uint8_t other_row = (uint8_t)((s_published_row + 1u) % AMY_NUM_CUSTOM_ALGORITHMS);
        amy_set_custom_algorithm(other_row, program->slot_flags);
        s_published_row     = other_row;
        s_published_program = *program;
        s_has_published     = true;
    }
    return (uint8_t)(amy_num_algorithms + s_published_row);
}

static fm_routing_t fm_table_routing(uint8_t algorithm)
{
    fm_routing_t routing = { .algorithm = algorithm };
    for (uint8_t slot = 0; slot < FM_NUM_OPS; slot++) routing.slot_operator[slot] = slot;
    return routing;
}

static fm_routing_t fm_voice_resolve_routing(const fm_voice_t *voice)
{
    if (voice->algorithm < amy_num_algorithms) return fm_table_routing(voice->algorithm);

    fm_program_t program;
    if (voice->algorithm != FM_ALGO_CUSTOM || !fm_graph_compile(voice->op_targets, voice->fb_op, &program)) {
        return fm_table_routing(FM_ALGO_FIRST);
    }
    fm_routing_t routing = { .algorithm = fm_publish_custom_algorithm(&program) };
    memcpy(routing.slot_operator, program.slot_operator, sizeof(routing.slot_operator));
    return routing;
}

void fm_voice_graph(const fm_voice_t *voice, fm_graph_view_t *out)
{
    if (voice->algorithm == FM_ALGO_CUSTOM) {
        memcpy(out->op_targets, voice->op_targets, sizeof(out->op_targets));
        out->fb_op = voice->fb_op;
        return;
    }
    const uint8_t *table_row = amy_algorithm_ops(voice->algorithm);
    if (!table_row) table_row = amy_algorithm_ops(FM_ALGO_FIRST);
    fm_graph_decode_table_row(table_row, out);
}

static void fm_voice_copy_routing_to_custom(fm_voice_t *voice)
{
    fm_graph_view_t graph;
    fm_voice_graph(voice, &graph);
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
        bool drives_nothing = graph.op_targets[op] == 0;
        voice->op_targets[op] = drives_nothing ? FM_OUT_BIT : graph.op_targets[op];
    }
    voice->fb_op = graph.fb_op;
}

static void fm_voice_make_custom(fm_voice_t *voice)
{
    if (voice->algorithm == FM_ALGO_CUSTOM) return;
    fm_voice_copy_routing_to_custom(voice);
    voice->algorithm = FM_ALGO_CUSTOM;
}

void fm_voice_default(fm_voice_t *voice)
{
    if (!voice) return;
    memset(voice, 0, sizeof(*voice));
    voice->algorithm = FM_ALGO_FIRST;
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
        voice->op_ratio[op]    = FM_RATIO_DEFAULT;
        voice->op_fixed_hz[op] = FM_FIXED_HZ_DEFAULT;
        voice->op_env[op]      = s_fm_op_env_default;
    }
    voice->op_level[FM_OP2] = 0.5f;
    voice->op_level[FM_OP1] = 1.0f;
    fm_voice_copy_routing_to_custom(voice);
}

static void fm_set_eg0_breakpoint(amy_event *e, uint8_t index, uint32_t time_ms, float value)
{
    e->eg0_times[index]  = time_ms;
    e->eg0_values[index] = value;
}

static void fm_set_algorithm_undoing_amy_dx7_eg_type(amy_event *e, uint8_t algorithm)
{
    e->algorithm  = algorithm;
    e->eg_type[0] = ENVELOPE_NORMAL;
}

static void fm_voice_send_routing_amy_sets_op_eg_types_to_dx7(uint8_t synth_id, const fm_voice_t *voice)
{
    fm_routing_t routing = fm_voice_resolve_routing(voice);

    amy_event *e = amy_helpers_event_begin();
    e->synth    = synth_id;
    e->osc      = FM_CONTROL_OSC;
    e->feedback = voice->feedback;
    fm_set_algorithm_undoing_amy_dx7_eg_type(e, routing.algorithm);
    for (uint8_t slot = 0; slot < FM_NUM_OPS; slot++) {
        e->algo_source[slot] = (int16_t)fm_operator_osc(routing.slot_operator[slot]);
    }
    amy_helpers_event_send(e);
}

static void fm_set_operator_pitch(amy_event *e, const fm_voice_t *voice, uint8_t op)
{
    if (fm_voice_op_is_fixed(voice, op)) {
        e->freq_coefs[COEF_CONST] = voice->op_fixed_hz[op];
        e->freq_coefs[COEF_NOTE]  = 0.0f;
    } else {
        e->ratio                  = voice->op_ratio[op];
        e->freq_coefs[COEF_NOTE]  = 1.0f;
    }
}

static void fm_set_operator_envelope(amy_event *e, const fm_op_env_t *env)
{
    uint32_t stage_ms[FM_EG_STAGES];
    fm_voice_env_times_ms(env, stage_ms);
    e->bp_is_set[0] = 1;
    e->eg_type[0]   = env->eg_type;
    fm_set_eg0_breakpoint(e, 0, 0, fm_eg_level_to_amp(env->level[FM_EG_RELEASE]));
    for (uint8_t stage = 0; stage < FM_EG_STAGES; stage++) {
        fm_set_eg0_breakpoint(e, stage + 1, stage_ms[stage], fm_eg_level_to_amp(env->level[stage]));
    }
}

static void ignore_note_velocity(amy_event *e)
{
    e->amp_coefs[COEF_VEL] = 0.0f;
}

static void fm_voice_send_op(uint8_t synth_id, const fm_voice_t *voice, uint8_t op)
{
    bool muted = (voice->op_mute_mask & fm_op_bit(op)) != 0;
    amy_event *e = amy_helpers_event_begin();
    e->synth = synth_id;
    e->osc   = fm_operator_osc(op);
    e->wave  = SINE;
    fm_set_operator_pitch(e, voice, op);
    e->amp_coefs[COEF_CONST] = muted ? 0.0f : voice->op_level[op];
    e->amp_coefs[COEF_EG0]   = 1.0f;
    ignore_note_velocity(e);
    fm_set_operator_envelope(e, &voice->op_env[op]);
    amy_helpers_event_send(e);
}

static void fm_reset_op_osc_to_unset_ratio(uint8_t synth_id, uint8_t op)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth     = synth_id;
    e->reset_osc = fm_operator_osc(op);
    amy_helpers_event_send(e);
}

static void fm_voice_send_ops_restoring_eg_types(uint8_t synth_id, const fm_voice_t *voice)
{
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) fm_voice_send_op(synth_id, voice, op);
}

static void fm_voice_push_all(uint8_t synth_id, const fm_voice_t *voice)
{
    fm_voice_send_routing_amy_sets_op_eg_types_to_dx7(synth_id, voice);
    fm_voice_send_ops_restoring_eg_types(synth_id, voice);
}

static void fm_voice_allocate(uint8_t synth_id, uint16_t num_voices)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth          = synth_id;
    e->num_voices     = num_voices;
    e->oscs_per_voice = FM_OSCS_PER_VOICE;
    amy_helpers_event_send(e);
}

static void fm_voice_send_control_osc(uint8_t synth_id)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth                 = synth_id;
    e->osc                   = FM_CONTROL_OSC;
    e->wave                  = ALGO;
    e->freq_coefs[COEF_NOTE] = 1.0f;
    e->amp_coefs[COEF_CONST] = 1.0f;
    e->amp_coefs[COEF_VEL]   = 1.0f;
    e->amp_coefs[COEF_EG0]   = 1.0f;
    e->eg_type[0]            = ENVELOPE_NORMAL;
    fm_set_eg0_breakpoint(e, FM_CONTROL_BP_ATTACK, FM_CONTROL_ATTACK_MS, 1.0f);
    fm_set_eg0_breakpoint(e, FM_CONTROL_BP_DECAY, FM_CONTROL_DECAY_MS, FM_CONTROL_SUSTAIN);
    fm_set_eg0_breakpoint(e, FM_CONTROL_BP_RELEASE, FM_CONTROL_RELEASE_MS, 0.0f);
    amy_helpers_event_send(e);
}

void fm_voice_configure_track(uint8_t synth_id, uint16_t num_voices,
                              const fm_voice_t *voice)
{
    if (!voice) return;
    fm_voice_allocate(synth_id, num_voices);
    fm_voice_send_control_osc(synth_id);
    fm_voice_push_all(synth_id, voice);
}

void fm_voice_push(uint8_t synth_id, const fm_voice_t *voice, fm_push_scope_t scope)
{
    if (!voice) return;
    if (scope < FM_PUSH_FIRST_OP_UNSETTING_RATIO) {
        fm_voice_send_op(synth_id, voice, (uint8_t)(scope - FM_PUSH_FIRST_OP));
    } else if (scope < FM_PUSH_ROUTING) {
        uint8_t op = (uint8_t)(scope - FM_PUSH_FIRST_OP_UNSETTING_RATIO);
        fm_reset_op_osc_to_unset_ratio(synth_id, op);
        fm_voice_send_op(synth_id, voice, op);
    } else if (scope == FM_PUSH_ROUTING) {
        fm_voice_send_routing_amy_sets_op_eg_types_to_dx7(synth_id, voice);
    } else {
        fm_voice_push_all(synth_id, voice);
    }
}

fm_route_result_t fm_voice_set_op_targets(fm_voice_t *voice, uint8_t op, uint8_t targets)
{
    if (op >= FM_NUM_OPS || !fm_graph_targets_valid(op, targets)) return FM_ROUTE_INVALID;

    fm_voice_t trial = *voice;
    fm_voice_make_custom(&trial);
    trial.op_targets[op] = targets;
    if (!fm_graph_is_acyclic(trial.op_targets)) return FM_ROUTE_LOOP;
    fm_program_t program;
    if (!fm_graph_compile(trial.op_targets, trial.fb_op, &program)) return FM_ROUTE_NO_BUS;

    *voice = trial;
    return FM_ROUTE_OK;
}

static bool fm_fb_op_valid(uint8_t fb_op)
{
    return fb_op == FM_OP_NONE || fb_op < FM_NUM_OPS;
}

bool fm_voice_set_fb_op(fm_voice_t *voice, uint8_t fb_op)
{
    if (!fm_fb_op_valid(fb_op)) return false;
    fm_voice_make_custom(voice);
    voice->fb_op = fb_op;
    return true;
}

uint8_t fm_voice_step_algorithm(fm_voice_t *voice, int dir)
{
    const int last = (int)amy_num_algorithms - 1;
    bool forward = dir > 0;
    if (voice->algorithm == FM_ALGO_CUSTOM) {
        voice->algorithm = (uint8_t)(forward ? FM_ALGO_FIRST : last);
    } else {
        int next = (int)voice->algorithm + (forward ? 1 : -1);
        bool in_table = next >= FM_ALGO_FIRST && next <= last;
        voice->algorithm = in_table ? (uint8_t)next : FM_ALGO_CUSTOM;
    }
    return voice->algorithm;
}

static float fm_clamp_ratio(float ratio)
{
    return SEQ_CLAMP_F32(ratio, FM_RATIO_MIN, FM_RATIO_MAX);
}

static float fm_clamp_fixed_hz(float hz)
{
    return SEQ_CLAMP_F32(hz, FM_FIXED_HZ_MIN, FM_FIXED_HZ_MAX);
}

static const float s_fm_ratio_grid[] = {
    0.5f, 1.0f, 1.5f, 2.0f, 2.5f, 3.0f, 3.5f, 4.0f, 5.0f,
    6.0f, 7.0f, 8.0f, 9.0f, 10.0f, 11.0f, 12.0f, 14.0f, 16.0f,
};
#define FM_RATIO_GRID_COUNT ((int)(sizeof(s_fm_ratio_grid) / sizeof(s_fm_ratio_grid[0])))

static int fm_nearest_ratio_grid_index(float ratio)
{
    int nearest = 0;
    float nearest_distance = 1e9f;
    for (int i = 0; i < FM_RATIO_GRID_COUNT; i++) {
        float distance = fabsf(ratio - s_fm_ratio_grid[i]);
        if (distance < nearest_distance) {
            nearest_distance = distance;
            nearest = i;
        }
    }
    return nearest;
}

static float fm_step_ratio_on_grid(float ratio, int steps)
{
    int nearest = fm_nearest_ratio_grid_index(ratio);
    int next = SEQ_CLAMP_INT(nearest + steps, 0, FM_RATIO_GRID_COUNT - 1);
    float detune_factor = ratio / s_fm_ratio_grid[nearest];
    return s_fm_ratio_grid[next] * detune_factor;
}

static void fm_step_freq_coarse(fm_voice_t *voice, uint8_t op, int steps)
{
    if (fm_voice_op_is_fixed(voice, op)) {
        float semitones = (float)steps;
        voice->op_fixed_hz[op] = fm_clamp_fixed_hz(voice->op_fixed_hz[op] * exp2f(semitones / 12.0f));
    } else {
        voice->op_ratio[op] = fm_clamp_ratio(fm_step_ratio_on_grid(voice->op_ratio[op], steps));
    }
}

static void fm_step_freq_fine(fm_voice_t *voice, uint8_t op, int steps)
{
    float delta_hz = FM_FINE_STEP_HZ * (float)steps;
    if (fm_voice_op_is_fixed(voice, op)) {
        voice->op_fixed_hz[op] = fm_clamp_fixed_hz(voice->op_fixed_hz[op] + delta_hz);
    } else {
        voice->op_ratio[op] = fm_clamp_ratio(voice->op_ratio[op] + delta_hz / FM_A4_HZ);
    }
}

void fm_voice_step(fm_voice_t *voice, uint8_t op, fm_field_t field, int steps)
{
    if (field == FM_FIELD_FEEDBACK) {
        voice->feedback = SEQ_CLAMP_F32(voice->feedback + (float)steps * FM_FEEDBACK_STEP, 0.0f, FM_FEEDBACK_MAX);
        return;
    }
    if (op >= FM_NUM_OPS) return;
    fm_op_env_t *env = &voice->op_env[op];
    switch (field) {
        case FM_FIELD_FREQ_COARSE:
            fm_step_freq_coarse(voice, op, steps);
            break;
        case FM_FIELD_FREQ_FINE:
            fm_step_freq_fine(voice, op, steps);
            break;
        case FM_FIELD_LEVEL:
            voice->op_level[op] = SEQ_CLAMP_F32(voice->op_level[op] + (float)steps * FM_LEVEL_STEP, 0.0f, 1.0f);
            break;
        case FM_FIELD_EG_R1: case FM_FIELD_EG_R2: case FM_FIELD_EG_R3: case FM_FIELD_EG_R4: {
            uint8_t *rate = &env->rate[field - FM_FIELD_EG_R1];
            *rate = (uint8_t)SEQ_CLAMP_INT((int)*rate + steps, 0, FM_EG_RATE_MAX);
            break;
        }
        case FM_FIELD_EG_L1: case FM_FIELD_EG_L2: case FM_FIELD_EG_L3: case FM_FIELD_EG_L4: {
            uint8_t *level = &env->level[field - FM_FIELD_EG_L1];
            *level = (uint8_t)SEQ_CLAMP_INT((int)*level + steps, 0, FM_EG_LEVEL_MAX);
            break;
        }
        default:
            break;
    }
}

bool fm_voice_toggle_fixed(fm_voice_t *voice, uint8_t op)
{
    if (op >= FM_NUM_OPS) return false;
    bool now_fixed = !fm_voice_op_is_fixed(voice, op);
    if (now_fixed) voice->op_fixed_hz[op] = fm_clamp_fixed_hz(FM_A4_HZ * voice->op_ratio[op]);
    else           voice->op_ratio[op]    = fm_clamp_ratio(voice->op_fixed_hz[op] / FM_A4_HZ);
    voice->op_fixed_mask ^= fm_op_bit(op);
    return now_fixed;
}

static float fm_finite_or(float x, float fallback)
{
    return isfinite(x) ? x : fallback;
}

static void fm_op_env_clamp(fm_op_env_t *env)
{
    for (uint8_t stage = 0; stage < FM_EG_STAGES; stage++) {
        env->rate[stage]  = SEQ_CLAMP_U8(env->rate[stage], 0, FM_EG_RATE_MAX);
        env->level[stage] = SEQ_CLAMP_U8(env->level[stage], 0, FM_EG_LEVEL_MAX);
    }
    if (env->eg_type > ENVELOPE_TRUE_EXPONENTIAL) env->eg_type = ENVELOPE_DX7;
}

static void fm_voice_repair_routing(fm_voice_t *voice)
{
    if (!fm_fb_op_valid(voice->fb_op)) voice->fb_op = FM_OP_NONE;
    if (voice->algorithm != FM_ALGO_CUSTOM && voice->algorithm >= amy_num_algorithms) voice->algorithm = FM_ALGO_FIRST;

    fm_program_t program;
    if (fm_graph_compile(voice->op_targets, voice->fb_op, &program)) return;
    if (voice->algorithm == FM_ALGO_CUSTOM) voice->algorithm = FM_ALGO_FIRST;
    fm_voice_copy_routing_to_custom(voice);
}

void fm_voice_sanitize(fm_voice_t *voice)
{
    if (!voice) return;
    voice->op_fixed_mask &= FM_ALL_OPS;
    voice->op_mute_mask  &= FM_ALL_OPS;
    voice->feedback       = SEQ_CLAMP_F32(fm_finite_or(voice->feedback, 0.0f), 0.0f, FM_FEEDBACK_MAX);
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
        voice->op_ratio[op]    = fm_clamp_ratio(fm_finite_or(voice->op_ratio[op], FM_RATIO_DEFAULT));
        voice->op_fixed_hz[op] = fm_clamp_fixed_hz(fm_finite_or(voice->op_fixed_hz[op], FM_FIXED_HZ_DEFAULT));
        voice->op_level[op]    = SEQ_CLAMP_F32(fm_finite_or(voice->op_level[op], 0.0f), 0.0f, 1.0f);
        fm_op_env_clamp(&voice->op_env[op]);
    }
    fm_voice_repair_routing(voice);
}

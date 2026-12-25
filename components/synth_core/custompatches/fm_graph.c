#include "custompatches/fm_graph.h"
#include <string.h>

enum fm_operator_flags_copied_from_amy_algorithms_c {
    AMY_OUT_BUS_ONE = 1 << 0,
    AMY_OUT_BUS_TWO = 1 << 1,
    AMY_OUT_BUS_ADD = 1 << 2,
    AMY_IN_BUS_ONE  = 1 << 4,
    AMY_IN_BUS_TWO  = 1 << 5,
    AMY_FB_IN       = 1 << 6,
    AMY_FB_OUT      = 1 << 7,
};

#ifdef FM_GRAPH_STATS
uint32_t fm_graph_stats_nodes;
#endif

typedef struct {
    fm_bus_t bus;
    bool     adds;
} bus_write_t;

static fm_bus_t bus_read_by(uint8_t slot_flags)
{
    if (slot_flags & AMY_IN_BUS_ONE) return FM_BUS_ONE;
    if (slot_flags & AMY_IN_BUS_TWO) return FM_BUS_TWO;
    return FM_BUS_NONE;
}

static bus_write_t bus_write_of(uint8_t slot_flags)
{
    fm_bus_t bus = (slot_flags & AMY_OUT_BUS_ONE) ? FM_BUS_ONE
                 : (slot_flags & AMY_OUT_BUS_TWO) ? FM_BUS_TWO : FM_BUS_OUTPUT;
    return (bus_write_t){ .bus = bus, .adds = (slot_flags & AMY_OUT_BUS_ADD) != 0 };
}

static uint8_t encode_slot_flags(fm_bus_t read, bus_write_t write, bool feedback)
{
    static const uint8_t read_flag[FM_BUS_COUNT]  = { 0, AMY_IN_BUS_ONE, AMY_IN_BUS_TWO };
    static const uint8_t write_flag[FM_BUS_COUNT] = { 0, AMY_OUT_BUS_ONE, AMY_OUT_BUS_TWO };
    uint8_t slot_flags = read_flag[read] | write_flag[write.bus];
    if (write.adds) slot_flags |= AMY_OUT_BUS_ADD;
    if (feedback)   slot_flags |= AMY_FB_IN | AMY_FB_OUT;
    return slot_flags;
}

static void write_to_bus(uint8_t ops_on_bus[FM_BUS_COUNT], bus_write_t write, uint8_t op_bit)
{
    if (write.bus == FM_BUS_OUTPUT) return;
    ops_on_bus[write.bus] = write.adds ? (uint8_t)(ops_on_bus[write.bus] | op_bit) : op_bit;
}

void fm_graph_decode_table_row(const uint8_t table_row[FM_NUM_OPS], fm_graph_view_t *out)
{
    uint8_t ops_on_bus[FM_BUS_COUNT] = { 0 };
    memset(out, 0, sizeof(*out));
    out->fb_op = FM_OP_NONE;
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
        uint8_t modulators = ops_on_bus[bus_read_by(table_row[op])];
        for (uint8_t modulator = 0; modulator < FM_NUM_OPS; modulator++) {
            if (modulators & fm_op_bit(modulator)) out->op_targets[modulator] |= fm_op_bit(op);
        }
        if (table_row[op] & AMY_FB_IN) out->fb_op = op;
        bus_write_t write = bus_write_of(table_row[op]);
        if (write.bus == FM_BUS_OUTPUT) out->op_targets[op] |= FM_OUT_BIT;
        write_to_bus(ops_on_bus, write, fm_op_bit(op));
    }
}

void fm_graph_trace(const fm_program_t *program, fm_slot_trace_t out[FM_NUM_OPS])
{
    uint8_t ops_on_bus[FM_BUS_COUNT] = { 0 };
    for (uint8_t slot = 0; slot < FM_NUM_OPS; slot++) {
        uint8_t slot_flags = program->slot_flags[slot];
        bus_write_t write = bus_write_of(slot_flags);
        write_to_bus(ops_on_bus, write, fm_op_bit(program->slot_operator[slot] % FM_NUM_OPS));
        out[slot] = (fm_slot_trace_t){
            .reads          = bus_read_by(slot_flags),
            .writes         = write.bus,
            .adds           = write.adds,
            .feedback       = (slot_flags & AMY_FB_IN) != 0,
            .ops_on_bus_one = ops_on_bus[FM_BUS_ONE],
            .ops_on_bus_two = ops_on_bus[FM_BUS_TWO],
        };
    }
}

bool fm_graph_targets_valid(uint8_t op, uint8_t targets)
{
    if (targets == FM_OUT_BIT) return true;
    uint8_t other_ops = FM_ALL_OPS & (uint8_t)~fm_op_bit(op);
    return targets != 0 && (targets & (uint8_t)~other_ops) == 0;
}

static void collect_modulators(const uint8_t targets[FM_NUM_OPS], uint8_t modulators[FM_NUM_OPS])
{
    memset(modulators, 0, FM_NUM_OPS);
    for (uint8_t modulator = 0; modulator < FM_NUM_OPS; modulator++) {
        for (uint8_t target = 0; target < FM_NUM_OPS; target++) {
            if (targets[modulator] & fm_op_bit(target)) modulators[target] |= fm_op_bit(modulator);
        }
    }
}

bool fm_graph_is_acyclic(const uint8_t targets[FM_NUM_OPS])
{
    uint8_t modulators[FM_NUM_OPS];
    collect_modulators(targets, modulators);
    uint8_t renderable_ops = 0;
    for (uint8_t chain_length = 1; chain_length <= FM_NUM_OPS; chain_length++) {
        for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
            bool modulators_renderable = (modulators[op] & (uint8_t)~renderable_ops) == 0;
            if (modulators_renderable) renderable_ops |= fm_op_bit(op);
        }
    }
    return renderable_ops == FM_ALL_OPS;
}

typedef struct {
    uint8_t rendered_ops;
    uint8_t ops_on_bus[FM_BUS_COUNT];
} render_state_t;

typedef struct {
    const uint8_t *targets;
    uint8_t        modulators[FM_NUM_OPS];
    uint8_t        fb_op;
    fm_program_t  *program;
    uint32_t       nodes_visited;
} program_search_t;

static bool bus_carries_exactly(const render_state_t *state, fm_bus_t bus, uint8_t modulators)
{
    if (bus == FM_BUS_NONE) return modulators == 0;
    return modulators != 0 && state->ops_on_bus[bus] == modulators;
}

static bool adds_onto_stale_samples(const render_state_t *state, bus_write_t write)
{
    bool written_this_render = state->ops_on_bus[write.bus] != 0;
    return write.adds && !written_this_render;
}

static bool amy_renders_through_scratch(fm_bus_t read, bus_write_t write)
{
    return read == FM_BUS_ONE && write.bus == FM_BUS_ONE;
}

static bool scratch_copy_overwrites_sum(fm_bus_t read, bus_write_t write)
{
    return amy_renders_through_scratch(read, write) && write.adds;
}

static bool clears_bus_before_reading_it(fm_bus_t read, bus_write_t write)
{
    bool in_place = read == write.bus && !amy_renders_through_scratch(read, write);
    return in_place && !write.adds;
}

static bool render_algo_supports(const render_state_t *state, fm_bus_t read, bus_write_t write)
{
    if (write.bus == FM_BUS_OUTPUT) return true;
    return !adds_onto_stale_samples(state, write)
        && !scratch_copy_overwrites_sum(read, write)
        && !clears_bus_before_reading_it(read, write);
}

static bool waiting_ops_can_still_be_fed(const program_search_t *search, const render_state_t *state)
{
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
        if (state->rendered_ops & fm_op_bit(op)) continue;
        uint8_t rendered_modulators = search->modulators[op] & state->rendered_ops;
        if (rendered_modulators != 0
            && !bus_carries_exactly(state, FM_BUS_ONE, rendered_modulators)
            && !bus_carries_exactly(state, FM_BUS_TWO, rendered_modulators)) return false;
    }
    return true;
}

static bool search_from_slot(program_search_t *search, uint8_t slot, const render_state_t *state);

static bool search_with_op_in_slot(program_search_t *search, uint8_t slot, const render_state_t *state,
                                   uint8_t op)
{
    static const bus_write_t mix_into_output = { .bus = FM_BUS_OUTPUT, .adds = true };
    static const bus_write_t modulator_writes[] = {
        { .bus = FM_BUS_ONE, .adds = false },
        { .bus = FM_BUS_TWO, .adds = false },
        { .bus = FM_BUS_ONE, .adds = true },
        { .bus = FM_BUS_TWO, .adds = true },
    };
    bool is_carrier = search->targets[op] == FM_OUT_BIT;
    const bus_write_t *writes = is_carrier ? &mix_into_output : modulator_writes;
    size_t num_writes = is_carrier ? 1 : sizeof(modulator_writes) / sizeof(modulator_writes[0]);

    for (fm_bus_t read = FM_BUS_NONE; read < FM_BUS_COUNT; read++) {
        if (!bus_carries_exactly(state, read, search->modulators[op])) continue;
        for (size_t w = 0; w < num_writes; w++) {
            if (!render_algo_supports(state, read, writes[w])) continue;

            render_state_t next = *state;
            next.rendered_ops |= fm_op_bit(op);
            write_to_bus(next.ops_on_bus, writes[w], fm_op_bit(op));
            if (!waiting_ops_can_still_be_fed(search, &next)) continue;

            search->program->slot_flags[slot] = encode_slot_flags(read, writes[w], op == search->fb_op);
            search->program->slot_operator[slot] = op;
            if (search_from_slot(search, (uint8_t)(slot + 1u), &next)) return true;
            if (search->nodes_visited > FM_GRAPH_COMPILE_NODE_BUDGET) return false;
        }
    }
    return false;
}

static bool search_from_slot(program_search_t *search, uint8_t slot, const render_state_t *state)
{
    if (++search->nodes_visited > FM_GRAPH_COMPILE_NODE_BUDGET) return false;
    if (state->rendered_ops == FM_ALL_OPS) return true;
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
        bool already_rendered = (state->rendered_ops & fm_op_bit(op)) != 0;
        bool modulators_rendered = (search->modulators[op] & (uint8_t)~state->rendered_ops) == 0;
        if (already_rendered || !modulators_rendered) continue;
        if (search_with_op_in_slot(search, slot, state, op)) return true;
        if (search->nodes_visited > FM_GRAPH_COMPILE_NODE_BUDGET) return false;
    }
    return false;
}

static bool all_targets_valid(const uint8_t targets[FM_NUM_OPS])
{
    for (uint8_t op = 0; op < FM_NUM_OPS; op++) {
        if (!fm_graph_targets_valid(op, targets[op])) return false;
    }
    return true;
}

bool fm_graph_compile(const uint8_t targets[FM_NUM_OPS], uint8_t fb_op, fm_program_t *out)
{
    program_search_t search = { .targets = targets, .fb_op = fb_op, .program = out };
    bool compiled = false;
    memset(out, 0, sizeof(*out));
    if (all_targets_valid(targets) && fm_graph_is_acyclic(targets)) {
        const render_state_t nothing_rendered = { 0 };
        collect_modulators(targets, search.modulators);
        compiled = search_from_slot(&search, 0, &nothing_rendered);
    }
#ifdef FM_GRAPH_STATS
    fm_graph_stats_nodes = search.nodes_visited;
#endif
    return compiled;
}

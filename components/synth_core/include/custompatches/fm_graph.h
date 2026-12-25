#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FM_NUM_OPS  6
#define FM_ALL_OPS  ((uint8_t)((1u << FM_NUM_OPS) - 1u))
#define FM_OP_NONE  0xFF
#define FM_OUT_BIT  0x40

static inline uint8_t fm_op_bit(uint8_t op)
{
    return (uint8_t)(1u << op);
}

typedef struct {
    uint8_t op_targets[FM_NUM_OPS];
    uint8_t fb_op;
} fm_graph_view_t;

typedef struct {
    uint8_t slot_flags[FM_NUM_OPS];
    uint8_t slot_operator[FM_NUM_OPS];
} fm_program_t;

void fm_graph_decode_table_row(const uint8_t table_row[FM_NUM_OPS], fm_graph_view_t *out);

bool fm_graph_targets_valid(uint8_t op, uint8_t targets);

bool fm_graph_is_acyclic(const uint8_t targets[FM_NUM_OPS]);

#define FM_GRAPH_COMPILE_NODE_BUDGET 4096u
bool fm_graph_compile(const uint8_t targets[FM_NUM_OPS], uint8_t fb_op,
                      fm_program_t *out);

#ifdef FM_GRAPH_STATS
extern uint32_t fm_graph_stats_nodes;
#endif

typedef enum {
    FM_BUS_NONE,
    FM_BUS_OUTPUT = FM_BUS_NONE,
    FM_BUS_ONE,
    FM_BUS_TWO,
    FM_BUS_COUNT
} fm_bus_t;

typedef struct {
    fm_bus_t reads;
    fm_bus_t writes;
    bool     adds;
    bool     feedback;
    uint8_t  ops_on_bus_one;
    uint8_t  ops_on_bus_two;
} fm_slot_trace_t;

void fm_graph_trace(const fm_program_t *program, fm_slot_trace_t out[FM_NUM_OPS]);

#ifdef __cplusplus
}
#endif

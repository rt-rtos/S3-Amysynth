#pragma once

#include "u8g2.h"
#include "custompatches/fm_graph.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    FM_PAGE_GRAPH = 0,
    FM_PAGE_FREQ_EG,
};

enum {
    FM_GRAPH_CUR_OP_BASE = 0,
    FM_GRAPH_CUR_FREQ    = FM_GRAPH_CUR_OP_BASE + FM_NUM_OPS,
    FM_GRAPH_CUR_LEVEL,
    FM_GRAPH_CUR_TARGETS,
    FM_GRAPH_CUR_FEEDBACK,
    FM_GRAPH_CUR_ALGO,
    FM_GRAPH_CUR_COUNT,
};
#define FM_PANEL_ROWS  (FM_GRAPH_CUR_COUNT - FM_GRAPH_CUR_FREQ)
#define FM_ROW_LEN     12

enum {
    FM_FREQ_EG_CUR_OP = 0,
    FM_FREQ_EG_CUR_FREQ_MODE,
    FM_FREQ_EG_CUR_COARSE,
    FM_FREQ_EG_CUR_FINE,
    FM_FREQ_EG_CUR_R1,
    FM_FREQ_EG_CUR_L1,
    FM_FREQ_EG_CUR_R2,
    FM_FREQ_EG_CUR_L2,
    FM_FREQ_EG_CUR_R3,
    FM_FREQ_EG_CUR_L3,
    FM_FREQ_EG_CUR_R4,
    FM_FREQ_EG_CUR_L4,
    FM_FREQ_EG_CUR_COUNT,
};
#define FM_CELL_LEN    12

#define FM_VIEW_EG_STAGES  4

#define FM_PLOT_W            77
#define FM_PLOT_LAST_COLUMN  (FM_PLOT_W - 1)

enum {
    FM_PLOT_BP_START = 0,
    FM_PLOT_BP_R1_END,
    FM_PLOT_BP_R2_END,
    FM_PLOT_BP_R3_END,
    FM_PLOT_BP_SUSTAIN_END,
    FM_PLOT_BP_R4_END,
    FM_PLOT_BPS,
};

typedef struct {
    fm_graph_view_t graph;
    uint8_t page;
    uint8_t selected_op;
    uint8_t cursor;
    uint8_t muted_ops;
    bool    editing;
    bool    selected_op_has_feedback;
    bool    linking;
    uint8_t link_source_op;
    uint8_t link_cursor_op;
    uint8_t link_refused_ops;
    char    title[14];
    char    rows[FM_PANEL_ROWS][FM_ROW_LEN];
    char    cells[FM_FREQ_EG_CUR_COUNT][FM_CELL_LEN];
    uint8_t eg_level[FM_VIEW_EG_STAGES];
    uint8_t plot_breakpoint_column[FM_PLOT_BPS];
    uint8_t plot_level[FM_PLOT_W];
} fm_view_t;

void display_fm_draw_frame(u8g2_t *u8g2, const fm_view_t *view);

#ifdef __cplusplus
}
#endif

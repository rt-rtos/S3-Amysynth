#include "sdkconfig.h"
#if CONFIG_SYNTH_DEV_MENU

#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "sequencer_core.h"
#include "drop_core.h"
#include "seq_clamp.h"
#include "amy.h"
#include "esp_heap_caps.h"
#include "core_load.h"
#include "dropout_stats.h"
#include <stdio.h>
#include <string.h>

#define ARRAY_LEN(array) (sizeof (array) / sizeof *(array))

typedef struct dev_page dev_page_t;

typedef struct {
    const char *label;
    void (*print_value)(char *buf, size_t size);
    void (*adjust)(int delta);
    void (*on_click)(void);
    const dev_page_t *submenu;
} dev_item_t;

struct dev_page {
    const char       *title;
    const dev_item_t *items;
    uint8_t           count;
};

static void ks_voices_print(char *buf, size_t size)
{
    snprintf(buf, size, "%u/%u", (unsigned)sequencer_core_get_ks_voices(),
             (unsigned)CONFIG_SEQ_KS_VOICES_MAX);
}

static void ks_voices_adjust(int delta)
{
    int voices = (int)sequencer_core_get_ks_voices() + delta;
    sequencer_core_set_ks_voices((uint8_t)SEQ_CLAMP_INT(voices, 1, CONFIG_SEQ_KS_VOICES_MAX));
}

static void ball_drop_voices_print(char *buf, size_t size)
{
    unsigned wanted = drop_get_impact_polyphony();
    unsigned built = sequencer_core_clamp_patch_voices(drop_get_patch(DROP_VOICE_MAIN),
                                                       (uint16_t)wanted);
    if (built < wanted) {
        snprintf(buf, size, "%u/%u =%u", wanted, (unsigned)DROP_IMPACT_POLYPHONY_MAX, built);
    } else {
        snprintf(buf, size, "%u/%u", wanted, (unsigned)DROP_IMPACT_POLYPHONY_MAX);
    }
}

static void ball_drop_voices_adjust(int delta)
{
    int voices = (int)drop_get_impact_polyphony() + delta;
    drop_set_impact_polyphony((uint8_t)SEQ_CLAMP_INT(voices, 1, DROP_IMPACT_POLYPHONY_MAX));
}

static void layer_rows_print(char *buf, size_t size)
{
    uint8_t layer = ui_state.active_layer_idx;
    snprintf(buf, size, "L%u %u", (unsigned)layer + 1u,
             (unsigned)sequencer_core_get_layer_tracks(layer));
}

static void layer_rows_adjust(int delta)
{
    uint8_t layer = ui_state.active_layer_idx;
    int rows = (int)sequencer_core_get_layer_tracks(layer) + delta;
    synth_ui_request_layer_tracks(layer, (uint8_t)SEQ_CLAMP_INT(rows, SEQ_TRACKS_DEFAULT,
                                                                SEQ_MAX_TRACKS));
}

static void riff_duty_print(char *buf, size_t size)
{
    snprintf(buf, size, "%.2f", (double)synth_ui_dev_riff_pluck_duty());
}

static void riff_duty_adjust(int delta)
{
    if (delta) synth_ui_dev_riff_toggle_pluck_duty();
}

static void riff_play_print(char *buf, size_t size)
{
    snprintf(buf, size, "%s", synth_ui_dev_riff_busy() ? "..." : "play");
}

static void riff_dump_print(char *buf, size_t size)
{
    snprintf(buf, size, "log");
}

static void amy_oom_print(char *buf, size_t size)
{
    snprintf(buf, size, "%lu", (unsigned long)amy_get_oom_count());
}

#define INTERNAL_HEAP_CAPS (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)

static void free_heap_print(char *buf, size_t size)
{
    snprintf(buf, size, "%uK", (unsigned)(heap_caps_get_free_size(INTERNAL_HEAP_CAPS) / 1024u));
}

static void core_load_print(char *buf, size_t size)
{
    uint8_t busy_pct[CORE_LOAD_NUM_CORES];
    if (core_load_last_window(busy_pct))
        snprintf(buf, size, "%u/%u%%", (unsigned)busy_pct[0], (unsigned)busy_pct[1]);
    else
        snprintf(buf, size, "--");
}

#define STATUS_BAR_FRAMES_PER_SAMPLE 10

typedef struct {
    bool     on;
    char     text[48];
    uint32_t text_hash;
    uint8_t  frame;
} status_bar_t;

static status_bar_t s_heap_bar;
static status_bar_t s_dropout_bar;

static void status_bar_toggle(status_bar_t *bar, status_bar_t *other_bar)
{
    bar->on       = !bar->on;
    bar->frame    = 0;
    other_bar->on = false;
}

static void status_bar_poll(status_bar_t *bar, void (*print_text)(char *buf, size_t size))
{
    if (!bar->on) return;
    if (bar->frame == 0) {
        print_text(bar->text, sizeof bar->text);
        bar->text_hash = fnv1a_bytes(FNV1A_OFFSET, bar->text, strlen(bar->text));
    }
    bar->frame = (uint8_t)((bar->frame + 1) % STATUS_BAR_FRAMES_PER_SAMPLE);
}

static unsigned whole_kib(size_t bytes)  { return (unsigned)(bytes / 1024u); }
static unsigned tenths_kib(size_t bytes) { return (unsigned)((bytes % 1024u) * 10u / 1024u); }

static void heap_bar_print(char *buf, size_t size)
{
    size_t total_free   = heap_caps_get_free_size(INTERNAL_HEAP_CAPS);
    size_t largest_free = heap_caps_get_largest_free_block(INTERNAL_HEAP_CAPS);
    uint8_t busy_pct[CORE_LOAD_NUM_CORES];
    char cpu[12];
    if (core_load_last_window(busy_pct))
        snprintf(cpu, sizeof cpu, "%u/%u", (unsigned)busy_pct[0], (unsigned)busy_pct[1]);
    else
        snprintf(cpu, sizeof cpu, "--");
    snprintf(buf, size, "TF:%u.%uK LB:%u.%uK CPU:%s",
             whole_kib(total_free), tenths_kib(total_free),
             whole_kib(largest_free), tenths_kib(largest_free), cpu);
}

static void dropout_bar_print(char *buf, size_t size)
{
    dropout_stats_t drops;
    dropout_stats_get(&drops);
    snprintf(buf, size, "Z:%lu O:%lu D:%lu",
             (unsigned long)drops.wire_zlp,
             (unsigned long)drops.render_overrun,
             (unsigned long)drops.ring_overrun);
}

static void heap_bar_state_print(char *buf, size_t size)
{
    snprintf(buf, size, "%s", s_heap_bar.on ? "ON" : "OFF");
}

static void dropout_bar_state_print(char *buf, size_t size)
{
    snprintf(buf, size, "%s", s_dropout_bar.on ? "ON" : "OFF");
}

static void heap_bar_toggle(void)    { status_bar_toggle(&s_heap_bar, &s_dropout_bar); }
static void dropout_bar_toggle(void) { status_bar_toggle(&s_dropout_bar, &s_heap_bar); }

void synth_ui_dev_heap_bar_poll(void)
{
    status_bar_poll(&s_heap_bar, heap_bar_print);
}

bool synth_ui_dev_heap_bar_active(void)
{
    return s_heap_bar.on;
}

const char *synth_ui_dev_heap_bar_text(void)
{
    return s_heap_bar.text;
}

uint32_t synth_ui_dev_heap_bar_signature(void)
{
    return s_heap_bar.on ? s_heap_bar.text_hash : 0;
}

void synth_ui_dev_dropout_bar_poll(void)
{
    status_bar_poll(&s_dropout_bar, dropout_bar_print);
}

bool synth_ui_dev_dropout_bar_active(void)
{
    return s_dropout_bar.on;
}

const char *synth_ui_dev_dropout_bar_text(void)
{
    return s_dropout_bar.text;
}

uint32_t synth_ui_dev_dropout_bar_signature(void)
{
    return s_dropout_bar.on ? s_dropout_bar.text_hash : 0;
}

static const dev_item_t s_ks_items[] = {
    { .label = "Voices", .print_value = ks_voices_print,  .adjust = ks_voices_adjust },
    { .label = "Rows",   .print_value = layer_rows_print, .adjust = layer_rows_adjust },
    { .label = "A duty", .print_value = riff_duty_print,  .adjust = riff_duty_adjust },
    { .label = "Riff A", .print_value = riff_play_print,  .on_click = synth_ui_dev_riff_play_bare_strings },
    { .label = "Riff B", .print_value = riff_play_print,  .on_click = synth_ui_dev_riff_play_on_melodic_layer },
    { .label = "Dump",   .print_value = riff_dump_print,  .on_click = synth_ui_dev_riff_dump },
};
static const dev_page_t s_ks_page = { "KS", s_ks_items, ARRAY_LEN(s_ks_items) };

static const dev_item_t s_ball_drop_items[] = {
    { .label = "Voices", .print_value = ball_drop_voices_print, .adjust = ball_drop_voices_adjust },
};
static const dev_page_t s_ball_drop_page = { "DROP", s_ball_drop_items, ARRAY_LEN(s_ball_drop_items) };

static const dev_item_t s_root_items[] = {
    { .label = "KS",         .submenu = &s_ks_page },
    { .label = "Ball drop",  .submenu = &s_ball_drop_page },
    { .label = "AMY OOM",    .print_value = amy_oom_print },
    { .label = "Heap int",   .print_value = free_heap_print },
    { .label = "CPU c0/c1",  .print_value = core_load_print },
    { .label = "Status bar", .print_value = heap_bar_state_print,    .on_click = heap_bar_toggle },
    { .label = "Drop bar",   .print_value = dropout_bar_state_print, .on_click = dropout_bar_toggle },
    { .label = "Dump seq",   .on_click = sequencer_core_dump_state },
};
static const dev_page_t s_root_page = { "", s_root_items, ARRAY_LEN(s_root_items) };

#define BACK_ROW   0
#define BACK_ROWS  1
_Static_assert(ARRAY_LEN(s_root_items) + BACK_ROWS <= DEV_VIEW_MAX_ROWS,
               "DEV root page rows (with \"< back\") exceed the view");

#define PAGE_STACK_MAX 4

typedef struct {
    const dev_page_t *page;
    uint8_t           cursor;
} page_position_t;

static page_position_t s_page_stack[PAGE_STACK_MAX] = { { &s_root_page, BACK_ROW } };
static uint8_t         s_page_depth = 0;
static bool            s_editing    = false;

static uint8_t page_row_count(const dev_page_t *page)
{
    return (uint8_t)(page->count + BACK_ROWS);
}

static const dev_item_t *item_at_row(const dev_page_t *page, uint8_t row)
{
    return &page->items[row - BACK_ROWS];
}

bool synth_ui_dev_is_active(void)
{
    return ui_state.ui_mode == UI_MODE_DEV && !ui_state.menu_open;
}

static void move_cursor(page_position_t *position, int delta)
{
    int row_count = (int)page_row_count(position->page);
    int row = ((int)position->cursor + delta) % row_count;
    if (row < 0) row += row_count;
    position->cursor = (uint8_t)row;
}

bool synth_ui_dev_handle_encoder(int delta)
{
    if (!synth_ui_dev_is_active()) return false;
    page_position_t *position = &s_page_stack[s_page_depth];
    if (s_editing && position->cursor != BACK_ROW) {
        const dev_item_t *item = item_at_row(position->page, position->cursor);
        if (item->adjust) item->adjust(delta);
    } else {
        move_cursor(position, delta);
    }
    ui_force_redraw = true;
    return true;
}

static void leave_page(void)
{
    if (s_page_depth > 0) s_page_depth--;
    else                  ui_state.menu_open = true;
}

static void activate_item(const dev_item_t *item)
{
    if (item->submenu && s_page_depth + 1 < PAGE_STACK_MAX) {
        s_page_depth++;
        s_page_stack[s_page_depth] = (page_position_t){ item->submenu, BACK_ROW };
    } else if (item->on_click) {
        item->on_click();
    } else if (item->adjust) {
        s_editing = true;
    }
}

bool synth_ui_dev_handle_button(void)
{
    if (!synth_ui_dev_is_active()) return false;
    const page_position_t *position = &s_page_stack[s_page_depth];
    if (s_editing) {
        s_editing = false;
    } else if (position->cursor == BACK_ROW) {
        leave_page();
    } else {
        activate_item(item_at_row(position->page, position->cursor));
    }
    ui_force_redraw = true;
    return true;
}

static void print_submenu_value(const dev_item_t *item, char *buf, size_t size)
{
    if (item->print_value == NULL) {
        snprintf(buf, size, ">");
        return;
    }
    char value[DEV_VALUE_LEN];
    item->print_value(value, sizeof value);
    snprintf(buf, size, "%.*s >", (int)(size - sizeof " >"), value);
}

static void build_item_row(dev_row_view_t *row, const dev_item_t *item)
{
    snprintf(row->label, sizeof row->label, "%s", item->label);
    if (item->submenu)          print_submenu_value(item, row->value, sizeof row->value);
    else if (item->print_value) item->print_value(row->value, sizeof row->value);
}

static void build_view(dev_view_t *view)
{
    const page_position_t *position = &s_page_stack[s_page_depth];
    const dev_page_t *page = position->page;

    memset(view, 0, sizeof *view);
    view->title   = page->title;
    view->cursor  = position->cursor;
    view->editing = s_editing;
    view->count   = page_row_count(page);
    if (view->count > DEV_VIEW_MAX_ROWS) view->count = DEV_VIEW_MAX_ROWS;

    dev_row_view_t *back_row = &view->rows[BACK_ROW];
    snprintf(back_row->label, sizeof back_row->label, "%s",
             s_page_depth > 0 ? "< back" : "< menu");
    for (uint8_t row = BACK_ROW + 1; row < view->count; row++) {
        build_item_row(&view->rows[row], item_at_row(page, row));
    }
}

uint32_t dev_view_build_and_hash(dev_view_t *out)
{
    build_view(out);

    uint32_t hash = FNV1A_OFFSET;
    hash = FNV1A_VALUE(hash, s_page_depth);
    hash = FNV1A_VALUE(hash, out->cursor);
    hash = FNV1A_VALUE(hash, out->editing);
    hash = FNV1A_VALUE(hash, out->count);
    for (uint8_t row = 0; row < out->count; row++) {
        hash = FNV1A_VALUE(hash, out->rows[row].label);
        hash = FNV1A_VALUE(hash, out->rows[row].value);
    }
    return hash;
}

#endif

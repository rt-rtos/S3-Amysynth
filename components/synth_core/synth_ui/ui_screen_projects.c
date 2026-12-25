#include "sdkconfig.h"

#if CONFIG_SYNTH_PROJECT_STORE

#include "synth_ui/synth_ui_internal.h"
#include "synth_ui/ui_menu_row.h"
#include "synth_ui/ui_turn.h"
#include "project_store.h"
#include "project_fs.h"
#include "project_snapshot.h"
#include "project_templates.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#define KIB 1024u
#define MIB (KIB * KIB)

#define RENAME_FINISH_MARK "#"
static const char s_rename_chars[] = PROJECT_NAME_CHARS RENAME_FINISH_MARK;
#define RENAME_CHAR_COUNT (sizeof(s_rename_chars) - 1)

static const char *TAG = "proj_menu";

static const bool EDITING_AFTER_CLICK     = true;
static const bool NOT_EDITING_AFTER_CLICK = false;

enum {
    PROJECT_ROW_BACK = 0,
    PROJECT_ROW_STORAGE,
    PROJECT_ROW_TEMPLATES,
    PROJECT_ROW_FIRST_SLOT,
    PROJECT_ROW_COUNT = PROJECT_ROW_FIRST_SLOT + CONFIG_SYNTH_PROJECT_MAX_SLOTS
};

enum {
    TEMPLATE_ROW_BACK = 0,
    TEMPLATE_ROW_FIRST,
};

typedef enum {
    SLOT_ACTION_LOAD = 0,
    SLOT_ACTION_SAVE,
    SLOT_ACTION_RENAME,
    SLOT_ACTION_DELETE,
    SLOT_ACTION_EXIT,
    SLOT_ACTION_COUNT
} slot_action_t;

static menu_item_view_t    s_rows[PROJECT_ROW_COUNT];
static project_slot_info_t s_slot_info[CONFIG_SYNTH_PROJECT_MAX_SLOTS];
static bool                s_slot_info_stale   = true;
static bool                s_showing_templates = false;

static slot_action_t s_slot_action     = SLOT_ACTION_LOAD;
static bool          s_overwrite_armed = false;

static bool    s_renaming = false;
static char    s_rename_text[PROJECT_NAME_BYTES];
static uint8_t s_rename_pos = 0;

static bool    s_status_shown = false;
static uint8_t s_status_row   = 0;
static char    s_status_text[MENU_VALUE_LEN];

typedef enum {
    PROJECT_REQUEST_LOAD_SLOT = 0,
    PROJECT_REQUEST_SAVE_SLOT,
    PROJECT_REQUEST_LOAD_TEMPLATE
} project_request_kind_t;

typedef struct {
    project_request_kind_t kind;
    uint8_t                slot;
    uint8_t                template_index;
    uint8_t                status_row;
    bool                   quiet;
    bool                   has_name;
    char                   name[PROJECT_NAME_BYTES];
} project_request_t;

typedef struct {
    uint8_t                *heap_image;
    size_t                  image_len;
    int                     slot;
    bool                    overwrite;
    char                    name[PROJECT_NAME_BYTES];
    synth_ui_import_done_fn done;
    void                   *done_ctx;
} import_request_t;

static QueueHandle_t s_requests_to_ui_task        = NULL;
static QueueHandle_t s_import_requests_to_ui_task = NULL;

static uint8_t slot_of_row(uint8_t row)
{
    return (uint8_t)(row - PROJECT_ROW_FIRST_SLOT);
}

[[gnu::format(printf, 2, 3)]]
static void set_status(uint8_t row, const char *format, ...)
{
    s_status_shown = true;
    s_status_row   = row;
    va_list args;
    va_start(args, format);
    vsnprintf(s_status_text, sizeof(s_status_text), format, args);
    va_end(args);
    ESP_LOGI(TAG, "projects: %s", s_status_text);
}

static void hide_status_once_cursor_leaves(void)
{
    if (s_status_shown && ui_state.menu_cursor != s_status_row) s_status_shown = false;
}

static bool is_corrupt(const project_slot_info_t *info)
{
    return info->used && strcmp(info->name, PROJECT_NAME_CORRUPT) == 0;
}

static bool is_loadable(const project_slot_info_t *info)
{
    return info->used && !is_corrupt(info);
}

static unsigned kib_rounded_up(size_t bytes)
{
    return (unsigned)((bytes + KIB - 1u) / KIB);
}

static void format_slot_name(char *out, size_t out_size, uint8_t slot)
{
    const project_slot_info_t *info = &s_slot_info[slot];
    if (is_loadable(info) && info->name[0] != '\0')
        snprintf(out, out_size, "%s", info->name);
    else
        snprintf(out, out_size, "P%02u", (unsigned)(slot + 1));
}

static void format_slot_size(char *out, size_t out_size, uint8_t slot)
{
    const project_slot_info_t *info = &s_slot_info[slot];
    if (!info->used)
        snprintf(out, out_size, "--");
    else if (is_corrupt(info))
        snprintf(out, out_size, "ERR");
    else
        snprintf(out, out_size, "%uK", kib_rounded_up(info->size_bytes));
}

static void format_bytes(char *out, size_t out_size, size_t bytes)
{
    if (bytes < MIB)
        snprintf(out, out_size, "%uK", kib_rounded_up(bytes));
    else
        snprintf(out, out_size, "%.1fM", (double)((float)bytes / (float)MIB));
}

static void format_storage_usage(char *out, size_t out_size)
{
    size_t total = 0, used = 0;
    if (!project_fs_ok() || !project_fs_stats(&total, &used)) {
        snprintf(out, out_size, "ERR");
        return;
    }
    char used_text[MENU_VALUE_LEN / 2], total_text[MENU_VALUE_LEN / 2];
    format_bytes(used_text, sizeof(used_text), used);
    format_bytes(total_text, sizeof(total_text), total);
    snprintf(out, out_size, "%s/%s", used_text, total_text);
}

static const char *slot_action_name(void)
{
    switch (s_slot_action) {
        case SLOT_ACTION_LOAD:   return "Load";
        case SLOT_ACTION_SAVE:   return s_overwrite_armed ? "Save!" : "Save";
        case SLOT_ACTION_RENAME: return "Ren";
        case SLOT_ACTION_DELETE: return "Del";
        case SLOT_ACTION_EXIT:   return "Exit";
        default:                 return "?";
    }
}

static void format_rename_cursor(char *out, size_t out_size)
{
    char c = s_rename_text[s_rename_pos];
    snprintf(out, out_size, "[%c]%u/%u", c == '\0' ? '_' : c,
             (unsigned)(s_rename_pos + 1), (unsigned)(PROJECT_NAME_BYTES - 1));
}

static void begin_rename(uint8_t slot)
{
    memset(s_rename_text, 0, sizeof(s_rename_text));
    snprintf(s_rename_text, sizeof(s_rename_text), "%s", s_slot_info[slot].name);
    s_rename_pos = 0;
    s_renaming   = true;
}

static void commit_rename(uint8_t row)
{
    bool ok = project_store_rename(slot_of_row(row), s_rename_text);
    set_status(row, ok ? "RENAMED" : "REN FAIL");
    s_renaming        = false;
    s_slot_info_stale = true;
}

static int rename_char_index(char c)
{
    const char *found = strchr(s_rename_chars, c == '\0' ? ' ' : c);
    return found ? (int)(found - s_rename_chars) : 0;
}

static void step_rename_char(int direction)
{
    char *c = &s_rename_text[s_rename_pos];
    *c = s_rename_chars[ui_wrap_index(rename_char_index(*c) + direction, RENAME_CHAR_COUNT)];
}

static bool accept_rename_char(uint8_t row)
{
    bool finished_early = s_rename_text[s_rename_pos] == RENAME_FINISH_MARK[0];
    if (finished_early) {
        s_rename_text[s_rename_pos] = '\0';
    } else {
        s_rename_pos++;
        if (s_rename_pos < PROJECT_NAME_BYTES - 1) return EDITING_AFTER_CLICK;
    }
    commit_rename(row);
    return NOT_EDITING_AFTER_CLICK;
}

bool projects_menu_is_renaming(void)
{
    return s_renaming;
}

void projects_menu_rename_commit(void)
{
    if (!s_renaming) return;
    commit_rename(ui_state.menu_cursor);
    ui_state.menu_editing = false;
}

void projects_menu_rename_cancel(void)
{
    if (!s_renaming) return;
    s_renaming = false;
    ui_state.menu_editing = false;
    set_status(ui_state.menu_cursor, "CANCEL");
}

static uint8_t shown_template_count(void)
{
    size_t count    = project_templates_count();
    size_t capacity = PROJECT_ROW_COUNT - TEMPLATE_ROW_FIRST;
    return (uint8_t)(count < capacity ? count : capacity);
}

static uint8_t template_row_count(void)
{
    return (uint8_t)(TEMPLATE_ROW_FIRST + shown_template_count());
}

static void open_templates(void)
{
    s_showing_templates  = true;
    s_status_shown       = false;
    ui_state.menu_cursor = TEMPLATE_ROW_BACK;
}

static void close_templates(void)
{
    s_showing_templates  = false;
    s_status_shown       = false;
    ui_state.menu_cursor = PROJECT_ROW_TEMPLATES;
}

static void begin_slot_action(void)
{
    s_slot_action     = SLOT_ACTION_LOAD;
    s_overwrite_armed = false;
    s_renaming        = false;
}

void projects_menu_reset(void)
{
    if (s_showing_templates) close_templates();
    begin_slot_action();
    s_slot_info_stale = true;
    s_status_shown    = false;
}

uint8_t projects_menu_item_count(void)
{
    return s_showing_templates ? template_row_count() : PROJECT_ROW_COUNT;
}

bool projects_menu_item_is_back(uint8_t row)
{
    return !s_showing_templates && row == PROJECT_ROW_BACK;
}

static bool row_takes_click(uint8_t row)
{
    if (s_showing_templates) return row < template_row_count();
    return row >= PROJECT_ROW_TEMPLATES && row < PROJECT_ROW_COUNT;
}

static bool is_editing_row(uint8_t row)
{
    return ui_state.menu_editing && ui_state.menu_cursor == row;
}

static bool is_status_row(uint8_t row)
{
    return s_status_shown && s_status_row == row;
}

static void build_template_rows(void)
{
    hide_status_once_cursor_leaves();
    menu_row_set_action(&s_rows[TEMPLATE_ROW_BACK], "< Back");
    uint8_t row_count = template_row_count();
    for (uint8_t row = TEMPLATE_ROW_FIRST; row < row_count; row++) {
        const char *value = is_editing_row(row) ? "Load"
                          : is_status_row(row)  ? s_status_text
                          : "";
        menu_row_set(&s_rows[row], project_templates_name(row - TEMPLATE_ROW_FIRST), "%s", value);
    }
}

static void refresh_slot_info(void)
{
    for (uint8_t slot = 0; slot < CONFIG_SYNTH_PROJECT_MAX_SLOTS; slot++) {
        if (!project_store_slot_info(slot, &s_slot_info[slot])) s_slot_info[slot].used = false;
    }
    s_slot_info_stale = false;
}

static void build_slot_row(uint8_t slot)
{
    uint8_t row = (uint8_t)(PROJECT_ROW_FIRST_SLOT + slot);
    char   *value = s_rows[row].value;
    bool    is_editing = is_editing_row(row);

    format_slot_name(s_rows[row].label, MENU_LABEL_LEN, slot);
    if (is_editing && s_renaming)
        format_rename_cursor(value, MENU_VALUE_LEN);
    else if (is_editing)
        snprintf(value, MENU_VALUE_LEN, "%s", slot_action_name());
    else if (is_status_row(row))
        snprintf(value, MENU_VALUE_LEN, "%s", s_status_text);
    else
        format_slot_size(value, MENU_VALUE_LEN, slot);
}

static void build_project_rows(void)
{
    if (s_slot_info_stale) refresh_slot_info();
    hide_status_once_cursor_leaves();

    char usage[MENU_VALUE_LEN];
    format_storage_usage(usage, sizeof(usage));
    menu_row_set_action(&s_rows[PROJECT_ROW_BACK], "< Back");
    menu_row_set(&s_rows[PROJECT_ROW_STORAGE], "Storage", "%s", usage);
    menu_row_set_action(&s_rows[PROJECT_ROW_TEMPLATES], "Templates..");
    for (uint8_t slot = 0; slot < CONFIG_SYNTH_PROJECT_MAX_SLOTS; slot++) build_slot_row(slot);
}

const menu_item_view_t *projects_menu_build_items(void)
{
    if (s_showing_templates) build_template_rows();
    else                     build_project_rows();
    return s_rows;
}

void projects_menu_edit_value(uint8_t row, int delta)
{
    bool is_slot_row = !s_showing_templates
                    && row >= PROJECT_ROW_FIRST_SLOT && row < PROJECT_ROW_COUNT;
    int direction = ui_turn_direction(delta);
    if (!is_slot_row || direction == 0) return;

    if (s_renaming) {
        step_rename_char(direction);
        return;
    }
    s_slot_action = (slot_action_t)ui_wrap_index((int)s_slot_action + direction, SLOT_ACTION_COUNT);
    s_overwrite_armed = false;
}

static bool request_queue_is_empty(void)
{
    return s_requests_to_ui_task != NULL && uxQueueMessagesWaiting(s_requests_to_ui_task) == 0;
}

static bool send_to_ui_task(const project_request_t *request, const char *pending_status)
{
    if (xQueueSend(s_requests_to_ui_task, request, 0) != pdTRUE) return false;
    set_status(request->status_row, "%s", pending_status);
    return true;
}

static bool click_template_row(uint8_t row)
{
    if (row == TEMPLATE_ROW_BACK) {
        close_templates();
        return NOT_EDITING_AFTER_CLICK;
    }
    if (!ui_state.menu_editing) return EDITING_AFTER_CLICK;
    project_request_t request = {
        .kind           = PROJECT_REQUEST_LOAD_TEMPLATE,
        .template_index = (uint8_t)(row - TEMPLATE_ROW_FIRST),
        .status_row     = row,
    };
    return send_to_ui_task(&request, "LOAD..") ? NOT_EDITING_AFTER_CLICK : EDITING_AFTER_CLICK;
}

static bool request_slot_load(uint8_t row)
{
    project_request_t request = {
        .kind       = PROJECT_REQUEST_LOAD_SLOT,
        .slot       = slot_of_row(row),
        .status_row = row,
    };
    return send_to_ui_task(&request, "LOAD..");
}

static bool request_slot_save(uint8_t row)
{
    const project_slot_info_t *info = &s_slot_info[slot_of_row(row)];
    project_request_t request = {
        .kind       = PROJECT_REQUEST_SAVE_SLOT,
        .slot       = slot_of_row(row),
        .status_row = row,
        .has_name   = is_loadable(info),
    };
    if (request.has_name) snprintf(request.name, sizeof(request.name), "%s", info->name);
    return send_to_ui_task(&request, "SAVE..");
}

static void delete_slot(uint8_t row)
{
    set_status(row, project_store_delete(slot_of_row(row)) ? "DELETED" : "DEL FAIL");
    s_slot_info_stale = true;
}

static bool slot_action_has_target(const project_slot_info_t *info)
{
    switch (s_slot_action) {
        case SLOT_ACTION_LOAD:
        case SLOT_ACTION_RENAME: return is_loadable(info);
        case SLOT_ACTION_DELETE: return info->used;
        default:                 return true;
    }
}

static bool run_slot_action(uint8_t row)
{
    const project_slot_info_t *info = &s_slot_info[slot_of_row(row)];
    if (!slot_action_has_target(info)) {
        set_status(row, "NO PROJ");
        return NOT_EDITING_AFTER_CLICK;
    }
    switch (s_slot_action) {
        case SLOT_ACTION_LOAD:
            return request_slot_load(row) ? NOT_EDITING_AFTER_CLICK : EDITING_AFTER_CLICK;
        case SLOT_ACTION_SAVE:
            if (info->used && !s_overwrite_armed) {
                s_overwrite_armed = true;
                return EDITING_AFTER_CLICK;
            }
            return request_slot_save(row) ? NOT_EDITING_AFTER_CLICK : EDITING_AFTER_CLICK;
        case SLOT_ACTION_RENAME:
            begin_rename(slot_of_row(row));
            return EDITING_AFTER_CLICK;
        case SLOT_ACTION_DELETE:
            delete_slot(row);
            return NOT_EDITING_AFTER_CLICK;
        default:
            return NOT_EDITING_AFTER_CLICK;
    }
}

static bool click_slot_row(uint8_t row)
{
    if (!ui_state.menu_editing) {
        begin_slot_action();
        return EDITING_AFTER_CLICK;
    }
    bool still_editing = s_renaming ? accept_rename_char(row) : run_slot_action(row);
    if (!still_editing) s_overwrite_armed = false;
    return still_editing;
}

bool projects_menu_handle_click(uint8_t row)
{
    if (!row_takes_click(row) || !request_queue_is_empty())
        return ui_state.menu_editing;

    if (s_showing_templates) return click_template_row(row);
    if (row == PROJECT_ROW_TEMPLATES) {
        open_templates();
        return NOT_EDITING_AFTER_CLICK;
    }
    return click_slot_row(row);
}

static unsigned log_skipped_sections(project_sect_t *last_skipped)
{
    unsigned skipped_count = 0;
    for (project_sect_t section = 0; section < PROJECT_SECT_COUNT; section++) {
        uint8_t file_version, build_version;
        if (!project_snapshot_skipped_versions(section, &file_version, &build_version)) continue;
        ESP_LOGW(TAG, "projects: section %s skipped (file v%u, build v%u)",
                 project_snapshot_sect_name(section), (unsigned)file_version,
                 (unsigned)build_version);
        *last_skipped = section;
        skipped_count++;
    }
    return skipped_count;
}

static void report_load(const project_request_t *request, bool loaded)
{
    project_sect_t skipped_section = PROJECT_SECT_GLOBAL;
    unsigned skipped_count = loaded ? log_skipped_sections(&skipped_section) : 0;
    if (request->quiet) return;

    uint8_t row = request->status_row;
    if (!loaded)
        set_status(row, "LOAD FAIL");
    else if (skipped_count == 0)
        set_status(row, "LOADED");
    else if (skipped_count == 1)
        set_status(row, "RESET %s", project_snapshot_sect_name(skipped_section));
    else
        set_status(row, "RESET %u SECT", skipped_count);
}

static void save_slot(const project_request_t *request)
{
    bool ok = project_snapshot_save(request->slot, request->has_name ? request->name : NULL);
    set_status(request->status_row, ok ? "SAVED" : "SAVE FAIL");
    s_slot_info_stale = true;
}

void projects_menu_service(void)
{
    project_request_t request;
    if (s_requests_to_ui_task == NULL
        || xQueueReceive(s_requests_to_ui_task, &request, 0) != pdTRUE) return;

    switch (request.kind) {
        case PROJECT_REQUEST_LOAD_SLOT:
            report_load(&request, project_snapshot_load(request.slot));
            break;
        case PROJECT_REQUEST_LOAD_TEMPLATE:
            report_load(&request, project_templates_load(request.template_index));
            break;
        case PROJECT_REQUEST_SAVE_SLOT:
            save_slot(&request);
            break;
    }
}

bool synth_ui_projects_request_template(size_t template_index)
{
    if (template_index >= project_templates_count() || s_requests_to_ui_task == NULL) return false;
    project_request_t request = {
        .kind           = PROJECT_REQUEST_LOAD_TEMPLATE,
        .template_index = (uint8_t)template_index,
        .quiet          = true,
    };
    return xQueueSend(s_requests_to_ui_task, &request, 0) == pdTRUE;
}

void projects_create_request_queues(void)
{
    if (s_requests_to_ui_task == NULL) {
        s_requests_to_ui_task = xQueueCreate(1, sizeof(project_request_t));
        if (s_requests_to_ui_task == NULL) ESP_LOGW(TAG, "request queue alloc failed");
    }
    if (s_import_requests_to_ui_task == NULL) {
        s_import_requests_to_ui_task = xQueueCreate(1, sizeof(import_request_t));
        if (s_import_requests_to_ui_task == NULL) ESP_LOGW(TAG, "import queue alloc failed");
    }
}

bool synth_ui_projects_request_import(uint8_t *heap_image, size_t image_len, int slot,
                                      bool overwrite, const char *name,
                                      synth_ui_import_done_fn done, void *done_ctx)
{
    if (s_import_requests_to_ui_task == NULL) return false;
    import_request_t request = {
        .heap_image = heap_image,
        .image_len  = image_len,
        .slot       = slot,
        .overwrite  = overwrite,
        .done       = done,
        .done_ctx   = done_ctx,
    };
    snprintf(request.name, sizeof(request.name), "%s", name ? name : "");
    return xQueueSend(s_import_requests_to_ui_task, &request, 0) == pdTRUE;
}

static bool find_free_slot(uint8_t *free_slot)
{
    project_slot_info_t info;
    for (uint8_t slot = 0; slot < CONFIG_SYNTH_PROJECT_MAX_SLOTS; slot++) {
        if (project_store_slot_info(slot, &info) && !info.used) {
            *free_slot = slot;
            return true;
        }
    }
    return false;
}

static bool is_slot_used(uint8_t slot)
{
    project_slot_info_t info;
    return project_store_slot_info(slot, &info) && info.used;
}

static synth_ui_import_result_t import_project(const import_request_t *request, uint8_t *slot)
{
    const uint8_t *payload = NULL;
    size_t payload_len = 0;
    bool image_ok = project_store_check_image(request->heap_image, request->image_len,
                                              &payload, &payload_len, NULL);

    bool any_free_slot = request->slot == SYNTH_UI_IMPORT_FIRST_FREE_SLOT;
    if (any_free_slot) {
        *slot = 0;
        if (!find_free_slot(slot)) return SYNTH_UI_IMPORT_NO_FREE_SLOT;
    } else {
        *slot = (uint8_t)request->slot;
        if (is_slot_used(*slot) && !request->overwrite) return SYNTH_UI_IMPORT_SLOT_USED;
    }

    bool written = image_ok && project_store_write(*slot, request->name, payload, payload_len);
    return written ? SYNTH_UI_IMPORT_OK : SYNTH_UI_IMPORT_WRITE_FAILED;
}

void projects_import_service(void)
{
    import_request_t request;
    if (s_import_requests_to_ui_task == NULL
        || xQueueReceive(s_import_requests_to_ui_task, &request, 0) != pdTRUE) return;

    uint8_t slot;
    synth_ui_import_result_t result = import_project(&request, &slot);
    heap_caps_free(request.heap_image);
    s_slot_info_stale = true;
    ui_force_redraw   = true;
    request.done(result, slot, request.name, request.done_ctx);
}

#endif

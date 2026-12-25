#include "sdkconfig.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "project_store.h"
#include "synth_ui.h"
#include "project_xfer.h"

#if CONFIG_SYNTH_PROJECT_STORE

#define B64_GROUP_CHARS     4
#define B64_GROUP_BYTES     3
#define B64_CHARS_PER_LINE  192
#define DATA_BYTES_PER_LINE (B64_CHARS_PER_LINE / B64_GROUP_CHARS * B64_GROUP_BYTES)
#define REPLY_MAX           96

_Static_assert(sizeof(PROJECT_XFER_REQUEST_PREFIX " d ") + B64_CHARS_PER_LINE <= PROJECT_XFER_LINE_MAX,
               "a full data request fits the reader's line buffer");

static const char USAGE_ERROR[] = "P< err usage";

static struct {
    uint8_t *image;
    size_t   image_len;
    size_t   received;
    int      slot;
    bool     overwrite;
    char     name[PROJECT_NAME_BYTES];
} s_upload;

static void forget_upload(void)
{
    memset(&s_upload, 0, sizeof(s_upload));
}

static void discard_upload(void)
{
    heap_caps_free(s_upload.image);
    forget_upload();
}

__attribute__((format(printf, 2, 3)))
static void replyf(project_xfer_reply_fn reply, const char *format, ...)
{
    char line[REPLY_MAX];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    reply(line);
}

static bool is_space(char c)
{
    return c == ' ' || c == '\t';
}

static bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static const char *skip_spaces(const char *p)
{
    while (is_space(*p)) p++;
    return p;
}

static bool slot_is_used(uint8_t slot)
{
    project_slot_info_t info;
    return project_store_slot_info(slot, &info) && info.used;
}

static bool slot_is_free(uint8_t slot)
{
    project_slot_info_t info;
    return project_store_slot_info(slot, &info) && !info.used;
}

static bool any_slot_is_free(void)
{
    for (uint8_t slot = 0; slot < CONFIG_SYNTH_PROJECT_MAX_SLOTS; slot++) {
        if (slot_is_free(slot)) return true;
    }
    return false;
}

static const char B64_ALPHABET[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void b64_encode(const uint8_t *bytes, size_t count, char *text)
{
    for (size_t i = 0; i < count; i += B64_GROUP_BYTES) {
        const bool has_second = i + 1 < count;
        const bool has_third  = i + 2 < count;
        uint32_t group = (uint32_t)bytes[i] << 16;
        if (has_second) group |= (uint32_t)bytes[i + 1] << 8;
        if (has_third)  group |= bytes[i + 2];
        *text++ = B64_ALPHABET[(group >> 18) & 63];
        *text++ = B64_ALPHABET[(group >> 12) & 63];
        *text++ = has_second ? B64_ALPHABET[(group >> 6) & 63] : '=';
        *text++ = has_third  ? B64_ALPHABET[group & 63] : '=';
    }
    *text = '\0';
}

static int b64_digit_value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static size_t b64_padding(const char *text, size_t text_len)
{
    if (text[text_len - 1] != '=') return 0;
    return text[text_len - 2] == '=' ? 2 : 1;
}

static bool b64_decode(const char *text, size_t text_len,
                       uint8_t bytes[DATA_BYTES_PER_LINE], size_t *count)
{
    if (text_len == 0 || text_len % B64_GROUP_CHARS != 0 || text_len > B64_CHARS_PER_LINE)
        return false;

    const size_t digit_count = text_len - b64_padding(text, text_len);
    const size_t byte_count  = digit_count * B64_GROUP_BYTES / B64_GROUP_CHARS;
    size_t decoded = 0;
    for (size_t i = 0; i < text_len; i += B64_GROUP_CHARS) {
        uint32_t group = 0;
        for (size_t k = i; k < i + B64_GROUP_CHARS; k++) {
            int digit = k < digit_count ? b64_digit_value(text[k]) : 0;
            if (digit < 0) return false;
            group = (group << 6) | (uint32_t)digit;
        }
        for (int shift = 16; shift >= 0 && decoded < byte_count; shift -= 8) {
            bytes[decoded++] = (uint8_t)(group >> shift);
        }
    }
    *count = byte_count;
    return true;
}

static bool parse_slot_number(const char **cursor, int *slot)
{
    const char *p = *cursor;
    if (!is_digit(*p)) return false;
    unsigned value = 0;
    while (is_digit(*p) && value < CONFIG_SYNTH_PROJECT_MAX_SLOTS) {
        value = value * 10u + (unsigned)(*p++ - '0');
    }
    *cursor = p;
    *slot = (int)value;
    return value < CONFIG_SYNTH_PROJECT_MAX_SLOTS;
}

typedef struct {
    int         slot;
    bool        overwrite;
    size_t      image_len;
    const char *filename;
} put_request_t;

static bool parse_put_slot(const char **cursor, put_request_t *request)
{
    request->slot      = SYNTH_UI_IMPORT_FIRST_FREE_SLOT;
    request->overwrite = false;
    if (**cursor == '-') {
        (*cursor)++;
        return true;
    }
    if (!parse_slot_number(cursor, &request->slot)) return false;
    if (**cursor == '!') {
        (*cursor)++;
        request->overwrite = true;
    }
    return true;
}

static bool parse_image_len(const char **cursor, size_t *image_len)
{
    const char *p = *cursor;
    if (!is_digit(*p)) return false;
    size_t value = 0;
    for (; is_digit(*p); p++) {
        if (value <= PROJECT_XFER_MAX_FILE_BYTES) value = value * 10u + (size_t)(*p - '0');
    }
    *cursor = p;
    *image_len = value;
    return true;
}

static const char *parse_put_request(const char *args, put_request_t *request)
{
    const char *p = skip_spaces(args);
    if (!parse_put_slot(&p, request)) return USAGE_ERROR;
    if (!is_space(*p)) return USAGE_ERROR;
    p = skip_spaces(p);
    if (!parse_image_len(&p, &request->image_len)) return USAGE_ERROR;
    if (*p != '\0' && !is_space(*p)) return USAGE_ERROR;
    if (request->image_len > PROJECT_XFER_MAX_FILE_BYTES) return "P< err too large";
    if (request->image_len < PROJECT_HEADER_BYTES) return USAGE_ERROR;
    request->filename = p;
    return NULL;
}

static void cmd_put(const char *args, project_xfer_reply_fn reply)
{
    discard_upload();

    put_request_t request;
    const char *error = parse_put_request(args, &request);
    if (error != NULL) { reply(error); return; }

    if (request.slot == SYNTH_UI_IMPORT_FIRST_FREE_SLOT) {
        if (!any_slot_is_free()) { reply("P< err no free slot"); return; }
    } else if (!request.overwrite && slot_is_used((uint8_t)request.slot)) {
        replyf(reply, "P< err slot %d in use", request.slot);
        return;
    }

    uint8_t *image = heap_caps_malloc(request.image_len, MALLOC_CAP_SPIRAM);
    if (image == NULL) { reply("P< err no memory"); return; }

    s_upload.image     = image;
    s_upload.image_len = request.image_len;
    s_upload.received  = 0;
    s_upload.slot      = request.slot;
    s_upload.overwrite = request.overwrite;
    project_store_name_from_filename(request.filename, s_upload.name);

    replyf(reply, "P< ok put ready %u", (unsigned)request.image_len);
}

static void reply_import_result(synth_ui_import_result_t result, uint8_t slot,
                                const char *name, void *reply_fn)
{
    project_xfer_reply_fn reply = (project_xfer_reply_fn)reply_fn;
    switch (result) {
        case SYNTH_UI_IMPORT_OK:
            replyf(reply, "P< ok put %u %s", (unsigned)slot, name);
            break;
        case SYNTH_UI_IMPORT_NO_FREE_SLOT:
            reply("P< err no free slot");
            break;
        case SYNTH_UI_IMPORT_SLOT_USED:
            replyf(reply, "P< err slot %u in use", (unsigned)slot);
            break;
        case SYNTH_UI_IMPORT_WRITE_FAILED:
        default:
            reply("P< err write failed");
            break;
    }
}

static void hand_upload_to_ui_task(project_xfer_reply_fn reply)
{
    const uint8_t *payload;
    size_t payload_len;
    if (!project_store_check_image(s_upload.image, s_upload.image_len, &payload, &payload_len, NULL)) {
        discard_upload();
        reply("P< err invalid project file");
        return;
    }
    bool ui_task_owns_image =
        synth_ui_projects_request_import(s_upload.image, s_upload.image_len, s_upload.slot,
                                         s_upload.overwrite, s_upload.name,
                                         reply_import_result, (void *)reply);
    if (ui_task_owns_image) {
        forget_upload();
    } else {
        discard_upload();
        reply("P< err busy");
    }
}

static void cmd_data(const char *args, project_xfer_reply_fn reply)
{
    if (s_upload.image == NULL) { reply("P< err no transfer"); return; }

    const char *text = skip_spaces(args);
    uint8_t bytes[DATA_BYTES_PER_LINE];
    size_t count;
    if (!b64_decode(text, strlen(text), bytes, &count)) {
        discard_upload();
        reply("P< err bad base64");
        return;
    }
    if (count > s_upload.image_len - s_upload.received) {
        discard_upload();
        reply("P< err too much data");
        return;
    }
    memcpy(s_upload.image + s_upload.received, bytes, count);
    s_upload.received += count;

    if (s_upload.received < s_upload.image_len) {
        replyf(reply, "P< ok d %u", (unsigned)s_upload.received);
    } else {
        hand_upload_to_ui_task(reply);
    }
}

static void cmd_abort(project_xfer_reply_fn reply)
{
    discard_upload();
    reply("P< ok abort");
}

static void cmd_ls(project_xfer_reply_fn reply)
{
    unsigned used_count = 0;
    for (uint8_t slot = 0; slot < CONFIG_SYNTH_PROJECT_MAX_SLOTS; slot++) {
        project_slot_info_t info;
        if (!project_store_slot_info(slot, &info) || !info.used) continue;
        replyf(reply, "P< slot %u %lu %u %s", (unsigned)slot,
               (unsigned long)info.size_bytes, (unsigned)info.fmt_version, info.name);
        used_count++;
    }
    replyf(reply, "P< ok ls %u", used_count);
}

static void send_data_lines(const uint8_t *image, size_t image_len, project_xfer_reply_fn reply)
{
    char line[sizeof(PROJECT_XFER_DATA_REPLY_PREFIX) + B64_CHARS_PER_LINE] = PROJECT_XFER_DATA_REPLY_PREFIX;
    char *text = line + strlen(PROJECT_XFER_DATA_REPLY_PREFIX);
    for (size_t sent = 0; sent < image_len; sent += DATA_BYTES_PER_LINE) {
        size_t unsent = image_len - sent;
        b64_encode(image + sent, unsent < DATA_BYTES_PER_LINE ? unsent : DATA_BYTES_PER_LINE, text);
        reply(line);
    }
}

static void cmd_get(const char *args, project_xfer_reply_fn reply)
{
    const char *p = skip_spaces(args);
    int slot;
    if (!parse_slot_number(&p, &slot) || *skip_spaces(p) != '\0') {
        reply(USAGE_ERROR);
        return;
    }
    if (!slot_is_used((uint8_t)slot)) {
        replyf(reply, "P< err slot %d empty", slot);
        return;
    }

    uint8_t *image = NULL;
    size_t image_len = 0;
    char name[PROJECT_NAME_BYTES];
    if (!project_store_read_image((uint8_t)slot, &image, &image_len, name)) {
        reply("P< err read failed");
        return;
    }
    send_data_lines(image, image_len, reply);
    heap_caps_free(image);
    replyf(reply, "P< ok get %d %u %s", slot, (unsigned)image_len, name);
}

static const char *args_if_command(const char *request, const char *command)
{
    size_t command_len = strlen(command);
    if (strncmp(request, command, command_len) != 0) return NULL;
    const char *args = request + command_len;
    return *args == '\0' || is_space(*args) ? args : NULL;
}

void project_xfer_handle_request(const char *line, project_xfer_reply_fn reply)
{
    const char *request = skip_spaces(line + strlen(PROJECT_XFER_REQUEST_PREFIX));
    const char *args;
    if ((args = args_if_command(request, "put")) != NULL) {
        cmd_put(args, reply);
    } else if ((args = args_if_command(request, "d")) != NULL) {
        cmd_data(args, reply);
    } else if (args_if_command(request, "abort") != NULL) {
        cmd_abort(reply);
    } else if (args_if_command(request, "ls") != NULL) {
        cmd_ls(reply);
    } else if ((args = args_if_command(request, "get")) != NULL) {
        cmd_get(args, reply);
    } else {
        reply("P< err unknown command");
    }
}

#else

void project_xfer_handle_request(const char *line, project_xfer_reply_fn reply)
{
    (void)line;
    reply("P< err no project store");
}

#endif

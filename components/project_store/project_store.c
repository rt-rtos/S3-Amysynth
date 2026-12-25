#include "project_store.h"
#include "project_fs.h"
#include "project_tlv.h"

#include "sdkconfig.h"
#include <string.h>
#include <strings.h>
#if CONFIG_SYNTH_PROJECT_STORE

#include "esp_heap_caps.h"
#include "esp_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static const char *TAG = "project_store";

#define MAX_PAYLOAD_BYTES (1u << 20)

#define SLOT_EXTENSION      "amp"
#define TEMP_EXTENSION      "tmp"
#define SLOT_PATH_BYTES     sizeof(PROJECT_FS_BASE "/P255." SLOT_EXTENSION)

_Static_assert(sizeof(TEMP_EXTENSION) <= sizeof(SLOT_EXTENSION), "SLOT_PATH_BYTES fits both");

typedef struct {
    uint32_t magic;
    uint16_t fmt_version;
    char     name[PROJECT_NAME_BYTES];
    uint32_t payload_len;
    uint32_t payload_crc;
} project_header_t;

static bool slot_is_accessible(uint8_t slot)
{
    return project_fs_ok() && slot < CONFIG_SYNTH_PROJECT_MAX_SLOTS;
}

static void format_slot_path(uint8_t slot, const char *extension, char path[SLOT_PATH_BYTES])
{
    snprintf(path, SLOT_PATH_BYTES, PROJECT_FS_BASE "/P%02u.%s", (unsigned)slot, extension);
}

static FILE *open_slot(uint8_t slot)
{
    char path[SLOT_PATH_BYTES];
    format_slot_path(slot, SLOT_EXTENSION, path);
    return fopen(path, "rb");
}

static void encode_header(const char *name, const uint8_t *payload, size_t payload_len,
                          uint8_t encoded[PROJECT_HEADER_BYTES])
{
    char padded_name[PROJECT_NAME_BYTES] = {0};
    if (name) strncpy(padded_name, name, PROJECT_NAME_BYTES - 1);
    const uint16_t reserved = 0;

    memset(encoded, 0, PROJECT_HEADER_BYTES);
    tlv_writer_t w;
    tlv_writer_init(&w, encoded, PROJECT_HEADER_BYTES);
    tlv_put_u32(&w, PROJECT_MAGIC);
    tlv_put_u16(&w, PROJECT_FMT_VERSION);
    tlv_put_u16(&w, reserved);
    tlv_put_bytes(&w, padded_name, PROJECT_NAME_BYTES);
    tlv_put_u32(&w, (uint32_t)payload_len);
    tlv_put_u32(&w, project_crc32(payload, payload_len));
}

static bool decode_header(const uint8_t encoded[PROJECT_HEADER_BYTES], project_header_t *header)
{
    uint16_t reserved = 0;
    tlv_reader_t r;
    tlv_reader_init(&r, encoded, PROJECT_HEADER_BYTES);
    return tlv_get_u32(&r, &header->magic)
        && tlv_get_u16(&r, &header->fmt_version)
        && tlv_get_u16(&r, &reserved)
        && tlv_get_bytes(&r, header->name, PROJECT_NAME_BYTES)
        && tlv_get_u32(&r, &header->payload_len)
        && tlv_get_u32(&r, &header->payload_crc);
}

static bool format_is_supported(const project_header_t *header)
{
    return header->magic == PROJECT_MAGIC && header->fmt_version <= PROJECT_FMT_VERSION;
}

static bool payload_len_is_valid(size_t payload_len)
{
    return payload_len > 0 && payload_len <= MAX_PAYLOAD_BYTES;
}

static bool decode_valid_header(const uint8_t encoded[PROJECT_HEADER_BYTES],
                                project_header_t *header)
{
    return decode_header(encoded, header) && format_is_supported(header)
        && payload_len_is_valid(header->payload_len);
}

static bool write_sync_and_close(FILE *f, const uint8_t header[PROJECT_HEADER_BYTES],
                                 const uint8_t *payload, size_t payload_len)
{
    bool written = fwrite(header, 1, PROJECT_HEADER_BYTES, f) == PROJECT_HEADER_BYTES
                && fwrite(payload, 1, payload_len, f) == payload_len
                && fflush(f) == 0
                && fsync(fileno(f)) == 0;
    bool closed = fclose(f) == 0;
    return written && closed;
}

static bool unlink_target_then_rename(const char *source_path, const char *target_path)
{
    unlink(target_path);
    return rename(source_path, target_path) == 0;
}

bool project_store_write(uint8_t slot, const char *name,
                         const uint8_t *payload, size_t payload_len)
{
    if (!slot_is_accessible(slot) || !payload || !payload_len_is_valid(payload_len))
        return false;

    uint8_t header[PROJECT_HEADER_BYTES];
    encode_header(name, payload, payload_len, header);

    char temp_path[SLOT_PATH_BYTES], final_path[SLOT_PATH_BYTES];
    format_slot_path(slot, TEMP_EXTENSION, temp_path);
    format_slot_path(slot, SLOT_EXTENSION, final_path);

    FILE *f = fopen(temp_path, "wb");
    if (!f) { ESP_LOGE(TAG, "open %s failed", temp_path); return false; }
    if (!write_sync_and_close(f, header, payload, payload_len)) {
        unlink(temp_path);
        ESP_LOGE(TAG, "write slot %u failed", slot);
        return false;
    }

    if (!unlink_target_then_rename(temp_path, final_path)) {
        unlink(temp_path);
        ESP_LOGE(TAG, "rename slot %u failed", slot);
        return false;
    }
    return true;
}

static bool read_encoded_header(FILE *f, uint8_t encoded[PROJECT_HEADER_BYTES])
{
    return fread(encoded, 1, PROJECT_HEADER_BYTES, f) == PROJECT_HEADER_BYTES;
}

static bool read_verified_payload(FILE *f, const project_header_t *header, uint8_t *payload)
{
    return fread(payload, 1, header->payload_len, f) == header->payload_len
        && project_crc32(payload, header->payload_len) == header->payload_crc;
}

typedef enum { LOAD_PAYLOAD_ONLY, LOAD_HEADER_AND_PAYLOAD } slot_load_extent_t;

static bool load_slot(uint8_t slot, slot_load_extent_t extent,
                      uint8_t **malloced, size_t *malloced_len,
                      char name_out[PROJECT_NAME_BYTES])
{
    if (!slot_is_accessible(slot) || !malloced)
        return false;

    FILE *f = open_slot(slot);
    if (!f) return false;

    uint8_t encoded_header[PROJECT_HEADER_BYTES];
    project_header_t header = {0};
    const size_t payload_offset = extent == LOAD_HEADER_AND_PAYLOAD ? PROJECT_HEADER_BYTES : 0;
    uint8_t *buf = NULL;
    if (read_encoded_header(f, encoded_header) && decode_valid_header(encoded_header, &header))
        buf = heap_caps_malloc(payload_offset + header.payload_len, MALLOC_CAP_SPIRAM);
    bool verified = buf && read_verified_payload(f, &header, buf + payload_offset);
    fclose(f);

    if (!verified) {
        free(buf);
        ESP_LOGW(TAG, "slot %u invalid/corrupt - refused", slot);
        return false;
    }
    memcpy(buf, encoded_header, payload_offset);
    *malloced = buf;
    if (malloced_len) *malloced_len = payload_offset + header.payload_len;
    if (name_out) memcpy(name_out, header.name, PROJECT_NAME_BYTES);
    return true;
}

bool project_store_read_payload(uint8_t slot, uint8_t **malloced_payload, size_t *payload_len,
                                char name_out[PROJECT_NAME_BYTES])
{
    return load_slot(slot, LOAD_PAYLOAD_ONLY, malloced_payload, payload_len, name_out);
}

bool project_store_read_image(uint8_t slot, uint8_t **malloced_image, size_t *image_len,
                              char name_out[PROJECT_NAME_BYTES])
{
    return load_slot(slot, LOAD_HEADER_AND_PAYLOAD, malloced_image, image_len, name_out);
}

bool project_store_check_image(const uint8_t *image, size_t image_len,
                               const uint8_t **payload_in_image, size_t *payload_len,
                               char name_out[PROJECT_NAME_BYTES])
{
    if (!image || !payload_in_image || !payload_len || image_len < PROJECT_HEADER_BYTES)
        return false;

    const uint8_t *payload = image + PROJECT_HEADER_BYTES;
    project_header_t header = {0};
    if (!decode_valid_header(image, &header)
        || image_len != PROJECT_HEADER_BYTES + (size_t)header.payload_len
        || project_crc32(payload, header.payload_len) != header.payload_crc)
        return false;

    *payload_in_image = payload;
    *payload_len      = header.payload_len;
    if (name_out) memcpy(name_out, header.name, PROJECT_NAME_BYTES);
    return true;
}

static long file_size(FILE *f)
{
    return fseek(f, 0, SEEK_END) == 0 ? ftell(f) : 0;
}

bool project_store_slot_info(uint8_t slot, project_slot_info_t *info)
{
    if (!slot_is_accessible(slot) || !info)
        return false;

    FILE *f = open_slot(slot);
    if (!f) {
        info->used = false;
        return true;
    }

    uint8_t encoded_header[PROJECT_HEADER_BYTES];
    project_header_t header = {0};
    bool header_read = read_encoded_header(f, encoded_header)
                    && decode_header(encoded_header, &header);
    long size_bytes = header_read ? file_size(f) : 0;
    fclose(f);

    info->used = true;
    if (header_read && format_is_supported(&header)) {
        memcpy(info->name, header.name, PROJECT_NAME_BYTES);
        info->fmt_version = header.fmt_version;
        info->size_bytes = (uint32_t)size_bytes;
    } else {
        strncpy(info->name, PROJECT_NAME_CORRUPT, PROJECT_NAME_BYTES - 1);
        info->name[PROJECT_NAME_BYTES - 1] = '\0';
        info->fmt_version = 0;
        info->size_bytes = 0;
    }
    return true;
}

bool project_store_delete(uint8_t slot)
{
    if (!slot_is_accessible(slot))
        return false;

    char path[SLOT_PATH_BYTES];
    format_slot_path(slot, SLOT_EXTENSION, path);
    bool deleted = unlink(path) == 0;
    return deleted || access(path, F_OK) != 0;
}

bool project_store_rename(uint8_t slot, const char *new_name)
{
    if (!slot_is_accessible(slot) || !new_name)
        return false;

    uint8_t *payload = NULL;
    size_t payload_len = 0;
    if (!project_store_read_payload(slot, &payload, &payload_len, NULL)) {
        return false;
    }

    bool renamed = project_store_write(slot, new_name, payload, payload_len);
    free(payload);
    return renamed;
}

void project_store_cleanup_tmp(void)
{
    if (!project_fs_ok())
        return;

    for (uint8_t slot = 0; slot < CONFIG_SYNTH_PROJECT_MAX_SLOTS; slot++) {
        char temp_path[SLOT_PATH_BYTES];
        format_slot_path(slot, TEMP_EXTENSION, temp_path);
        unlink(temp_path);
    }
}

#if CONFIG_SYNTH_PROJECT_SELFTEST

static bool tlv_section_survives_round_trip(tlv_writer_t *w)
{
    const uint32_t tag_in = 0x54534554u;
    const uint8_t  version_in = 3;
    const uint8_t  u8_in = 200;
    const int16_t  i16_in = -1234;
    const float    f32_in = 0.5f;
    const uint32_t u32_in = 0xDEADBEEFu;

    size_t section = tlv_begin_section(w, tag_in, version_in);
    tlv_put_u8(w, u8_in);
    tlv_put_i16(w, i16_in);
    tlv_put_f32(w, f32_in);
    tlv_put_u32(w, u32_in);
    tlv_end_section(w, section);
    if (w->err) return false;

    tlv_reader_t r, body;
    tlv_reader_init(&r, w->buf, w->len);
    uint32_t tag, u32;
    uint8_t version, u8;
    int16_t i16;
    float f32;
    return tlv_next_section(&r, &tag, &version, &body)
        && tag == tag_in && version == version_in
        && tlv_get_u8(&body, &u8) && u8 == u8_in
        && tlv_get_i16(&body, &i16) && i16 == i16_in
        && tlv_get_f32(&body, &f32) && f32 == f32_in
        && tlv_get_u32(&body, &u32) && u32 == u32_in;
}

static bool free_slot_survives_round_trip(uint8_t slot, const uint8_t *payload, size_t payload_len)
{
    static const char name_in[] = "selftest";
    uint8_t *read_back = NULL;
    size_t read_back_len = 0;
    char name[PROJECT_NAME_BYTES];
    bool same = project_store_write(slot, name_in, payload, payload_len)
             && project_store_read_payload(slot, &read_back, &read_back_len, name)
             && read_back_len == payload_len && memcmp(read_back, payload, payload_len) == 0
             && strcmp(name, name_in) == 0;
    free(read_back);
    return same;
}

void project_store_selftest(void)
{
    uint8_t buf[128];
    tlv_writer_t w;
    tlv_writer_init(&w, buf, sizeof buf);
    bool pass = tlv_section_survives_round_trip(&w);

    const uint8_t last_slot = CONFIG_SYNTH_PROJECT_MAX_SLOTS - 1;
    project_slot_info_t info;
    if (project_store_slot_info(last_slot, &info) && info.used) {
        ESP_LOGW(TAG, "SELFTEST SKIPPED (slot P%02u in use)", (unsigned)last_slot);
        return;
    }
    pass = pass && free_slot_survives_round_trip(last_slot, buf, w.len);
    project_store_delete(last_slot);

    ESP_LOGI(TAG, "SELFTEST %s", pass ? "PASS" : "FAIL");
}
#endif

#else

bool project_store_slot_info(uint8_t slot, project_slot_info_t *info)
{ (void)slot; (void)info; return false; }

bool project_store_write(uint8_t slot, const char *name,
                         const uint8_t *payload, size_t payload_len)
{ (void)slot; (void)name; (void)payload; (void)payload_len; return false; }

bool project_store_read_payload(uint8_t slot, uint8_t **malloced_payload, size_t *payload_len,
                                char name_out[PROJECT_NAME_BYTES])
{ (void)slot; (void)malloced_payload; (void)payload_len; (void)name_out; return false; }

bool project_store_read_image(uint8_t slot, uint8_t **malloced_image, size_t *image_len,
                              char name_out[PROJECT_NAME_BYTES])
{ (void)slot; (void)malloced_image; (void)image_len; (void)name_out; return false; }

bool project_store_check_image(const uint8_t *image, size_t image_len,
                               const uint8_t **payload_in_image, size_t *payload_len,
                               char name_out[PROJECT_NAME_BYTES])
{
    (void)image; (void)image_len; (void)payload_in_image; (void)payload_len; (void)name_out;
    return false;
}

bool project_store_delete(uint8_t slot)
{ (void)slot; return false; }

bool project_store_rename(uint8_t slot, const char *new_name)
{ (void)slot; (void)new_name; return false; }

void project_store_cleanup_tmp(void)
{ }

#if CONFIG_SYNTH_PROJECT_SELFTEST
void project_store_selftest(void)
{ }
#endif

#endif

static const char *after_last_separator(const char *path)
{
    const char *filename = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\') filename = p + 1;
    }
    return filename;
}

static size_t length_without_amp_extension(const char *filename)
{
    static const char extension[] = ".amp";
    const size_t extension_len = sizeof(extension) - 1;
    size_t len = strlen(filename);
    bool has_extension = len >= extension_len
                      && strcasecmp(filename + len - extension_len, extension) == 0;
    return has_extension ? len - extension_len : len;
}

static char to_project_name_char(char c)
{
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    return strchr(PROJECT_NAME_CHARS, c) ? c : ' ';
}

void project_store_name_from_filename(const char *path, char name_out[PROJECT_NAME_BYTES])
{
    const char *filename = path ? after_last_separator(path) : "";
    const size_t filename_len = length_without_amp_extension(filename);

    size_t name_len = 0;
    for (size_t i = 0; i < filename_len && name_len < PROJECT_NAME_BYTES - 1; i++) {
        char c = to_project_name_char(filename[i]);
        bool leading_or_repeated_space = c == ' ' && (name_len == 0 || name_out[name_len - 1] == ' ');
        if (!leading_or_repeated_space) name_out[name_len++] = c;
    }
    while (name_len > 0 && name_out[name_len - 1] == ' ') name_len--;
    name_out[name_len] = '\0';

    if (name_len == 0) strcpy(name_out, "IMPORT");
}

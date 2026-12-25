#include "project_tlv.h"
#include "esp_rom_crc.h"
#include <string.h>

typedef uint32_t section_len_t;
typedef uint16_t block_len_t;

static void store_le16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
}

static void store_le32(uint8_t *dst, uint32_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
    dst[2] = (uint8_t)(value >> 16);
    dst[3] = (uint8_t)(value >> 24);
}

static uint16_t load_le16(const uint8_t *src)
{
    return (uint16_t)(src[0] | (src[1] << 8));
}

static uint32_t load_le32(const uint8_t *src)
{
    return (uint32_t)src[0] | ((uint32_t)src[1] << 8)
         | ((uint32_t)src[2] << 16) | ((uint32_t)src[3] << 24);
}

void tlv_writer_init(tlv_writer_t *w, uint8_t *buf, size_t cap)
{
    w->buf = buf;
    w->cap = cap;
    w->len = 0;
    w->err = (buf == NULL);
}

static size_t free_space(const tlv_writer_t *w)
{
    return w->cap - w->len;
}

static bool append(tlv_writer_t *w, const uint8_t *bytes, size_t count)
{
    if (w->err || count > free_space(w)) { w->err = true; return false; }
    memcpy(w->buf + w->len, bytes, count);
    w->len += count;
    return true;
}

bool tlv_put_u8(tlv_writer_t *w, uint8_t value) { return append(w, &value, 1); }

bool tlv_put_u16(tlv_writer_t *w, uint16_t value)
{
    uint8_t bytes[sizeof(value)];
    store_le16(bytes, value);
    return append(w, bytes, sizeof(bytes));
}

bool tlv_put_u32(tlv_writer_t *w, uint32_t value)
{
    uint8_t bytes[sizeof(value)];
    store_le32(bytes, value);
    return append(w, bytes, sizeof(bytes));
}

bool tlv_put_i8(tlv_writer_t *w, int8_t value)   { return tlv_put_u8(w, (uint8_t)value); }
bool tlv_put_i16(tlv_writer_t *w, int16_t value) { return tlv_put_u16(w, (uint16_t)value); }

bool tlv_put_f32(tlv_writer_t *w, float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return tlv_put_u32(w, bits);
}

bool tlv_put_bytes(tlv_writer_t *w, const void *bytes, size_t count)
{
    return append(w, (const uint8_t *)bytes, count);
}

size_t tlv_begin_section(tlv_writer_t *w, uint32_t tag, uint8_t version)
{
    tlv_put_u32(w, tag);
    tlv_put_u8(w, version);
    size_t len_field_offset = w->len;
    tlv_put_u32(w, 0);
    return len_field_offset;
}

bool tlv_end_section(tlv_writer_t *w, size_t len_field_offset)
{
    if (w->err) return false;
    size_t body_len = w->len - len_field_offset - sizeof(section_len_t);
    store_le32(w->buf + len_field_offset, (section_len_t)body_len);
    return true;
}

size_t tlv_begin_block(tlv_writer_t *w)
{
    size_t len_field_offset = w->len;
    tlv_put_u16(w, 0);
    return len_field_offset;
}

bool tlv_end_block(tlv_writer_t *w, size_t len_field_offset)
{
    if (w->err) return false;
    size_t body_len = w->len - len_field_offset - sizeof(block_len_t);
    if (body_len > UINT16_MAX) { w->err = true; return false; }
    store_le16(w->buf + len_field_offset, (block_len_t)body_len);
    return true;
}

void tlv_reader_init(tlv_reader_t *r, const uint8_t *buf, size_t len)
{
    r->buf = buf;
    r->len = len;
    r->pos = 0;
    r->err = (buf == NULL);
}

static size_t unread(const tlv_reader_t *r)
{
    return r->len - r->pos;
}

static bool take(tlv_reader_t *r, uint8_t *bytes, size_t count)
{
    if (r->err || count > unread(r)) { r->err = true; return false; }
    memcpy(bytes, r->buf + r->pos, count);
    r->pos += count;
    return true;
}

static tlv_reader_t take_sub_reader(tlv_reader_t *r, size_t count)
{
    tlv_reader_t sub;
    tlv_reader_init(&sub, r->buf + r->pos, count);
    r->pos += count;
    return sub;
}

bool tlv_get_u8(tlv_reader_t *r, uint8_t *value) { return take(r, value, 1); }

bool tlv_get_u16(tlv_reader_t *r, uint16_t *value)
{
    uint8_t bytes[sizeof(*value)];
    if (!take(r, bytes, sizeof(bytes))) return false;
    *value = load_le16(bytes);
    return true;
}

bool tlv_get_u32(tlv_reader_t *r, uint32_t *value)
{
    uint8_t bytes[sizeof(*value)];
    if (!take(r, bytes, sizeof(bytes))) return false;
    *value = load_le32(bytes);
    return true;
}

bool tlv_get_i8(tlv_reader_t *r, int8_t *value)   { return tlv_get_u8(r, (uint8_t *)value); }
bool tlv_get_i16(tlv_reader_t *r, int16_t *value) { return tlv_get_u16(r, (uint16_t *)value); }

bool tlv_get_f32(tlv_reader_t *r, float *value)
{
    uint32_t bits;
    if (!tlv_get_u32(r, &bits)) return false;
    memcpy(value, &bits, sizeof(bits));
    return true;
}

bool tlv_get_bool(tlv_reader_t *r, bool *value)
{
    uint8_t byte;
    if (!take(r, &byte, 1)) return false;
    *value = byte != 0;
    return true;
}

bool tlv_get_bytes(tlv_reader_t *r, void *bytes, size_t count)
{
    return take(r, (uint8_t *)bytes, count);
}

void tlv_get_block(tlv_reader_t *r, tlv_reader_t *block)
{
    *block = (tlv_reader_t){ .buf = r->buf };
    if (r->err || unread(r) < sizeof(block_len_t)) return;
    block_len_t stored_len = 0;
    (void)tlv_get_u16(r, &stored_len);
    size_t len_in_file = stored_len > unread(r) ? unread(r) : stored_len;
    *block = take_sub_reader(r, len_in_file);
}

bool tlv_next_section(tlv_reader_t *r, uint32_t *tag, uint8_t *version,
                      tlv_reader_t *body)
{
    if (r->err || r->pos >= r->len) return false;
    uint32_t section_tag;
    uint8_t section_version;
    section_len_t body_len;
    if (!tlv_get_u32(r, &section_tag) || !tlv_get_u8(r, &section_version)
        || !tlv_get_u32(r, &body_len))
        return false;
    if (body_len > unread(r)) { r->err = true; return false; }
    *body = take_sub_reader(r, body_len);
    *tag = section_tag;
    *version = section_version;
    return true;
}

uint32_t project_crc32(const void *data, size_t len)
{
    return esp_rom_crc32_le(0, (const uint8_t *)data, len);
}

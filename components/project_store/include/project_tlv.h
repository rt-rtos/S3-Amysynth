#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef struct {
    uint8_t *buf;
    size_t cap, len;
    bool err;
} tlv_writer_t;

typedef struct {
    const uint8_t *buf;
    size_t len, pos;
    bool err;
} tlv_reader_t;

void tlv_writer_init(tlv_writer_t *w, uint8_t *buf, size_t cap);
bool tlv_put_u8(tlv_writer_t *w, uint8_t value);
bool tlv_put_u16(tlv_writer_t *w, uint16_t value);
bool tlv_put_u32(tlv_writer_t *w, uint32_t value);
bool tlv_put_i8(tlv_writer_t *w, int8_t value);
bool tlv_put_i16(tlv_writer_t *w, int16_t value);
bool tlv_put_f32(tlv_writer_t *w, float value);
bool tlv_put_bytes(tlv_writer_t *w, const void *bytes, size_t count);
size_t tlv_begin_section(tlv_writer_t *w, uint32_t tag, uint8_t version);
bool   tlv_end_section(tlv_writer_t *w, size_t len_field_offset);
size_t tlv_begin_block(tlv_writer_t *w);
bool   tlv_end_block(tlv_writer_t *w, size_t len_field_offset);

/* Older files end early: a failed get must leave *value alone, and a missing block must read as empty. */
void tlv_reader_init(tlv_reader_t *r, const uint8_t *buf, size_t len);
bool tlv_get_u8(tlv_reader_t *r, uint8_t *value);
bool tlv_get_u16(tlv_reader_t *r, uint16_t *value);
bool tlv_get_u32(tlv_reader_t *r, uint32_t *value);
bool tlv_get_i8(tlv_reader_t *r, int8_t *value);
bool tlv_get_i16(tlv_reader_t *r, int16_t *value);
bool tlv_get_f32(tlv_reader_t *r, float *value);
bool tlv_get_bool(tlv_reader_t *r, bool *value);
bool tlv_get_bytes(tlv_reader_t *r, void *bytes, size_t count);
void tlv_get_block(tlv_reader_t *r, tlv_reader_t *block);
bool tlv_next_section(tlv_reader_t *r, uint32_t *tag, uint8_t *version,
                      tlv_reader_t *body);

uint32_t project_crc32(const void *data, size_t len);

#ifdef __cplusplus
}
#endif

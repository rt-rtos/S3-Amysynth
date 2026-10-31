#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* TLV (Tag-Length-Value) container primitives for serializing project state.
 * Encoding: little-endian throughout.
 * Section format: {tag u32, version u8, length u32, payload}.
 * All integers written/read via explicit byte shifts (no unaligned pointer casts).
 * Floats via memcpy to/from uint32_t then the u32 path.
 *
 * Format policy: append-only records, no migration code.
 * - Every serialized struct is a length-prefixed block (tlv_begin_block /
 *   tlv_get_block). A new field goes at the END of the block that owns it,
 *   in writer and reader alike, with no version bump: an older file reads
 *   the block short and the field keeps the parser's seed, a newer file's
 *   unknown trailing fields are skipped by the block length.
 * - The seed is the owner's <module>_defaults() value: plain constants,
 *   part of the format, never CONFIG_* and never live state, so a file
 *   loads the same on every build. Boot state = _defaults() plus the
 *   Kconfig overlay applied in the module's init; a new field's fallback
 *   equals its Kconfig default line if one overlays it, and enabled flags
 *   fall back to off.
 * - A section version is bumped only for a reshape: reorder, removal, enum
 *   remap, type or fixed-array-length change. A reshaped optional section
 *   is skipped on load and reported on the Projects status cell; a reshaped
 *   GLOB or LAYR refuses the file. No `if (ver >= N)` gates, no field remaps.
 * - Corrupt or foreign data is rejected, clamped or defaulted, never a crash.
 * - Every change is mirrored in templates/amp_codec.py; the build's drift
 *   check enforces versions, not field order.
 */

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

/* Writer API */
void tlv_writer_init(tlv_writer_t *w, uint8_t *buf, size_t cap);
bool tlv_put_u8(tlv_writer_t *w, uint8_t v);
bool tlv_put_u16(tlv_writer_t *w, uint16_t v);
bool tlv_put_u32(tlv_writer_t *w, uint32_t v);
bool tlv_put_i8(tlv_writer_t *w, int8_t v);
bool tlv_put_i16(tlv_writer_t *w, int16_t v);
bool tlv_put_f32(tlv_writer_t *w, float v);
bool tlv_put_bytes(tlv_writer_t *w, const void *p, size_t n);
size_t tlv_begin_section(tlv_writer_t *w, uint32_t tag, uint8_t version);
bool   tlv_end_section(tlv_writer_t *w, size_t handle);
/* Anonymous length-bounded record inside a section: {len u16, payload}.
 * begin returns a handle for end; end patches the length and sets w->err
 * if the payload exceeds 0xFFFF. */
size_t tlv_begin_block(tlv_writer_t *w);
bool   tlv_end_block(tlv_writer_t *w, size_t handle);

/* Reader API. Every tlv_get_* writes its output only on success: a failed
 * read leaves it untouched. A failed read sets r->err, and every later read
 * from r fails too. */
void tlv_reader_init(tlv_reader_t *r, const uint8_t *buf, size_t len);
bool tlv_get_u8(tlv_reader_t *r, uint8_t *v);
bool tlv_get_u16(tlv_reader_t *r, uint16_t *v);
bool tlv_get_u32(tlv_reader_t *r, uint32_t *v);
bool tlv_get_i8(tlv_reader_t *r, int8_t *v);
bool tlv_get_i16(tlv_reader_t *r, int16_t *v);
bool tlv_get_f32(tlv_reader_t *r, float *v);
/* Reads a u8; *v = (byte != 0). */
bool tlv_get_bool(tlv_reader_t *r, bool *v);
bool tlv_get_bytes(tlv_reader_t *r, void *p, size_t n);
/* Opens the next block of r as a bounded sub-reader and advances r past it.
 * Fewer than 2 bytes left in r (the record did not exist when the file was
 * written), or r already failed: blk is an empty reader and r is unchanged.
 * A length larger than what r has left is clamped to it (a truncated record
 * reads short). Never fails; every read from an empty or exhausted blk
 * returns false and leaves its output untouched. */
void tlv_get_block(tlv_reader_t *r, tlv_reader_t *blk);
/* Iterate sections: fills tag/version and a bounded sub-reader over the
 * section payload; advances the outer reader past it. False at end/error. */
bool tlv_next_section(tlv_reader_t *r, uint32_t *tag, uint8_t *version,
                      tlv_reader_t *body);

/* CRC checksum */
uint32_t project_crc32(const void *p, size_t n);

#ifdef __cplusplus
}
#endif

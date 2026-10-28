#pragma once

/* ── External control module wire protocol ─────────────────────────────────
 * Shared by the synth and the control module. A frame on the wire is
 *   COBS( type(1) | payload(n) | crc8(1) ) 0x00
 * with CRC8 poly 0x07, init 0x00, over type + payload, and n at most
 * EXT_PROTO_PAYLOAD_MAX. Multi-byte fields are little-endian; payloads are
 * packed and unpacked field by field, strings fixed-width and zero-padded on
 * the wire, NUL-terminated after unpack.
 *
 * Up (module -> synth): HELLO, HB, INPUT. Down (synth -> module): CTX.
 *
 * Contract: plain C, no allocation, no static state. Every function is
 * reentrant; a decoder instance belongs to one reader at a time. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EXT_PROTO_VERSION      1
#define EXT_PROTO_PAYLOAD_MAX  200
/* type + payload + crc, then COBS adds one code byte per 254 data bytes plus
 * the leading one, then the delimiter. */
#define EXT_PROTO_RAW_MAX      (EXT_PROTO_PAYLOAD_MAX + 2)
#define EXT_PROTO_FRAME_MAX    (EXT_PROTO_RAW_MAX + EXT_PROTO_RAW_MAX / 254 + 1 + 1)

enum {
    EXT_MSG_HELLO = 0x01,
    EXT_MSG_HB    = 0x02,
    EXT_MSG_INPUT = 0x03,
    EXT_MSG_CTX   = 0x81,
    /* 0x82 AMY and 0x83 APP are reserved. */
};

typedef struct { uint8_t proto_ver, n_enc, n_btn, n_sel, n_pot; } ext_hello_t;
typedef struct { uint16_t seq; } ext_hb_t;

enum { EXT_IN_ENC = 0, EXT_IN_BTN = 1 };
/* value: ENC = signed detents (clamped to int8), BTN = 1 down / 0 up.
 * Button indices: 0-3 panel buttons, 4 encoder A push, 5 encoder B push. */
typedef struct { uint8_t kind, index; int8_t value; } ext_input_item_t;
#define EXT_INPUT_MAX 16
typedef struct { uint8_t count; ext_input_item_t items[EXT_INPUT_MAX]; } ext_input_t;

#define EXT_SLOT_MAX 4
enum { EXT_SLOT_HAS = 1, EXT_SLOT_HAS2 = 2 };
typedef struct { char label[4]; char text[5]; char text2[5]; uint8_t flags; } ext_ctx_slot_t;
typedef struct {
    char view[8];        /* short view name, module prints it verbatim */
    char target[12];     /* e.g. the mixer row name */
    uint8_t n_slots;     /* 0..EXT_SLOT_MAX */
    int8_t  selected;    /* -1 none */
    ext_ctx_slot_t slots[EXT_SLOT_MAX];
} ext_ctx_t;

/* Frame `payload[0..len)` under `type` into `out`. Returns the bytes written,
 * delimiter included, or 0 when `cap` is too small or len exceeds
 * EXT_PROTO_PAYLOAD_MAX. */
size_t ext_proto_encode(uint8_t type, const uint8_t *payload, size_t len,
                        uint8_t *out, size_t cap);

/* Pack: payload bytes written, 0 when `cap` is too small. Unpack: false on a
 * payload shorter than its fields or longer than EXT_PROTO_PAYLOAD_MAX;
 * counts are clamped to the array sizes and a CTX selection outside the
 * slots reads as -1. */
size_t ext_proto_pack_hello(const ext_hello_t *m, uint8_t *out, size_t cap);
size_t ext_proto_pack_hb(const ext_hb_t *m, uint8_t *out, size_t cap);
size_t ext_proto_pack_input(const ext_input_t *m, uint8_t *out, size_t cap);
size_t ext_proto_pack_ctx(const ext_ctx_t *m, uint8_t *out, size_t cap);
bool   ext_proto_unpack_hello(const uint8_t *p, size_t len, ext_hello_t *m);
bool   ext_proto_unpack_hb(const uint8_t *p, size_t len, ext_hb_t *m);
bool   ext_proto_unpack_input(const uint8_t *p, size_t len, ext_input_t *m);
bool   ext_proto_unpack_ctx(const uint8_t *p, size_t len, ext_ctx_t *m);

/* Byte-stream decoder. buf holds the encoded bytes since the last delimiter. */
typedef struct {
    uint8_t buf[EXT_PROTO_FRAME_MAX];
    size_t  len;
    bool    overflow;
} ext_proto_decoder_t;

void ext_proto_decoder_init(ext_proto_decoder_t *d);
/* Feed one received byte. Returns true once per complete, CRC-valid frame,
 * with its type, its payload in `payload` (the caller's buffer of
 * EXT_PROTO_PAYLOAD_MAX bytes) and the payload length in `len`. A bad CRC or
 * an overlong frame is dropped silently; decoding resumes after the next
 * delimiter. */
bool ext_proto_decoder_feed(ext_proto_decoder_t *d, uint8_t byte,
                            uint8_t *type, uint8_t *payload, size_t *len);

#ifdef __cplusplus
}
#endif

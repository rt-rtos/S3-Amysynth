#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EXT_PROTO_VERSION          1

#define EXT_PROTO_TYPE_BYTES       1
#define EXT_PROTO_PAYLOAD_MAX      200
#define EXT_PROTO_CRC_BYTES        1
#define EXT_PROTO_DELIMITER_BYTES  1

#define EXT_PROTO_HELLO_BYTES      5
#define EXT_PROTO_HEARTBEAT_BYTES  2

#define EXT_PROTO_COBS_RUN_MAX     254
#define EXT_PROTO_RAW_MAX     (EXT_PROTO_TYPE_BYTES + EXT_PROTO_PAYLOAD_MAX + EXT_PROTO_CRC_BYTES)
#define EXT_PROTO_ENCODED_MAX (EXT_PROTO_RAW_MAX + EXT_PROTO_RAW_MAX / EXT_PROTO_COBS_RUN_MAX + 1)
#define EXT_PROTO_FRAME_MAX   (EXT_PROTO_ENCODED_MAX + EXT_PROTO_DELIMITER_BYTES)

#define EXT_PROTO_PEER_SILENCE_MAX_MS  1000
#define EXT_PROTO_HEARTBEAT_PERIOD_MS  200
#define EXT_PROTO_SCREEN_KEEPALIVE_MS  500

enum {
    EXT_MSG_HELLO     = 0x01,
    EXT_MSG_HEARTBEAT = 0x02,
    EXT_MSG_INPUT     = 0x03,
    EXT_MSG_SCREEN    = 0x81,
};

enum {
    EXT_ENCODER_A = 0,
    EXT_ENCODER_B = 1,
    EXT_ENCODER_COUNT
};

enum {
    EXT_BUTTON_1 = 0,
    EXT_BUTTON_2 = 1,
    EXT_BUTTON_3 = 2,
    EXT_BUTTON_4 = 3,
    EXT_BUTTON_ENCODER_A = 4,
    EXT_BUTTON_ENCODER_B = 5,
    EXT_BUTTON_COUNT
};

typedef struct {
    uint8_t proto_version;
    uint8_t encoder_count;
    uint8_t button_count;
    uint8_t selector_count;
    uint8_t pot_count;
} ext_hello_t;

typedef struct { uint16_t sequence; } ext_heartbeat_t;

enum {
    EXT_INPUT_ENCODER_DETENTS = 0,
    EXT_INPUT_BUTTON_EDGE     = 1,
};
typedef struct { uint8_t kind, index; int8_t value; } ext_input_item_t;
#define EXT_INPUT_MAX 16
typedef struct { uint8_t count; ext_input_item_t items[EXT_INPUT_MAX]; } ext_input_t;

#define EXT_SLOT_MAX  4
#define EXT_SLOT_NONE (-1)
enum { EXT_SLOT_HAS_ENCODER_A_VALUE = 1, EXT_SLOT_HAS_ENCODER_B_VALUE = 2 };
#define EXT_SLOT_LABEL_SIZE   4
#define EXT_SLOT_VALUE_SIZE   5
#define EXT_VIEW_NAME_SIZE    8
#define EXT_TARGET_NAME_SIZE  12
typedef struct {
    char    label[EXT_SLOT_LABEL_SIZE];
    char    encoder_a_value[EXT_SLOT_VALUE_SIZE];
    char    encoder_b_value[EXT_SLOT_VALUE_SIZE];
    uint8_t flags;
} ext_screen_slot_t;
typedef struct {
    char view[EXT_VIEW_NAME_SIZE];
    char target[EXT_TARGET_NAME_SIZE];
    uint8_t slot_count;
    int8_t  selected;
    ext_screen_slot_t slots[EXT_SLOT_MAX];
} ext_screen_t;

size_t ext_proto_encode(uint8_t type, const uint8_t *payload, size_t payload_len,
                        uint8_t *frame, size_t capacity);

size_t ext_proto_pack_hello(const ext_hello_t *hello, uint8_t *payload, size_t capacity);
size_t ext_proto_pack_heartbeat(const ext_heartbeat_t *heartbeat, uint8_t *payload, size_t capacity);
size_t ext_proto_pack_input(const ext_input_t *input, uint8_t *payload, size_t capacity);
size_t ext_proto_pack_screen(const ext_screen_t *screen, uint8_t *payload, size_t capacity);
bool   ext_proto_unpack_hello(const uint8_t *payload, size_t len, ext_hello_t *hello);
bool   ext_proto_unpack_heartbeat(const uint8_t *payload, size_t len, ext_heartbeat_t *heartbeat);
bool   ext_proto_unpack_input(const uint8_t *payload, size_t len, ext_input_t *input);
bool   ext_proto_unpack_screen(const uint8_t *payload, size_t len, ext_screen_t *screen);

typedef struct {
    uint8_t encoded[EXT_PROTO_FRAME_MAX];
    size_t  encoded_len;
    bool    overflow;
} ext_proto_decoder_t;

void ext_proto_decoder_init(ext_proto_decoder_t *decoder);
bool ext_proto_decoder_feed(ext_proto_decoder_t *decoder, uint8_t byte, uint8_t *type,
                            uint8_t payload[EXT_PROTO_PAYLOAD_MAX], size_t *payload_len);

#ifdef __cplusplus
}
#endif

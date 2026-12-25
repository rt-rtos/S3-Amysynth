#include <string.h>

#include "ext_ctrl_proto.h"

#define DELIMITER          0x00u
#define COBS_CODE_BYTES    1u
#define FULL_BLOCK_CODE    (EXT_PROTO_COBS_RUN_MAX + 1u)
#define EMPTY_FRAME_BYTES  (COBS_CODE_BYTES + EXT_PROTO_DELIMITER_BYTES)
#define ENVELOPE_BYTES     (EXT_PROTO_TYPE_BYTES + EXT_PROTO_CRC_BYTES)
#define CRC8_POLY          0x07u

#define FIELD_BYTES(type, field) sizeof(((type *)0)->field)

#define INPUT_COUNT_BYTES  1u
#define INPUT_ITEM_BYTES   3u
#define INPUT_BYTES(count) (INPUT_COUNT_BYTES + (size_t)(count) * INPUT_ITEM_BYTES)
#define SCREEN_SLOT_BYTES  (FIELD_BYTES(ext_screen_slot_t, label) + FIELD_BYTES(ext_screen_slot_t, encoder_a_value) \
                            + FIELD_BYTES(ext_screen_slot_t, encoder_b_value) + FIELD_BYTES(ext_screen_slot_t, flags))
#define SCREEN_BYTES       (FIELD_BYTES(ext_screen_t, view) + FIELD_BYTES(ext_screen_t, target) \
                            + FIELD_BYTES(ext_screen_t, slot_count) + FIELD_BYTES(ext_screen_t, selected) \
                            + EXT_SLOT_MAX * SCREEN_SLOT_BYTES)

_Static_assert(INPUT_BYTES(EXT_INPUT_MAX) <= EXT_PROTO_PAYLOAD_MAX, "a full INPUT fits one frame");
_Static_assert(SCREEN_BYTES <= EXT_PROTO_PAYLOAD_MAX, "a screen fits one frame");
_Static_assert(EXT_PROTO_HEARTBEAT_PERIOD_MS < EXT_PROTO_PEER_SILENCE_MAX_MS,
               "heartbeats keep the module attached");
_Static_assert(EXT_PROTO_SCREEN_KEEPALIVE_MS < EXT_PROTO_PEER_SILENCE_MAX_MS,
               "an unchanged screen keeps the synth heard");

static uint8_t crc8_update(uint8_t crc, uint8_t byte)
{
    crc ^= byte;
    for (int bit = 0; bit < 8; bit++)
        crc = (crc & 0x80u) ? (uint8_t)((crc << 1) ^ CRC8_POLY) : (uint8_t)(crc << 1);
    return crc;
}

typedef struct {
    uint8_t *out;
    size_t   capacity;
    size_t   len;
    size_t   block_start;
} cobs_encoder_t;

static bool cobs_append(cobs_encoder_t *cobs, uint8_t byte)
{
    if (cobs->len >= cobs->capacity) return false;
    cobs->out[cobs->len++] = byte;
    return true;
}

static bool cobs_open_block(cobs_encoder_t *cobs)
{
    if (cobs->len >= cobs->capacity) return false;
    cobs->block_start = cobs->len++;
    return true;
}

static void cobs_close_block(cobs_encoder_t *cobs)
{
    cobs->out[cobs->block_start] = (uint8_t)(cobs->len - cobs->block_start);
}

static bool cobs_put(cobs_encoder_t *cobs, uint8_t byte)
{
    if (byte != DELIMITER) {
        if (!cobs_append(cobs, byte)) return false;
        bool block_full = cobs->len - cobs->block_start == FULL_BLOCK_CODE;
        if (!block_full) return true;
    }
    cobs_close_block(cobs);
    return cobs_open_block(cobs);
}

static size_t cobs_decode_in_place(uint8_t *data, size_t encoded_len)
{
    size_t read = 0;
    size_t written = 0;
    while (read < encoded_len) {
        uint8_t code = data[read++];
        if (code == DELIMITER) return 0;
        size_t run_len = code - 1u;
        if (run_len > encoded_len - read) return 0;
        for (size_t i = 0; i < run_len; i++) data[written++] = data[read++];
        bool zero_follows = code != FULL_BLOCK_CODE && read < encoded_len;
        if (zero_follows) data[written++] = DELIMITER;
    }
    return written;
}

size_t ext_proto_encode(uint8_t type, const uint8_t *payload, size_t payload_len,
                        uint8_t *frame, size_t capacity)
{
    if (payload_len > EXT_PROTO_PAYLOAD_MAX || capacity < EMPTY_FRAME_BYTES) return 0;

    cobs_encoder_t cobs = { .out = frame, .capacity = capacity, .block_start = 0, .len = COBS_CODE_BYTES };

    uint8_t crc = crc8_update(0, type);
    if (!cobs_put(&cobs, type)) return 0;
    for (size_t i = 0; i < payload_len; i++) {
        crc = crc8_update(crc, payload[i]);
        if (!cobs_put(&cobs, payload[i])) return 0;
    }
    if (!cobs_put(&cobs, crc)) return 0;
    cobs_close_block(&cobs);

    if (!cobs_append(&cobs, DELIMITER)) return 0;
    return cobs.len;
}

static bool decode_frame(uint8_t *frame, size_t encoded_len, uint8_t *type,
                         uint8_t *payload, size_t *payload_len)
{
    size_t raw_len = cobs_decode_in_place(frame, encoded_len);
    if (raw_len < ENVELOPE_BYTES || raw_len - ENVELOPE_BYTES > EXT_PROTO_PAYLOAD_MAX) return false;

    size_t crc_at = raw_len - EXT_PROTO_CRC_BYTES;
    uint8_t crc = 0;
    for (size_t i = 0; i < crc_at; i++) crc = crc8_update(crc, frame[i]);
    if (crc != frame[crc_at]) return false;

    *type = frame[0];
    *payload_len = raw_len - ENVELOPE_BYTES;
    memcpy(payload, &frame[EXT_PROTO_TYPE_BYTES], *payload_len);
    return true;
}

void ext_proto_decoder_init(ext_proto_decoder_t *decoder)
{
    decoder->encoded_len = 0;
    decoder->overflow = false;
}

bool ext_proto_decoder_feed(ext_proto_decoder_t *decoder, uint8_t byte, uint8_t *type,
                            uint8_t payload[EXT_PROTO_PAYLOAD_MAX], size_t *payload_len)
{
    if (byte != DELIMITER) {
        if (decoder->encoded_len < sizeof(decoder->encoded)) decoder->encoded[decoder->encoded_len++] = byte;
        else                                                 decoder->overflow = true;
        return false;
    }

    size_t encoded_len = decoder->overflow ? 0 : decoder->encoded_len;
    ext_proto_decoder_init(decoder);
    return encoded_len > 0 && decode_frame(decoder->encoded, encoded_len, type, payload, payload_len);
}

static bool payload_len_in_range(size_t len, size_t min_bytes)
{
    return len >= min_bytes && len <= EXT_PROTO_PAYLOAD_MAX;
}

static uint8_t *write_string(uint8_t *out, const char *string, size_t width)
{
    size_t len = 0;
    while (len < width - 1u && string[len] != '\0') len++;
    memcpy(out, string, len);
    memset(out + len, 0, width - len);
    return out + width;
}

static const uint8_t *read_string(const uint8_t *in, char *string, size_t width)
{
    memcpy(string, in, width);
    string[width - 1u] = '\0';
    return in + width;
}

size_t ext_proto_pack_hello(const ext_hello_t *hello, uint8_t *payload, size_t capacity)
{
    if (capacity < EXT_PROTO_HELLO_BYTES) return 0;
    payload[0] = hello->proto_version;
    payload[1] = hello->encoder_count;
    payload[2] = hello->button_count;
    payload[3] = hello->selector_count;
    payload[4] = hello->pot_count;
    return EXT_PROTO_HELLO_BYTES;
}

bool ext_proto_unpack_hello(const uint8_t *payload, size_t len, ext_hello_t *hello)
{
    if (!payload_len_in_range(len, EXT_PROTO_HELLO_BYTES)) return false;
    hello->proto_version  = payload[0];
    hello->encoder_count  = payload[1];
    hello->button_count   = payload[2];
    hello->selector_count = payload[3];
    hello->pot_count      = payload[4];
    return true;
}

size_t ext_proto_pack_heartbeat(const ext_heartbeat_t *heartbeat, uint8_t *payload, size_t capacity)
{
    if (capacity < EXT_PROTO_HEARTBEAT_BYTES) return 0;
    payload[0] = (uint8_t)(heartbeat->sequence & 0xFFu);
    payload[1] = (uint8_t)(heartbeat->sequence >> 8);
    return EXT_PROTO_HEARTBEAT_BYTES;
}

bool ext_proto_unpack_heartbeat(const uint8_t *payload, size_t len, ext_heartbeat_t *heartbeat)
{
    if (!payload_len_in_range(len, EXT_PROTO_HEARTBEAT_BYTES)) return false;
    heartbeat->sequence = (uint16_t)(payload[0] | ((uint16_t)payload[1] << 8));
    return true;
}

size_t ext_proto_pack_input(const ext_input_t *input, uint8_t *payload, size_t capacity)
{
    uint8_t count = (input->count > EXT_INPUT_MAX) ? EXT_INPUT_MAX : input->count;
    if (capacity < INPUT_BYTES(count)) return 0;
    uint8_t *next = payload;
    *next++ = count;
    for (uint8_t i = 0; i < count; i++) {
        *next++ = input->items[i].kind;
        *next++ = input->items[i].index;
        *next++ = (uint8_t)input->items[i].value;
    }
    return INPUT_BYTES(count);
}

bool ext_proto_unpack_input(const uint8_t *payload, size_t len, ext_input_t *input)
{
    if (!payload_len_in_range(len, INPUT_COUNT_BYTES)) return false;
    const uint8_t *next = payload;
    uint8_t count = *next++;
    if (count > EXT_INPUT_MAX) count = EXT_INPUT_MAX;
    if (len < INPUT_BYTES(count)) return false;
    input->count = count;
    for (uint8_t i = 0; i < count; i++) {
        input->items[i].kind  = *next++;
        input->items[i].index = *next++;
        input->items[i].value = (int8_t)*next++;
    }
    return true;
}

size_t ext_proto_pack_screen(const ext_screen_t *screen, uint8_t *payload, size_t capacity)
{
    if (capacity < SCREEN_BYTES) return 0;
    uint8_t *next = payload;
    next = write_string(next, screen->view, sizeof(screen->view));
    next = write_string(next, screen->target, sizeof(screen->target));
    *next++ = (screen->slot_count > EXT_SLOT_MAX) ? EXT_SLOT_MAX : screen->slot_count;
    *next++ = (uint8_t)screen->selected;
    for (uint8_t i = 0; i < EXT_SLOT_MAX; i++) {
        const ext_screen_slot_t *slot = &screen->slots[i];
        next = write_string(next, slot->label, sizeof(slot->label));
        next = write_string(next, slot->encoder_a_value, sizeof(slot->encoder_a_value));
        next = write_string(next, slot->encoder_b_value, sizeof(slot->encoder_b_value));
        *next++ = slot->flags;
    }
    return SCREEN_BYTES;
}

bool ext_proto_unpack_screen(const uint8_t *payload, size_t len, ext_screen_t *screen)
{
    if (!payload_len_in_range(len, SCREEN_BYTES)) return false;
    const uint8_t *next = payload;
    next = read_string(next, screen->view, sizeof(screen->view));
    next = read_string(next, screen->target, sizeof(screen->target));
    uint8_t slot_count = *next++;
    screen->slot_count = (slot_count > EXT_SLOT_MAX) ? EXT_SLOT_MAX : slot_count;
    int8_t selected = (int8_t)*next++;
    screen->selected = (selected >= 0 && selected < (int8_t)screen->slot_count) ? selected : EXT_SLOT_NONE;
    for (uint8_t i = 0; i < EXT_SLOT_MAX; i++) {
        ext_screen_slot_t *slot = &screen->slots[i];
        next = read_string(next, slot->label, sizeof(slot->label));
        next = read_string(next, slot->encoder_a_value, sizeof(slot->encoder_a_value));
        next = read_string(next, slot->encoder_b_value, sizeof(slot->encoder_b_value));
        slot->flags = *next++;
    }
    return true;
}

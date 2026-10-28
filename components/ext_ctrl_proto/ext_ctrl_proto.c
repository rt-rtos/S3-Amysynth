/* External control module codec: COBS framing, CRC8 and the field-by-field
 * payload layouts (contract in include/ext_ctrl_proto.h). */

#include <string.h>

#include "ext_ctrl_proto.h"

#define HELLO_BYTES      5u
#define HB_BYTES         2u
#define INPUT_ITEM_BYTES 3u
#define CTX_SLOT_BYTES   (4u + 5u + 5u + 1u)
#define CTX_BYTES        (8u + 12u + 1u + 1u + EXT_SLOT_MAX * CTX_SLOT_BYTES)

_Static_assert(1u + EXT_INPUT_MAX * INPUT_ITEM_BYTES <= EXT_PROTO_PAYLOAD_MAX,
               "a full INPUT fits one frame");
_Static_assert(CTX_BYTES <= EXT_PROTO_PAYLOAD_MAX, "CTX fits one frame");

static uint8_t crc8_update(uint8_t crc, uint8_t byte)
{
    crc ^= byte;
    for (int b = 0; b < 8; b++)
        crc = (crc & 0x80u) ? (uint8_t)((crc << 1) ^ 0x07u) : (uint8_t)(crc << 1);
    return crc;
}

/* ── Framing ───────────────────────────────────────────────────────────── */

size_t ext_proto_encode(uint8_t type, const uint8_t *payload, size_t len,
                        uint8_t *out, size_t cap)
{
    if (len > EXT_PROTO_PAYLOAD_MAX || cap < 2u) return 0;

    uint8_t crc = crc8_update(0, type);
    for (size_t i = 0; i < len; i++) crc = crc8_update(crc, payload[i]);

    /* Raw byte i: type, then the payload, then the CRC. */
    size_t raw_len = len + 2u;
    size_t code_at = 0;
    size_t o = 1;
    uint8_t code = 1;
    for (size_t i = 0; i < raw_len; i++) {
        uint8_t b = (i == 0) ? type : (i <= len) ? payload[i - 1u] : crc;
        if (b == 0) {
            out[code_at] = code;
            if (o >= cap) return 0;
            code_at = o++;
            code = 1;
        } else {
            if (o >= cap) return 0;
            out[o++] = b;
            if (++code == 0xFFu) {
                out[code_at] = code;
                if (o >= cap) return 0;
                code_at = o++;
                code = 1;
            }
        }
    }
    out[code_at] = code;
    if (o >= cap) return 0;
    out[o++] = 0x00;
    return o;
}

/* In-place COBS decode of buf[0..n); returns the decoded length, 0 on a
 * malformed block. The output never overtakes the input. */
static size_t cobs_decode(uint8_t *buf, size_t n)
{
    size_t i = 0;
    size_t o = 0;
    while (i < n) {
        uint8_t code = buf[i++];
        if (code == 0) return 0;
        for (uint8_t k = 1; k < code; k++) {
            if (i >= n) return 0;
            buf[o++] = buf[i++];
        }
        if (code != 0xFFu && i < n) buf[o++] = 0x00;
    }
    return o;
}

void ext_proto_decoder_init(ext_proto_decoder_t *d)
{
    d->len = 0;
    d->overflow = false;
}

bool ext_proto_decoder_feed(ext_proto_decoder_t *d, uint8_t byte,
                            uint8_t *type, uint8_t *payload, size_t *len)
{
    if (byte != 0x00) {
        if (d->len < sizeof(d->buf)) d->buf[d->len++] = byte;
        else d->overflow = true;
        return false;
    }

    bool overflow = d->overflow;
    size_t n = d->len;
    d->len = 0;
    d->overflow = false;
    if (overflow || n == 0) return false;

    size_t raw = cobs_decode(d->buf, n);
    if (raw < 2u || raw - 2u > EXT_PROTO_PAYLOAD_MAX) return false;

    uint8_t crc = 0;
    for (size_t i = 0; i < raw - 1u; i++) crc = crc8_update(crc, d->buf[i]);
    if (crc != d->buf[raw - 1u]) return false;

    *type = d->buf[0];
    *len = raw - 2u;
    memcpy(payload, &d->buf[1], *len);
    return true;
}

/* ── Payloads ──────────────────────────────────────────────────────────── */

static void put_str(uint8_t *out, const char *s, size_t width)
{
    size_t n = 0;
    while (n < width - 1u && s[n] != '\0') n++;
    memcpy(out, s, n);
    memset(out + n, 0, width - n);
}

static void get_str(char *dst, const uint8_t *in, size_t width)
{
    memcpy(dst, in, width);
    dst[width - 1u] = '\0';
}

size_t ext_proto_pack_hello(const ext_hello_t *m, uint8_t *out, size_t cap)
{
    if (cap < HELLO_BYTES) return 0;
    out[0] = m->proto_ver;
    out[1] = m->n_enc;
    out[2] = m->n_btn;
    out[3] = m->n_sel;
    out[4] = m->n_pot;
    return HELLO_BYTES;
}

bool ext_proto_unpack_hello(const uint8_t *p, size_t len, ext_hello_t *m)
{
    if (len < HELLO_BYTES || len > EXT_PROTO_PAYLOAD_MAX) return false;
    m->proto_ver = p[0];
    m->n_enc     = p[1];
    m->n_btn     = p[2];
    m->n_sel     = p[3];
    m->n_pot     = p[4];
    return true;
}

size_t ext_proto_pack_hb(const ext_hb_t *m, uint8_t *out, size_t cap)
{
    if (cap < HB_BYTES) return 0;
    out[0] = (uint8_t)(m->seq & 0xFFu);
    out[1] = (uint8_t)(m->seq >> 8);
    return HB_BYTES;
}

bool ext_proto_unpack_hb(const uint8_t *p, size_t len, ext_hb_t *m)
{
    if (len < HB_BYTES || len > EXT_PROTO_PAYLOAD_MAX) return false;
    m->seq = (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
    return true;
}

size_t ext_proto_pack_input(const ext_input_t *m, uint8_t *out, size_t cap)
{
    uint8_t count = (m->count > EXT_INPUT_MAX) ? EXT_INPUT_MAX : m->count;
    size_t need = 1u + (size_t)count * INPUT_ITEM_BYTES;
    if (cap < need) return 0;
    out[0] = count;
    uint8_t *q = out + 1;
    for (uint8_t i = 0; i < count; i++) {
        *q++ = m->items[i].kind;
        *q++ = m->items[i].index;
        *q++ = (uint8_t)m->items[i].value;
    }
    return need;
}

bool ext_proto_unpack_input(const uint8_t *p, size_t len, ext_input_t *m)
{
    if (len < 1u || len > EXT_PROTO_PAYLOAD_MAX) return false;
    uint8_t count = (p[0] > EXT_INPUT_MAX) ? EXT_INPUT_MAX : p[0];
    if (len < 1u + (size_t)count * INPUT_ITEM_BYTES) return false;
    m->count = count;
    const uint8_t *q = p + 1;
    for (uint8_t i = 0; i < count; i++) {
        m->items[i].kind  = *q++;
        m->items[i].index = *q++;
        m->items[i].value = (int8_t)*q++;
    }
    return true;
}

size_t ext_proto_pack_ctx(const ext_ctx_t *m, uint8_t *out, size_t cap)
{
    if (cap < CTX_BYTES) return 0;
    uint8_t *q = out;
    put_str(q, m->view, sizeof(m->view));     q += sizeof(m->view);
    put_str(q, m->target, sizeof(m->target)); q += sizeof(m->target);
    *q++ = (m->n_slots > EXT_SLOT_MAX) ? EXT_SLOT_MAX : m->n_slots;
    *q++ = (uint8_t)m->selected;
    for (uint8_t s = 0; s < EXT_SLOT_MAX; s++) {
        const ext_ctx_slot_t *sl = &m->slots[s];
        put_str(q, sl->label, sizeof(sl->label)); q += sizeof(sl->label);
        put_str(q, sl->text, sizeof(sl->text));   q += sizeof(sl->text);
        put_str(q, sl->text2, sizeof(sl->text2)); q += sizeof(sl->text2);
        *q++ = sl->flags;
    }
    return CTX_BYTES;
}

bool ext_proto_unpack_ctx(const uint8_t *p, size_t len, ext_ctx_t *m)
{
    if (len < CTX_BYTES || len > EXT_PROTO_PAYLOAD_MAX) return false;
    const uint8_t *q = p;
    get_str(m->view, q, sizeof(m->view));     q += sizeof(m->view);
    get_str(m->target, q, sizeof(m->target)); q += sizeof(m->target);
    m->n_slots = (*q > EXT_SLOT_MAX) ? EXT_SLOT_MAX : *q;
    q++;
    int8_t sel = (int8_t)*q++;
    m->selected = (sel >= 0 && sel < (int8_t)m->n_slots) ? sel : -1;
    for (uint8_t s = 0; s < EXT_SLOT_MAX; s++) {
        ext_ctx_slot_t *sl = &m->slots[s];
        get_str(sl->label, q, sizeof(sl->label)); q += sizeof(sl->label);
        get_str(sl->text, q, sizeof(sl->text));   q += sizeof(sl->text);
        get_str(sl->text2, q, sizeof(sl->text2)); q += sizeof(sl->text2);
        sl->flags = *q++;
    }
    return true;
}

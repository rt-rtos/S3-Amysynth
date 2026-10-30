#include <stdbool.h>
#include "midi_core.h"

/* Standard MIDI 1.0 stream parser with running status. The messages listed in
 * midi_core.h reach the sink; the dropped ones are still consumed, since a
 * dropped-but-unparsed message would desync running status. No allocation,
 * locks or logging: runs on the transport's task inside the note path. */

static const midi_sink_t *s_sink = 0;

static uint8_t s_status   = 0;      /* running status (0 = none) */
static uint8_t s_d1       = 0;      /* first data byte of the pending message */
static bool    s_have_d1  = false;
static bool    s_in_sysex = false;

void midi_core_set_sink(const midi_sink_t *sink)
{
    s_sink = sink;
}

void midi_core_reset(void)
{
    s_status   = 0;
    s_have_d1  = false;
    s_in_sysex = false;
}

/* Data-byte count for a channel status byte. */
static uint8_t status_data_len(uint8_t status)
{
    switch (status & 0xF0u) {
        case 0xC0u:            /* program change   */
        case 0xD0u:            /* channel pressure */
            return 1;
        default:
            return 2;
    }
}

void midi_core_feed(const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        uint8_t b = data[i];

        if (b >= 0xF8u) continue;              /* realtime: transparent, keeps
                                                * running status intact */
        if (b & 0x80u) {
            if (b == 0xF0u) {                  /* sysex start */
                s_in_sysex = true;
                s_status   = 0;
                s_have_d1  = false;
            } else if (b == 0xF7u) {           /* sysex end */
                s_in_sysex = false;
            } else if (b >= 0xF0u) {           /* system common: cancels
                                                * running status per spec */
                s_status  = 0;
                s_have_d1 = false;
            } else {                           /* channel status */
                s_status  = b;
                s_have_d1 = false;
            }
            continue;
        }

        /* Data byte. */
        if (s_in_sysex || s_status == 0) continue;

        uint8_t hi = s_status & 0xF0u;
        uint8_t ch = s_status & 0x0Fu;

        if (status_data_len(s_status) == 1) {  /* 1-data message complete */
            if (!s_sink) continue;
            if (hi == 0xC0u) {
                if (s_sink->program) s_sink->program(ch, b);
            } else {
                if (s_sink->channel_pressure) s_sink->channel_pressure(ch, b);
            }
            continue;
        }

        if (!s_have_d1) {
            s_d1      = b;
            s_have_d1 = true;
            continue;
        }
        s_have_d1 = false;                     /* message complete */

        if (!s_sink) continue;

        if (hi == 0x90u) {
            if (b == 0) {                      /* vel 0 = note-off per spec */
                if (s_sink->note_off) s_sink->note_off(ch, s_d1);
            } else {
                if (s_sink->note_on) s_sink->note_on(ch, s_d1, b);
            }
        } else if (hi == 0x80u) {
            if (s_sink->note_off) s_sink->note_off(ch, s_d1);
        } else if (hi == 0xB0u) {
            if (s_sink->cc) s_sink->cc(ch, s_d1, b);
        } else if (hi == 0xE0u) {
            if (s_sink->pitch_bend)
                s_sink->pitch_bend(ch, (uint16_t)s_d1 | ((uint16_t)b << 7));
        }
        /* Poly pressure (0xA0): parsed and dropped. */
    }
}

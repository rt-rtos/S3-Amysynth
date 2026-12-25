#include <stdbool.h>
#include "midi_core.h"

enum {
    MIDI_STATUS_BIT       = 0x80,
    MIDI_NOTE_OFF         = 0x80,
    MIDI_NOTE_ON          = 0x90,
    MIDI_CONTROL_CHANGE   = 0xB0,
    MIDI_PROGRAM_CHANGE   = 0xC0,
    MIDI_CHANNEL_PRESSURE = 0xD0,
    MIDI_PITCH_BEND       = 0xE0,
    MIDI_SYSTEM_FIRST     = 0xF0,
    MIDI_SYSEX_START      = 0xF0,
    MIDI_SYSEX_END        = 0xF7,
    MIDI_REALTIME_FIRST   = 0xF8,
};

#define NO_RUNNING_STATUS 0

static const midi_sink_t *s_sink = 0;

static uint8_t s_running_status  = NO_RUNNING_STATUS;
static uint8_t s_first_data_byte = 0;
static bool    s_have_first_data_byte = false;
static bool    s_in_sysex = false;

void midi_core_set_sink(const midi_sink_t *sink)
{
    s_sink = sink;
}

static void set_running_status(uint8_t status)
{
    s_running_status       = status;
    s_have_first_data_byte = false;
}

void midi_core_reset(void)
{
    set_running_status(NO_RUNNING_STATUS);
    s_in_sysex = false;
}

static uint8_t message_type(uint8_t status)
{
    return status & 0xF0u;
}

static uint8_t message_channel(uint8_t status)
{
    return status & 0x0Fu;
}

static bool has_single_data_byte(uint8_t status)
{
    return message_type(status) == MIDI_PROGRAM_CHANGE
        || message_type(status) == MIDI_CHANNEL_PRESSURE;
}

static void dispatch_one_byte_message(uint8_t status, uint8_t data)
{
    if (!s_sink) return;
    uint8_t channel = message_channel(status);

    if (message_type(status) == MIDI_PROGRAM_CHANGE) {
        if (s_sink->program) s_sink->program(channel, data);
    } else {
        if (s_sink->channel_pressure) s_sink->channel_pressure(channel, data);
    }
}

static void dispatch_two_byte_message(uint8_t status, uint8_t data1, uint8_t data2)
{
    if (!s_sink) return;
    uint8_t channel = message_channel(status);

    switch (message_type(status)) {
        case MIDI_NOTE_ON: {
            uint8_t velocity = data2;
            if (velocity == 0) {
                if (s_sink->note_off) s_sink->note_off(channel, data1);
            } else {
                if (s_sink->note_on) s_sink->note_on(channel, data1, velocity);
            }
            break;
        }
        case MIDI_NOTE_OFF:
            if (s_sink->note_off) s_sink->note_off(channel, data1);
            break;
        case MIDI_CONTROL_CHANGE:
            if (s_sink->cc) s_sink->cc(channel, data1, data2);
            break;
        case MIDI_PITCH_BEND:
            if (s_sink->pitch_bend)
                s_sink->pitch_bend(channel, (uint16_t)data1 | ((uint16_t)data2 << 7));
            break;
        default:
            break;
    }
}

static void handle_status_byte(uint8_t status)
{
    bool is_realtime = status >= MIDI_REALTIME_FIRST;
    if (is_realtime) return;

    if (status == MIDI_SYSEX_END) {
        s_in_sysex = false;
    } else if (status >= MIDI_SYSTEM_FIRST) {
        if (status == MIDI_SYSEX_START) s_in_sysex = true;
        set_running_status(NO_RUNNING_STATUS);
    } else {
        set_running_status(status);
    }
}

static void handle_data_byte(uint8_t data)
{
    if (s_in_sysex || s_running_status == NO_RUNNING_STATUS) return;

    if (has_single_data_byte(s_running_status)) {
        dispatch_one_byte_message(s_running_status, data);
    } else if (!s_have_first_data_byte) {
        s_first_data_byte      = data;
        s_have_first_data_byte = true;
    } else {
        s_have_first_data_byte = false;
        dispatch_two_byte_message(s_running_status, s_first_data_byte, data);
    }
}

void midi_core_feed(const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (data[i] & MIDI_STATUS_BIT) {
            handle_status_byte(data[i]);
        } else {
            handle_data_byte(data[i]);
        }
    }
}

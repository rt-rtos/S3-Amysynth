#pragma once
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Transport-agnostic MIDI byte-stream parser + router.
 *
 * Transports (ble_midi) strip their framing and feed
 * plain MIDI bytes here; complete messages go to the application's sink.
 * The component has no radio or IDF dependency, so any transport (USB MIDI,
 * a UART bridge, the hostsim) can feed it.
 * Reaching the sink: note on/off, CC, pitch bend, program change, channel
 * pressure. Parsed (keeping running status coherent) and dropped: poly
 * pressure, sysex, system common, realtime.
 *
 * Threading: SINGLE PRODUCER, currently the NimBLE host task. A second
 * transport must share that task or add its own serialization before calling
 * midi_core_feed(). The sink runs in the producer's context, so it must be
 * cheap and cross-task safe (the live_play sink goes through the bounded
 * amy_helpers event mutex). */

/* Every entry runs in the producer's context (cheap, cross-task safe, per the
 * threading note above); a NULL entry skips that message. */
typedef struct {
    void (*note_on)(uint8_t channel, uint8_t note, uint8_t velocity);
    void (*note_off)(uint8_t channel, uint8_t note);
    void (*cc)(uint8_t channel, uint8_t number, uint8_t value);
    void (*pitch_bend)(uint8_t channel, uint16_t value14);      /* 0..16383, 8192 = centre */
    void (*program)(uint8_t channel, uint8_t number);
    void (*channel_pressure)(uint8_t channel, uint8_t value);
} midi_sink_t;

/* Register the sink. `sink` must have static lifetime; NULL detaches. */
void midi_core_set_sink(const midi_sink_t *sink);

/* Drop parser state (running status, pending data). Call at session start
 * and whenever a transport (re)connects so a torn packet can't misparse. */
void midi_core_reset(void);

/* Feed de-framed MIDI bytes (any split: per byte, per message, per packet). */
void midi_core_feed(const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif

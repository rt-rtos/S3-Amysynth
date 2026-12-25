#pragma once
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void (*note_on)(uint8_t channel, uint8_t note, uint8_t velocity);
    void (*note_off)(uint8_t channel, uint8_t note);
    void (*cc)(uint8_t channel, uint8_t number, uint8_t value);
    void (*pitch_bend)(uint8_t channel, uint16_t value_14bit);
    void (*program)(uint8_t channel, uint8_t number);
    void (*channel_pressure)(uint8_t channel, uint8_t value);
} midi_sink_t;

void midi_core_set_sink(const midi_sink_t *sink);

void midi_core_reset(void);

/* One task only: the parser state is shared and unlocked. */
void midi_core_feed(const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif

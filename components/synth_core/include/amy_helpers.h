#pragma once

#include "amy.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

void amy_helpers_init(void);
bool amy_helpers_ingest_started(void);
void amy_helpers_forbid_sends_from_task(TaskHandle_t task);

/* Takes a mutex that only the send releases: no early return and no waiting in between. */
amy_event *amy_helpers_event_begin(void);
/* Queued, not applied: AMY state read right after this is stale. */
void amy_helpers_event_send(amy_event *event);
void amy_helpers_event_send_unscheduled(amy_event *event);

void amy_helpers_pump_register_urgent_source(bool (*try_run_one_urgent_job)(void));
void amy_helpers_pump_wake(void);

void amy_helpers_note_send(uint8_t synth, float midi_note, float velocity,
                           uint32_t tag, uint32_t tick, uint32_t period);
void amy_helpers_note_send_duty(uint8_t synth, float midi_note, float velocity,
                                uint32_t tag, uint32_t tick, uint32_t period,
                                float duty_or_unset);

void amy_send_patch(uint8_t synth, uint16_t patch_number, uint16_t num_voices,
                    uint32_t synth_flags);

#ifdef __cplusplus
}
#endif

#include "amy_helpers.h"
#include "fx_bus.h"

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_heap_caps.h"
#include "esp_log.h"

#define AMY_INGEST_QUEUE_DEPTH            64
#define AMY_INGEST_QUEUE_DEPTH_FALLBACK   16
#define AMY_INGEST_STACK_FOR_PATCH_PARSE  8192
#define AMY_INGEST_TASK_PRIO              5
#define AMY_INGEST_TASK_CORE              0

#define AMY_HELPERS_EVENT_TIMEOUT_MS 250

static const char *TAG_INGEST = "amy_ingest";

static amy_event s_event;
static SemaphoreHandle_t s_event_mutex = NULL;
static TaskHandle_t s_task_barred_from_sending = NULL;

static QueueHandle_t s_ingest_queue = NULL;
static StaticQueue_t s_ingest_queue_struct;
static TaskHandle_t s_pump_task = NULL;
static bool (*s_try_run_one_urgent_job)(void) = NULL;

static amy_event s_urgent_job_event;
#if !defined(NDEBUG)
static bool s_urgent_job_event_busy = false;
#endif

static void amy_ingest_task(void *arg)
{
    (void)arg;
    amy_event ev;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (;;) {
            if (s_try_run_one_urgent_job != NULL && s_try_run_one_urgent_job()) continue;
            if (xQueueReceive(s_ingest_queue, &ev, 0) != pdTRUE) break;
            amy_add_event(&ev);
        }
    }
}

static QueueHandle_t create_ingest_queue(void)
{
    const size_t item_size = sizeof(amy_event);
    uint8_t *psram_storage = heap_caps_malloc(AMY_INGEST_QUEUE_DEPTH * item_size, MALLOC_CAP_SPIRAM);
    if (psram_storage != NULL) {
        return xQueueCreateStatic(AMY_INGEST_QUEUE_DEPTH, item_size, psram_storage,
                                  &s_ingest_queue_struct);
    }
    ESP_LOGW(TAG_INGEST, "PSRAM queue alloc failed; using internal RAM");
    return xQueueCreate(AMY_INGEST_QUEUE_DEPTH_FALLBACK, item_size);
}

void amy_helpers_init(void)
{
    if (s_event_mutex == NULL) {
        s_event_mutex = xSemaphoreCreateMutex();
        configASSERT(s_event_mutex != NULL);
    }
    if (s_ingest_queue == NULL) {
        s_ingest_queue = create_ingest_queue();
        configASSERT(s_ingest_queue != NULL);

        BaseType_t ok = xTaskCreatePinnedToCore(amy_ingest_task, "amy_ingest",
                                                AMY_INGEST_STACK_FOR_PATCH_PARSE, NULL,
                                                AMY_INGEST_TASK_PRIO,
                                                &s_pump_task,
                                                AMY_INGEST_TASK_CORE);
        configASSERT(ok == pdPASS);
    }
}

bool amy_helpers_ingest_started(void)
{
    return s_ingest_queue != NULL;
}

void amy_helpers_pump_register_urgent_source(bool (*try_run_one_urgent_job)(void))
{
    configASSERT(s_try_run_one_urgent_job == NULL || s_try_run_one_urgent_job == try_run_one_urgent_job);
    s_try_run_one_urgent_job = try_run_one_urgent_job;
}

void amy_helpers_pump_wake(void)
{
    if (s_pump_task != NULL) xTaskNotifyGive(s_pump_task);
}

void amy_helpers_forbid_sends_from_task(TaskHandle_t task)
{
    s_task_barred_from_sending = task;
}

static bool caller_is_pump(void)
{
    return s_pump_task != NULL && xTaskGetCurrentTaskHandle() == s_pump_task;
}

static amy_event *urgent_job_event_begin(void)
{
#if !defined(NDEBUG)
    configASSERT(!s_urgent_job_event_busy &&
                 "amy_helpers: nested pump-context begin");
    s_urgent_job_event_busy = true;
#endif
    s_urgent_job_event = amy_default_event();
    return &s_urgent_job_event;
}

static void urgent_job_event_apply(void)
{
    amy_add_event(&s_urgent_job_event);
#if !defined(NDEBUG)
    s_urgent_job_event_busy = false;
#endif
}

amy_event *amy_helpers_event_begin(void)
{
    amy_helpers_init();
#if !defined(NDEBUG)
    configASSERT(s_task_barred_from_sending == NULL ||
                 xTaskGetCurrentTaskHandle() != s_task_barred_from_sending);
#endif
    /* The pump must never wait for s_event_mutex: its holder may be blocked on the full queue. */
    if (caller_is_pump()) return urgent_job_event_begin();
    if (xSemaphoreTake(s_event_mutex,
                       pdMS_TO_TICKS(AMY_HELPERS_EVENT_TIMEOUT_MS)) != pdTRUE) {
        configASSERT(0 && "amy_helpers: s_event_mutex timeout, leaked begin/send");
    }
    s_event = amy_default_event();
    return &s_event;
}

static bool event_creates_synth_voices(const amy_event *event)
{
    return AMY_IS_SET(event->synth) &&
           (AMY_IS_SET(event->num_voices) || AMY_IS_SET(event->patch_number) ||
            AMY_IS_SET(event->oscs_per_voice));
}

static void route_new_voices_to_fx_bus(amy_event *event)
{
    if (AMY_IS_SET(event->bus) || !event_creates_synth_voices(event)) return;
    uint8_t bus = fx_bus_for_synth((uint8_t)event->synth);
    if (bus != FX_BUS_MAIN) event->bus = bus;
}

void amy_helpers_event_send(amy_event *event)
{
    route_new_voices_to_fx_bus(event);
    if (event == &s_urgent_job_event) {
        urgent_job_event_apply();
        return;
    }
    configASSERT(event == &s_event);
    if (s_ingest_queue == NULL) {
        amy_add_event(event);
        xSemaphoreGive(s_event_mutex);
        return;
    }
    if (xQueueSend(s_ingest_queue, event,
                   pdMS_TO_TICKS(AMY_HELPERS_EVENT_TIMEOUT_MS)) != pdTRUE) {
        configASSERT(0 && "amy_helpers: ingest queue full, pump stalled");
    }
    amy_helpers_pump_wake();
    xSemaphoreGive(s_event_mutex);
}

void amy_helpers_note_send_duty(uint8_t synth, float midi_note, float velocity,
                                uint32_t tag, uint32_t tick, uint32_t period,
                                float duty_or_unset)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth               = synth;
    e->midi_note           = midi_note;
    e->velocity            = velocity;
    e->ticks[TICKS_TAG]    = tag;
    e->ticks[TICKS_TICK]   = tick;
    e->ticks[TICKS_PERIOD] = period;
    if (AMY_IS_SET(duty_or_unset)) e->duty_coefs[COEF_CONST] = duty_or_unset;
    amy_helpers_event_send(e);
}

void amy_helpers_note_send(uint8_t synth, float midi_note, float velocity,
                           uint32_t tag, uint32_t tick, uint32_t period)
{
    amy_helpers_note_send_duty(synth, midi_note, velocity, tag, tick, period,
                               AMY_UNSET_FLOAT);
}

void amy_helpers_event_send_unscheduled(amy_event *event)
{
    configASSERT(AMY_IS_UNSET(event->ticks[TICKS_TAG]) &&
                 AMY_IS_UNSET(event->ticks[TICKS_TICK]) &&
                 AMY_IS_UNSET(event->ticks[TICKS_PERIOD]));
    amy_helpers_event_send(event);
}

void amy_send_patch(uint8_t synth, uint16_t patch_number, uint16_t num_voices,
                    uint32_t synth_flags)
{
    amy_event *e = amy_helpers_event_begin();
    e->synth        = synth;
    e->patch_number = patch_number;
    e->num_voices   = num_voices;
    e->synth_flags  = synth_flags;
    amy_helpers_event_send_unscheduled(e);
}

#include "sequencer_core/seq_core_internal.h"
#include "amy_helpers.h"
#include "diag_report.h"
#include "freertos/queue.h"

#define TRIG_QUEUE_DEPTH 32
#define NO_WAIT          0

enum { TRIG_JOB_FIRE_STEP, TRIG_JOB_KILL_SEQUENCED_VOICES };

typedef struct {
    uint8_t  kind;
    uint8_t  layer_idx;
    uint8_t  track;
    uint8_t  step;
    uint32_t grid_tick;
} trig_job_t;

static QueueHandle_t s_trig_queue = NULL;
static StaticQueue_t s_trig_queue_struct;
static uint8_t s_trig_queue_storage[TRIG_QUEUE_DEPTH * sizeof(trig_job_t)];

static uint32_t s_jobs_dropped_queue_full = 0;
static uint32_t s_jobs_dropped_layer_gone = 0;

static bool drain_one_trig_job(void)
{
    trig_job_t job;
    if (xQueueReceive(s_trig_queue, &job, NO_WAIT) != pdTRUE) return false;
    if (job.kind == TRIG_JOB_KILL_SEQUENCED_VOICES) {
        sequencer_core_kill_sequenced_voices();
        return true;
    }
    if (!seq_layer_reader_enter()) {
        s_jobs_dropped_layer_gone++;
        return true;
    }
    if (job.layer_idx < s_num_layers) {
        trig_fire_step_on_pump_task(job.layer_idx, &s_layers[job.layer_idx],
                                    job.track, job.step, job.grid_tick);
    } else {
        s_jobs_dropped_layer_gone++;
    }
    seq_layer_reader_leave();
    return true;
}

static void report_dropped_jobs(void)
{
    if (s_jobs_dropped_queue_full == 0 && s_jobs_dropped_layer_gone == 0) return;
    ESP_LOGI(TAG, "seq_trig: drops_full=%u drops_mutating=%u",
             (unsigned)s_jobs_dropped_queue_full, (unsigned)s_jobs_dropped_layer_gone);
}

void sequencer_core_trig_pump_init(void)
{
    if (s_trig_queue != NULL) return;

    s_trig_queue = xQueueCreateStatic(TRIG_QUEUE_DEPTH, sizeof(trig_job_t),
                                      s_trig_queue_storage, &s_trig_queue_struct);
    configASSERT(s_trig_queue != NULL);

    amy_helpers_pump_register_urgent_source(drain_one_trig_job);

    diag_register_reporter("seq-trig", report_dropped_jobs);
}

static inline void post_job_from_render_task(trig_job_t job)
{
    if (xQueueSend(s_trig_queue, &job, NO_WAIT) != pdTRUE) {
        s_jobs_dropped_queue_full++;
        return;
    }
    amy_helpers_pump_wake();
}

void sequencer_core_trig_enqueue(uint8_t layer_idx, uint8_t track, uint8_t step,
                                 uint32_t grid_tick)
{
    post_job_from_render_task((trig_job_t){
        .kind = TRIG_JOB_FIRE_STEP,
        .layer_idx = layer_idx,
        .track = track,
        .step = step,
        .grid_tick = grid_tick,
    });
}

void sequencer_core_kill_sequenced_voices_enqueue(void)
{
    post_job_from_render_task((trig_job_t){ .kind = TRIG_JOB_KILL_SEQUENCED_VOICES });
}

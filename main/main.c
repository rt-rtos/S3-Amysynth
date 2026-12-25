#include <stdint.h>
#include <inttypes.h>
#include "iot_button.h"
#include "priv_i2c_u8g2.h"
#include "u8g2.h"
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "amy.h"
#include "freertos/queue.h"
#include "esp_err.h"
#include "esp_task.h"
#include "rotary_encoder.h"
#include "synth_ui.h"
#include "sequencer_core.h"
#include "synth_slots.h"
#include "fx_bus.h"
#include "seq_core_config.h"
#include "amy_helpers.h"
#include "custompatches/sample_rec.h"
#include "custompatches/clip_bounce.h"
#include "bus_dyn.h"
#include "custompatches/drum_cache.h"
#include "custompatches/wavetable_bank.h"
#if CONFIG_SYNTH_CUSTOM_WT
#include "custompatches/wt_builder.h"
#endif
#include "filter_scope.h"
#include "usb_audio.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "render_clock.h"
#include "render_stats.h"
#include "dropout_stats.h"
#include "diag_heap.h"
#include "diag_report.h"
#include "diag_mem.h"
#include "status_led.h"
#include "amy_profile.h"
#include "esp_compiler.h"
#include "soc/gpio_num.h"
#include "my_buttons.h"
#include "esp_partition.h"
#include "project_fs.h"
#include "project_store.h"
#include "midi_core.h"
#include "midi_map.h"
#if CONFIG_SYNTH_WIRELESS
#include "radio_manager.h"
#include "live_play.h"
#endif
#include "harness.h"
#include "project_xfer.h"
#include "ext_ctrl.h"
#include "input_dispatch.h"

#ifndef CONFIG_AMYSYNTH_INPUT_DIAGNOSTICS
#define CONFIG_AMYSYNTH_INPUT_DIAGNOSTICS 0
#endif

static const char *TAG = "main";

#define ENCODER_PIN_A GPIO_NUM_40
#define ENCODER_PIN_B GPIO_NUM_41
#define ENCODER_COUNTS_PER_STEP 2
#define ENCODER_POLL_MS 20

#define IO_CORE 0
#define RENDER_CORE 1

#define RENDER_TASK_STACK_BYTES 8192
#define RENDER_PRIORITY_ALONE_ON_CORE 22
#define RENDER_PRIORITY_ABOVE_ESP_TIMER (ESP_TASK_TIMER_PRIO + 1)
#define INPUT_TASK_STACK_BYTES 8192
#define INPUT_TASK_PRIORITY 5
#define DEFERRED_STARTUP_TASK_STACK_BYTES 2048
#define DEFERRED_STARTUP_DELAY_MS 1000

#define BUTTON_QUEUE_DEPTH 32

#define AMY_OWN_RENDER_TASKS_OFF 0
#define AMY_OVERLOAD_RESET_OFF 0.0f

#define RAM_READ_EVERY_BLOCK (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
#define RAM_LARGE_OR_COLD (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

static i2c_u8g2_handle_t s_display;
static QueueHandle_t s_button_queue = NULL;

static volatile uint32_t s_last_seq_tick = 0;
static volatile uint32_t s_seq_tick_hook_count = 0;
static volatile uint32_t s_render_block_count = 0;

typedef struct {
    long           encoder_steps;
    my_button_id_t id;
    button_event_t event;
} input_msg_t;

static void main_sequencer_tick_hook(uint32_t tick_count)
{
    s_last_seq_tick = tick_count;
    s_seq_tick_hook_count++;
    sequencer_core_on_render_tick();
}

#if CONFIG_USB_AUDIO_DIAGNOSTICS
static void log_usb_audio_diagnostics(void)
{
    usb_audio_diag_snapshot_t diag;
    usb_audio_diag_get_snapshot(&diag);
    ESP_LOGI(TAG,
             "audio diag: init=%d fill=%u peak_fill=%u writes=%" PRIu32 " drops=%" PRIu32 " peak_abs=%d",
             diag.initialized ? 1 : 0,
             (unsigned)diag.fill_samples,
             (unsigned)diag.peak_fill_samples,
             diag.write_calls,
             diag.write_drop_events,
             (int)diag.peak_abs_sample);
}
#endif

static void count_and_skip_missed_periods(uint32_t periods_elapsed)
{
    if (unlikely(periods_elapsed > 1)) {
        dropout_count_render_overrun(periods_elapsed - 1);
    }
}

static void amy_usb_render_task(void *arg) {
    (void)arg;

    if (render_clock_start_for_calling_task(AMY_BLOCK_SIZE, AMY_SAMPLE_RATE) != ESP_OK) {
        ESP_LOGE(TAG, "render_clock_start failed; render task aborting");
        vTaskDelete(NULL);
        return;
    }

    while (1) {
        count_and_skip_missed_periods(render_clock_wait_elapsed_periods());

        render_stats_block_begin();
        uint32_t seq_ticks_before_block = s_seq_tick_hook_count;

        int16_t *block = amy_update();
        if (likely(block != NULL)) {
            s_render_block_count++;

            sample_rec_after_amy_update(block, AMY_BLOCK_SIZE);
            clip_bounce_after_amy_update(block, AMY_BLOCK_SIZE);
            drum_cache_count_down_unloads_after_amy_update();

#if CONFIG_FILTER_SCOPE
            filter_scope_measure_after_amy_update();
#endif

#if CONFIG_USB_AUDIO_BLOCKING_WRITE
            while (usb_audio_write_from_render_task(block, AMY_BLOCK_SIZE) == USB_AUDIO_ERR_RING_FULL) {
                vTaskDelay(1);
            }
#else
            if (unlikely(usb_audio_write_from_render_task(block, AMY_BLOCK_SIZE) == USB_AUDIO_ERR_RING_FULL)
                && usb_audio_host_is_recording()) {
                dropout_count_ring_overrun();
            }
#endif
        }
        const bool seq_ticked_in_block = s_seq_tick_hook_count != seq_ticks_before_block;
        render_stats_block_end(seq_ticked_in_block);
    }
}

static void button_handler_task(void *pvParameters)
{
    (void)pvParameters;
    input_msg_t msg;
    for (;;) {
        if (xQueueReceive(s_button_queue, &msg, portMAX_DELAY) == pdTRUE) {
            if (msg.encoder_steps != 0) input_dispatch_encoder_steps(msg.encoder_steps);
            else                        input_dispatch_button(msg.id, msg.event);
        }
    }
}

static bool has_button_task(void)
{
    return s_button_queue != NULL;
}

static void queue_in_order_or_drop(const input_msg_t *msg)
{
    const TickType_t no_wait = 0;
    (void)xQueueSend(s_button_queue, msg, no_wait);
}

static void queue_button_event_in_order_or_drop(my_button_id_t button, button_event_t event)
{
    queue_in_order_or_drop(&(input_msg_t){ .id = button, .event = event });
}

static void harness_inject_button_hook(int button_id, harness_btn_act_t act)
{
    if (button_id < 0 || button_id >= MY_BUTTON_COUNT || !has_button_task()) {
        return;
    }
    button_event_t event;
    switch (act) {
        case HARNESS_BTN_DOWN:  event = BUTTON_PRESS_DOWN;       break;
        case HARNESS_BTN_UP:    event = BUTTON_PRESS_UP;         break;
        case HARNESS_BTN_CLICK: event = BUTTON_SINGLE_CLICK;     break;
        case HARNESS_BTN_LONG:  event = BUTTON_LONG_PRESS_START; break;
        default: return;
    }
    queue_button_event_in_order_or_drop((my_button_id_t)button_id, event);
}

static void harness_inject_encoder_hook(long steps)
{
    if (has_button_task()) queue_in_order_or_drop(&(input_msg_t){ .encoder_steps = steps });
}

static bool is_dispatched_event(button_event_t event)
{
    return event == BUTTON_PRESS_DOWN || event == BUTTON_PRESS_UP ||
           event == BUTTON_SINGLE_CLICK || event == BUTTON_LONG_PRESS_START;
}

static void button_event_cb_in_esp_timer_task(my_button_id_t button_id, button_event_t event,
                                              void *user_data)
{
    (void)user_data;

    if (!is_dispatched_event(event)) return;

    if (has_button_task()) {
        queue_button_event_in_order_or_drop(button_id, event);
    } else {
        input_dispatch_button(button_id, event);
    }
}

static void encoder_task(void *pvParameters)
{
    rotary_encoder_handle_t encoder = (rotary_encoder_handle_t)pvParameters;
    long last_count = rotary_encoder_get_count(encoder);
    long pending_counts = 0;
    for (;;) {
        const long count = rotary_encoder_get_count(encoder);

        if (count != last_count) {
            const long delta = count - last_count;
#if CONFIG_AMYSYNTH_INPUT_DIAGNOSTICS
            ESP_LOGI(TAG, "encoder count=%ld (delta=%ld)", count, delta);
#endif
            last_count = count;

            pending_counts += delta;
            const long steps = pending_counts / ENCODER_COUNTS_PER_STEP;
            pending_counts %= ENCODER_COUNTS_PER_STEP;
            if (steps != 0) {
                input_dispatch_encoder_steps(steps);
            }
        }

        vTaskDelay(pdMS_TO_TICKS(ENCODER_POLL_MS));
    }
}

static void start_encoder(void)
{
    rotary_encoder_config_t config = rotary_encoder_default_config(ENCODER_PIN_A, ENCODER_PIN_B);
    rotary_encoder_handle_t encoder = NULL;
    esp_err_t err = rotary_encoder_new_with_config(&config, &encoder);
    ESP_LOGI(TAG, "[encoder_init] rotary_encoder_new_with_config returned %d", err);
    if (err == ESP_OK && encoder) {
        xTaskCreatePinnedToCore(encoder_task, "encoder_task", INPUT_TASK_STACK_BYTES,
                                encoder, INPUT_TASK_PRIORITY, NULL, IO_CORE);
    }
}

static void log_heap_after_init(void)
{
    ESP_LOGI(TAG,
             "post-init heap: internal free=%u largest=%u min_free=%u | psram free=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

static void deferred_startup_task(void *pvParameters)
{
    (void)pvParameters;
    vTaskDelay(pdMS_TO_TICKS(DEFERRED_STARTUP_DELAY_MS));
    ESP_LOGI(TAG, "[encoder_init] starting after delay");

    start_encoder();
    status_led_start();

    log_heap_after_init();
    diag_mem_report();

    vTaskDelete(NULL);
}

#ifdef GAMMA9001
static bool is_erased_or_unreadable(const esp_partition_t *partition)
{
    const uint16_t erased_flash = 0xFFFFu;
    uint16_t head[4];
    if (esp_partition_read(partition, 0, head, sizeof(head)) != ESP_OK) return true;
    return head[0] == erased_flash && head[1] == erased_flash &&
           head[2] == erased_flash && head[3] == erased_flash;
}

static void gamma9001_pcm_mount(void)
{
    const esp_partition_t *partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "drums");
    if (partition == NULL) {
        ESP_LOGW(TAG, "gamma9001: no 'drums' partition; PCM presets 256+ unavailable");
        return;
    }

    if (is_erased_or_unreadable(partition)) {
        ESP_LOGW(TAG, "gamma9001: 'drums' partition is blank (flash drums.bin); "
                      "PCM presets 256+ unavailable");
        return;
    }

    const size_t pcm_bytes = amy_gamma9001_pcm_bytes();
    if (pcm_bytes == 0 || pcm_bytes > partition->size) {
        ESP_LOGW(TAG, "gamma9001: blob size %u exceeds partition (%u); "
                      "PCM presets 256+ unavailable",
                 (unsigned)pcm_bytes, (unsigned)partition->size);
        return;
    }

    drum_cache_init(partition);
    ESP_LOGI(TAG, "gamma9001: 'drums' partition mounted (%u KB); presets window into PSRAM on demand",
             (unsigned)(pcm_bytes / 1024u));
}
#endif

static u8g2_t *init_display(void)
{
    ESP_LOGI(TAG, "[startup] before i2c_u8g2_init");
    i2c_u8g2_config_t config = i2c_u8g2_config_default();
    ESP_LOGI(TAG, "[startup] display i2c cfg: SDA=%d SCL=%d Freq=%d Addr=0x%02X Timeout=%dms",
             (int)config.sda_io_num,
             (int)config.scl_io_num,
             (int)config.scl_speed_hz,
             (unsigned int)config.device_address,
             (int)config.timeout_ms);

    esp_err_t err = i2c_u8g2_init(&s_display, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "[startup] i2c_u8g2_init failed: %s", esp_err_to_name(err));
        return NULL;
    }
    u8g2_t *u8g2 = i2c_u8g2_get_u8g2(&s_display);
    if (u8g2 == NULL) {
        ESP_LOGE(TAG, "[startup] i2c_u8g2_get_u8g2 returned NULL");
        return NULL;
    }
    ESP_LOGI(TAG, "[startup] after i2c_u8g2_init");
    return u8g2;
}

static void start_amy_engine(void)
{
    amy_config_t amy_cfg = amy_default_config();
    amy_cfg.audio = AMY_AUDIO_IS_NONE;
    amy_cfg.platform.multicore = AMY_OWN_RENDER_TASKS_OFF;
    /* Keep multithread off: AMY's fill task would notify app_main, not the render task. */
    amy_cfg.platform.multithread = AMY_OWN_RENDER_TASKS_OFF;
    /* AMY bills waits on amy_queue_lock as render load and then resets every voice. */
    amy_cfg.overload_threshold = AMY_OVERLOAD_RESET_OFF;

    amy_cfg.amy_external_sequencer_hook = main_sequencer_tick_hook;
    amy_cfg.amy_external_bus_postprocess_hook = bus_dyn_bus_hook;
    amy_cfg.amy_external_cv_output_hook = bus_dyn_hit_velocity_cv_hook;

    amy_cfg.ram_caps_events = RAM_READ_EVERY_BLOCK;
    amy_cfg.ram_caps_synth = RAM_READ_EVERY_BLOCK;
    amy_cfg.ram_caps_block = RAM_READ_EVERY_BLOCK;
    amy_cfg.ram_caps_fbl = RAM_READ_EVERY_BLOCK;
    amy_cfg.ram_caps_oscs = RAM_LARGE_OR_COLD;
    amy_cfg.ram_caps_sequencer = RAM_LARGE_OR_COLD;
    amy_cfg.ram_caps_delay = RAM_LARGE_OR_COLD;
    amy_cfg.ram_caps_sample = RAM_LARGE_OR_COLD;

    amy_cfg.max_sequencer_tags = SEQ_AMY_SEQUENCE_SLOTS;
    amy_cfg.max_synths = AMY_SYNTH_COUNT;
    amy_cfg.max_voices += LFO_SYNTH_COUNT;
    amy_cfg.max_buses = FX_BUS_COUNT;

#ifdef GAMMA9001
    gamma9001_pcm_mount();
#endif

    ESP_LOGI(TAG, "Starting AMY synth engine... (audio=%d, Fs=%d)", amy_cfg.audio, AMY_SAMPLE_RATE);
    ESP_LOGI(TAG, "[startup] before amy_start");
    DIAG_HEAP_CHECK("before amy_start");
    amy_start(amy_cfg);
    DIAG_HEAP_CHECK("after amy_start");
}

static void add_wavetables_to_started_amy(void)
{
    wavetable_bank_init();
    DIAG_HEAP_CHECK("after wavetable_bank_init");
#if CONFIG_SYNTH_CUSTOM_WT
    wt_builder_init();
    DIAG_HEAP_CHECK("after wt_builder_init");
#endif
}

static void mount_project_storage(void)
{
    project_fs_init();
    if (project_fs_ok()) project_store_cleanup_tmp();
#if CONFIG_SYNTH_PROJECT_SELFTEST
    project_store_selftest();
#endif
}

static void connect_midi_and_radio(void)
{
    static const midi_sink_t s_midi_sink = {
#if CONFIG_SYNTH_WIRELESS
        .note_on  = live_play_note_on,
        .note_off = live_play_note_off,
#endif
        .cc               = midi_map_cc,
        .pitch_bend       = midi_map_pitch_bend,
        .program          = midi_map_program,
        .channel_pressure = midi_map_channel_pressure,
    };
    midi_core_set_sink(&s_midi_sink);
#if CONFIG_SYNTH_WIRELESS
    static const radio_hooks_t s_radio_hooks = {
        .session_start                    = live_play_ensure_ready,
        .session_stop                     = live_play_all_notes_off,
        .peer_disconnect_on_ble_host_task = live_play_all_notes_off,
    };
    radio_manager_init(&s_radio_hooks);
#endif
}

static BaseType_t create_render_task(UBaseType_t priority, BaseType_t core, TaskHandle_t *task)
{
    return xTaskCreatePinnedToCore(amy_usb_render_task, "amy_render", RENDER_TASK_STACK_BYTES,
                                   NULL, priority, task, core);
}

static void start_render_task(void)
{
    TaskHandle_t render_task = NULL;
#if CONFIG_FREERTOS_UNICORE
    BaseType_t created = create_render_task(RENDER_PRIORITY_ABOVE_ESP_TIMER, IO_CORE, &render_task);
#else
    BaseType_t created = create_render_task(RENDER_PRIORITY_ALONE_ON_CORE, RENDER_CORE, &render_task);
#endif
    if (created != pdPASS) {
        ESP_LOGW(TAG, "amy_render pinned task create failed (%ld), retrying on core 0", (long)created);
        created = create_render_task(RENDER_PRIORITY_ALONE_ON_CORE, IO_CORE, &render_task);
    }
    if (created != pdPASS) {
        ESP_LOGE(TAG, "amy_render task create failed (%ld)", (long)created);
    }
    amy_helpers_forbid_sends_from_task(render_task);
}

static void start_button_task(void)
{
    s_button_queue = xQueueCreate(BUTTON_QUEUE_DEPTH, sizeof(input_msg_t));
    if (s_button_queue == NULL) {
        ESP_LOGW(TAG, "Button queue creation failed; callbacks will run inline");
        return;
    }
    if (xTaskCreatePinnedToCore(button_handler_task, "button_task", INPUT_TASK_STACK_BYTES,
                                NULL, INPUT_TASK_PRIORITY, NULL, IO_CORE) != pdPASS) {
        ESP_LOGW(TAG, "Button handler task creation failed");
        vQueueDelete(s_button_queue);
        s_button_queue = NULL;
    }
}

static void start_buttons(void)
{
    ESP_LOGI(TAG, "[startup] before my_buttons_init");
    start_button_task();
    DIAG_HEAP_CHECK("before my_buttons_init");
    esp_err_t err = my_buttons_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "my_buttons_init failed: %s", esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "[startup] after my_buttons_init");
    my_buttons_set_event_cb(button_event_cb_in_esp_timer_task, NULL);
}

static void start_uart0_commands(void)
{
    static const harness_hooks_t s_harness_hooks = {
        .inject_button        = harness_inject_button_hook,
        .inject_encoder_steps = harness_inject_encoder_hook,
    };
    if (project_xfer_start_uart0_reader(harness_handle_line) == ESP_OK) {
        harness_init(&s_harness_hooks);
    } else {
        ESP_LOGW(TAG, "UART0 reader init failed; no project transfer or harness");
    }
}

static void log_report_header(void)
{
    dropout_stats_t drops;
    dropout_stats_get(&drops);
    /* Log parsers match this line; keep its wording, field order and first place. */
    ESP_LOGI(TAG,
             "Main loop idle... seq_tick=%" PRIu32 " tick_hook_calls=%" PRIu32 " render_blocks=%" PRIu32 " render_overruns=%" PRIu32 " usb_drops=%" PRIu32 " render_sysclock_ms=%" PRIu32,
             s_last_seq_tick, s_seq_tick_hook_count, s_render_block_count,
             drops.render_overrun, drops.ring_overrun, amy_sysclock());
}

static void run_diagnostics_loop(void)
{
    diag_init();
#if CONFIG_USB_AUDIO_DIAGNOSTICS
    diag_register_reporter("usb-audio", log_usb_audio_diagnostics);
#endif
    const uint32_t report_interval_ms = diag_report_interval_ms();
    while (1) {
        log_report_header();
        diag_report_all();
        vTaskDelay(pdMS_TO_TICKS(report_interval_ms));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "Hello world!");
    u8g2_t *display = init_display();
    if (display == NULL) return;

    start_amy_engine();
    add_wavetables_to_started_amy();
    amy_profile_log_timer_overhead();

    ESP_ERROR_CHECK(usb_audio_init());
    DIAG_HEAP_CHECK("after usb_audio_init");

    mount_project_storage();

    synth_ui_init(display);
    DIAG_HEAP_CHECK("after synth_ui_init");

    connect_midi_and_radio();
    ESP_LOGI(TAG, "[startup] after amy_start");

    start_render_task();
    ESP_LOGI(TAG, "AMY + USB Audio ready (48 kHz stereo to PC)");

    start_buttons();
    start_uart0_commands();
    (void)ext_ctrl_init();
    xTaskCreatePinnedToCore(deferred_startup_task, "encoder_init_task",
                            DEFERRED_STARTUP_TASK_STACK_BYTES, NULL, INPUT_TASK_PRIORITY, NULL, IO_CORE);

    ESP_LOGI(TAG, "Main loop started.");
    run_diagnostics_loop();
}

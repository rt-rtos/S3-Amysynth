#include "sdkconfig.h"
#if CONFIG_SYNTH_WIRELESS

#include "radio_manager.h"
#include "ble_midi.h"
#include "midi_core.h"

#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_gatt.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "radio_mgr";

#define INTERNAL_HEAP_CAPS            (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
#define MIN_FREE_INTERNAL_BYTES       (40 * 1024)
#define MIN_LARGEST_FREE_BLOCK_BYTES  (16 * 1024)

#define SYNC_TIMEOUT_MS               5000

typedef enum { REQUEST_NONE = 0, REQUEST_START, REQUEST_STOP } radio_request_t;

static volatile uint8_t     s_pending_request = REQUEST_NONE;
static radio_state_t        s_state = RADIO_OFF;
static const radio_hooks_t *s_hooks = 0;
static bool                 s_nvs_ready = false;
static TickType_t           s_sync_wait_start_tick = 0;

void radio_manager_init(const radio_hooks_t *hooks)
{
    s_hooks = hooks;
    if (hooks && hooks->peer_disconnect_on_ble_host_task) {
        ble_midi_set_disconnect_cb(hooks->peer_disconnect_on_ble_host_task);
    }
}

void radio_manager_request_start(void)
{
    s_pending_request = REQUEST_START;
}

void radio_manager_request_stop(void)
{
    s_pending_request = REQUEST_STOP;
}

radio_state_t radio_manager_state(void)
{
    return s_state;
}

bool radio_manager_connected(void)
{
    return s_state == RADIO_ACTIVE && ble_midi_connected();
}

static unsigned free_internal_bytes(void)
{
    return (unsigned)heap_caps_get_free_size(INTERNAL_HEAP_CAPS);
}

static void init_nvs_for_bonds(void)
{
    if (s_nvs_ready) return;
    esp_err_t err = nvs_flash_init();
    if (err == ESP_OK) {
        s_nvs_ready = true;
    } else {
        ESP_LOGW(TAG, "nvs_flash_init: %s - bonds will not persist",
                 esp_err_to_name(err));
    }
}

static bool enough_internal_ram_for_session(void)
{
    size_t free_bytes    = heap_caps_get_free_size(INTERNAL_HEAP_CAPS);
    size_t largest_block = heap_caps_get_largest_free_block(INTERNAL_HEAP_CAPS);
    ESP_LOGI(TAG, "pre-flight: internal free=%u largest=%u",
             (unsigned)free_bytes, (unsigned)largest_block);
    return free_bytes >= MIN_FREE_INTERNAL_BYTES &&
           largest_block >= MIN_LARGEST_FREE_BLOCK_BYTES;
}

static void start_session(void)
{
    if (!enough_internal_ram_for_session()) {
        ESP_LOGW(TAG, "refused: not enough internal RAM for a BLE session");
        s_state = RADIO_FAILED_RAM;
        return;
    }
    s_state = RADIO_STARTING;
    init_nvs_for_bonds();
    midi_core_reset();

    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init: %s", esp_err_to_name(err));
        s_state = RADIO_FAILED_ERR;
        return;
    }
    int rc = ble_midi_setup();
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_midi_setup rc=%d", rc);
        nimble_port_deinit();
        s_state = RADIO_FAILED_ERR;
        return;
    }
    nimble_port_freertos_init(ble_midi_host_task);
    s_sync_wait_start_tick = xTaskGetTickCount();
}

static void leak_stack_still_in_use(const char *failed_call, int rc)
{
    ESP_LOGE(TAG, "%s rc=%d - stack left allocated", failed_call, rc);
    s_state = RADIO_FAILED_ERR;
}

static void stop_session(void)
{
    s_state = RADIO_STOPPING;
    ble_midi_block_advertising();
    if (s_hooks && s_hooks->session_stop) s_hooks->session_stop();

    int rc = nimble_port_stop();
    if (rc != 0) {
        leak_stack_still_in_use("nimble_port_stop", rc);
        return;
    }
    /* nimble_port_deinit() asserts while GATT attributes are still registered. */
    rc = ble_gatts_reset();
    if (rc != 0) {
        leak_stack_still_in_use("ble_gatts_reset", rc);
        return;
    }
    nimble_port_deinit();
    s_state = RADIO_OFF;
    ESP_LOGI(TAG, "BLE MIDI session down (internal free=%u)", free_internal_bytes());
}

static void activate_session(void)
{
    if (s_hooks && s_hooks->session_start) s_hooks->session_start();
    s_state = RADIO_ACTIVE;
    ESP_LOGI(TAG, "BLE MIDI session up (internal free=%u)", free_internal_bytes());
}

static void abort_unsynced_session(void)
{
    ESP_LOGE(TAG, "host did not sync within %d ms - tearing down", SYNC_TIMEOUT_MS);
    stop_session();
    if (s_state == RADIO_OFF) s_state = RADIO_FAILED_ERR;
}

static void await_sync(void)
{
    if (ble_midi_synced_with_controller()) {
        activate_session();
    } else if ((xTaskGetTickCount() - s_sync_wait_start_tick) > pdMS_TO_TICKS(SYNC_TIMEOUT_MS)) {
        abort_unsynced_session();
    }
}

static bool session_exists(void)
{
    return s_state == RADIO_STARTING || s_state == RADIO_ACTIVE;
}

static bool session_can_start(void)
{
    return s_state == RADIO_OFF || s_state == RADIO_FAILED_RAM || s_state == RADIO_FAILED_ERR;
}

void radio_manager_service(void)
{
    if (s_state == RADIO_STARTING) await_sync();

    radio_request_t request = s_pending_request;
    if (request == REQUEST_NONE) return;
    s_pending_request = REQUEST_NONE;

    if (request == REQUEST_START && session_can_start()) {
        start_session();
    } else if (request == REQUEST_STOP && session_exists()) {
        stop_session();
    }
}

#endif

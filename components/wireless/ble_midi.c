#include "sdkconfig.h"
#if CONFIG_SYNTH_WIRELESS

#include "ble_midi.h"
#include "midi_core.h"

#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "esp_log.h"

static const char *TAG = "ble_midi";

#define BLE_MIDI_DEVICE_NAME  "Amysynth"
#define PACKET_HEADER_BYTES   1
#define HIGH_BIT              0x80u
#define ATT_SUCCESS           0

#define MIDI_IO_FLAGS_REQUIRED_BY_SPEC \
    (BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_NOTIFY)
#define MIDI_IO_FLAGS_REQUIRE_PAIRING \
    (BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_WRITE_ENC)

void ble_store_config_init(void);

static const ble_uuid128_t s_midi_service_uuid =
    BLE_UUID128_INIT(0x00, 0xC7, 0xC4, 0x4E, 0xE3, 0x6C, 0x51, 0xA7,
                     0x33, 0x4B, 0xE8, 0xED, 0x5A, 0x0E, 0xB8, 0x03);
static const ble_uuid128_t s_midi_io_characteristic_uuid =
    BLE_UUID128_INIT(0xF3, 0x6B, 0x10, 0x9D, 0x66, 0xF2, 0xA9, 0xA1,
                     0x12, 0x41, 0x68, 0x38, 0xDB, 0xE5, 0x72, 0x77);

static volatile bool s_connected = false;
static volatile bool s_synced_with_controller = false;
static volatile bool s_advertising_blocked = false;
static void (*s_disconnect_cb)(void) = 0;
static uint8_t s_own_addr_type = 0;

static uint8_t s_received_packet[BLE_ATT_ATTR_MAX_LEN];

static void ble_midi_advertise(void);

static void feed_midi_without_framing(const uint8_t *packet, uint16_t len)
{
    bool previous_was_timestamp = false;
    for (uint16_t i = PACKET_HEADER_BYTES; i < len; i++) {
        bool is_timestamp = (packet[i] & HIGH_BIT) && !previous_was_timestamp;
        if (!is_timestamp) {
            midi_core_feed(&packet[i], 1);
        }
        previous_was_timestamp = is_timestamp;
    }
}

static int receive_midi_packet(const struct os_mbuf *packet)
{
    uint16_t len = 0;
    int rc = ble_hs_mbuf_to_flat(packet, s_received_packet, sizeof(s_received_packet), &len);
    if (rc != 0) return BLE_ATT_ERR_INSUFFICIENT_RES;
#if CONFIG_SYNTH_BLE_MIDI_LOG
    ESP_LOGI(TAG, "rx %u bytes", (unsigned)len);
#endif
    feed_midi_without_framing(s_received_packet, len);
    return ATT_SUCCESS;
}

static int midi_io_access(uint16_t conn_handle, uint16_t attr_handle,
                          struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle; (void)attr_handle; (void)arg;

    switch (ctxt->op) {
        case BLE_GATT_ACCESS_OP_READ_CHR:
            return ATT_SUCCESS;
        case BLE_GATT_ACCESS_OP_WRITE_CHR:
            return receive_midi_packet(ctxt->om);
        default:
            return BLE_ATT_ERR_UNLIKELY;
    }
}

static const struct ble_gatt_svc_def s_gatt_services[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &s_midi_service_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid      = &s_midi_io_characteristic_uuid.u,
                .access_cb = midi_io_access,
                .flags     = MIDI_IO_FLAGS_REQUIRED_BY_SPEC | MIDI_IO_FLAGS_REQUIRE_PAIRING,
            },
            { 0 }
        },
    },
    { 0 }
};

static void forget_bond_with(uint16_t conn_handle)
{
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(conn_handle, &desc) == 0) {
        ble_store_util_delete_peer(&desc.peer_id_addr);
    }
}

static int ble_midi_gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status == 0) {
                s_connected = true;
                midi_core_reset();
                ESP_LOGI(TAG, "central connected");
            } else {
                ESP_LOGW(TAG, "connect failed (%d), re-advertising",
                         event->connect.status);
                ble_midi_advertise();
            }
            return 0;

        case BLE_GAP_EVENT_DISCONNECT:
            s_connected = false;
            ESP_LOGI(TAG, "central disconnected (reason %d)",
                     event->disconnect.reason);
            if (s_disconnect_cb) s_disconnect_cb();
            ble_midi_advertise();
            return 0;

        case BLE_GAP_EVENT_ADV_COMPLETE:
            ble_midi_advertise();
            return 0;

        case BLE_GAP_EVENT_REPEAT_PAIRING:
            forget_bond_with(event->repeat_pairing.conn_handle);
            return BLE_GAP_REPEAT_PAIRING_RETRY;

        default:
            return 0;
    }
}

static void ble_midi_advertise(void)
{
    if (s_advertising_blocked || !ble_hs_synced()) return;

    struct ble_hs_adv_fields advertisement = { 0 };
    advertisement.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    advertisement.uuids128 = &s_midi_service_uuid;
    advertisement.num_uuids128 = 1;
    advertisement.uuids128_is_complete = 1;
    int rc = ble_gap_adv_set_fields(&advertisement);
    if (rc != 0) {
        ESP_LOGE(TAG, "adv_set_fields rc=%d", rc);
        return;
    }

    struct ble_hs_adv_fields scan_response = { 0 };
    scan_response.name = (const uint8_t *)BLE_MIDI_DEVICE_NAME;
    scan_response.name_len = sizeof(BLE_MIDI_DEVICE_NAME) - 1;
    scan_response.name_is_complete = 1;
    rc = ble_gap_adv_rsp_set_fields(&scan_response);
    if (rc != 0) {
        ESP_LOGE(TAG, "adv_rsp_set_fields rc=%d", rc);
        return;
    }

    struct ble_gap_adv_params connectable = { 0 };
    connectable.conn_mode = BLE_GAP_CONN_MODE_UND;
    connectable.disc_mode = BLE_GAP_DISC_MODE_GEN;
    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER,
                           &connectable, ble_midi_gap_event, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "adv_start rc=%d", rc);
    }
}

static void ble_midi_on_sync(void)
{
    const int prefer_random_address = 0;
    const int use_privacy = 0;

    int rc = ble_hs_util_ensure_addr(prefer_random_address);
    if (rc != 0) {
        ESP_LOGE(TAG, "ensure_addr rc=%d", rc);
        return;
    }
    rc = ble_hs_id_infer_auto(use_privacy, &s_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "infer_auto rc=%d", rc);
        return;
    }
    s_synced_with_controller = true;
    ble_midi_advertise();
    ESP_LOGI(TAG, "advertising as \"%s\"", BLE_MIDI_DEVICE_NAME);
}

static void ble_midi_on_reset(int reason)
{
    s_connected = false;
    s_synced_with_controller = false;
    ESP_LOGW(TAG, "host reset, reason %d", reason);
}

static void configure_just_works_bonding(void)
{
    ble_hs_cfg.sm_io_cap  = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm    = 0;
    ble_hs_cfg.sm_sc      = 1;
    ble_hs_cfg.sm_our_key_dist   |= BLE_SM_PAIR_KEY_DIST_ENC;
    ble_hs_cfg.sm_their_key_dist |= BLE_SM_PAIR_KEY_DIST_ENC;
}

int ble_midi_setup(void)
{
    s_connected = false;
    s_synced_with_controller = false;
    s_advertising_blocked = false;

    ble_hs_cfg.sync_cb  = ble_midi_on_sync;
    ble_hs_cfg.reset_cb = ble_midi_on_reset;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    configure_just_works_bonding();

    ble_svc_gap_init();
    ble_svc_gatt_init();

    int rc = ble_gatts_count_cfg(s_gatt_services);
    if (rc != 0) return rc;
    rc = ble_gatts_add_svcs(s_gatt_services);
    if (rc != 0) return rc;
    rc = ble_svc_gap_device_name_set(BLE_MIDI_DEVICE_NAME);
    if (rc != 0) return rc;

    ble_store_config_init();
    return 0;
}

void ble_midi_host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

bool ble_midi_connected(void)
{
    return s_connected;
}

bool ble_midi_synced_with_controller(void)
{
    return s_synced_with_controller;
}

void ble_midi_block_advertising(void)
{
    s_advertising_blocked = true;
}

void ble_midi_set_disconnect_cb(void (*cb)(void))
{
    s_disconnect_cb = cb;
}

#endif

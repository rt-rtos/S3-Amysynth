#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

int ble_midi_setup(void);

void ble_midi_host_task(void *param);

bool ble_midi_connected(void);

bool ble_midi_synced_with_controller(void);

void ble_midi_block_advertising(void);

void ble_midi_set_disconnect_cb(void (*cb)(void));

#ifdef __cplusplus
}
#endif

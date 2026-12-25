#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RADIO_OFF = 0,
    RADIO_STARTING,
    RADIO_ACTIVE,
    RADIO_STOPPING,
    RADIO_FAILED_RAM,
    RADIO_FAILED_ERR,
} radio_state_t;

typedef struct {
    void (*session_start)(void);
    void (*session_stop)(void);
    void (*peer_disconnect_on_ble_host_task)(void);
} radio_hooks_t;

void radio_manager_init(const radio_hooks_t *hooks);

void radio_manager_request_start(void);
void radio_manager_request_stop(void);

void radio_manager_service(void);

radio_state_t radio_manager_state(void);
bool          radio_manager_connected(void);

#ifdef __cplusplus
}
#endif

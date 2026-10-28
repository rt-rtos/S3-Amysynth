#pragma once

/* ── External control module link ──────────────────────────────────────────
 * UART1 link to the control module (frames per ext_ctrl_proto.h). One task
 * reads the module's frames and hands INPUT to the scheme layer
 * (ui_ext_scheme.h), tracks presence from HELLO/HB, and sends CTX back while
 * the module is present. The link knows nothing about what a control means.
 *
 * Execution context: the `ext_ctrl` task is a Core-0 input task beside the
 * button and encoder tasks and follows their rule (ui_mixer_quick.h): it
 * calls synth_ui directly, setters go through amy_helpers, never
 * amy_queue_lock. Not on the render path. With no module attached the task
 * only waits on the UART. */

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Install the UART1 driver and start the task. Call once, from a Core-0 init
 * task after synth_ui is up. Returns ESP_OK, or the driver/task error with
 * nothing left installed; the firmware runs on without the module. */
esp_err_t ext_ctrl_init(void);

/* True while the module's HELLO/HB frames arrive. Any task. */
bool ext_ctrl_present(void);

#ifdef __cplusplus
}
#endif

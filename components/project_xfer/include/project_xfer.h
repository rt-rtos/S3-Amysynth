#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*project_xfer_reply_fn)(const char *line);
typedef void (*project_xfer_line_fn)(const char *line);

#define PROJECT_XFER_REQUEST_PREFIX    "P>"
#define PROJECT_XFER_DATA_REPLY_PREFIX "P< d "

#define PROJECT_XFER_LINE_MAX       256
#define PROJECT_XFER_MAX_FILE_BYTES 65536

/* Call from one task only: the upload state has no lock. reply is also called later, on the UI task. */
void project_xfer_handle_request(const char *line, project_xfer_reply_fn reply);

esp_err_t project_xfer_start_uart0_reader(project_xfer_line_fn handle_non_request_line);

#ifdef __cplusplus
}
#endif

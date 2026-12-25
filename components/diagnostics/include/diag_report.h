#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*diag_reporter_fn)(void);

void diag_init(void);
bool diag_register_reporter(const char *static_name, diag_reporter_fn report);
void diag_report_all(void);
uint32_t diag_report_interval_ms(void);

#ifdef __cplusplus
}
#endif

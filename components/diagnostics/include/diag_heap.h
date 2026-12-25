#pragma once
#include "sdkconfig.h"

#if CONFIG_AMYSYNTH_HEAP_CHECK

#include "esp_heap_caps.h"
#include "esp_log.h"

#define DIAG_HEAP_CHECK(label) do { \
    if (!heap_caps_check_integrity_all(true)) { \
        ESP_LOGE("heapchk", "HEAP CORRUPT detected at: %s", (label)); \
    } else { \
        ESP_LOGI("heapchk", "HEAP OK at: %s", (label)); \
    } \
} while (0)

#else

#define DIAG_HEAP_CHECK(label) do { (void)(label); } while (0)

#endif

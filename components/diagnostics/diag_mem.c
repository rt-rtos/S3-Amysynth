#include "diag_mem.h"

#include <inttypes.h>
#include "esp_memory_utils.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

static const char *TAG = "diag_mem";

#define MAX_TRACKED_ALLOCATIONS 16

typedef struct {
    const char *name;
    const void *address;
    size_t      bytes;
} tracked_allocation_t;

static tracked_allocation_t s_allocations[MAX_TRACKED_ALLOCATIONS];
static uint8_t s_num_allocations = 0;

const char *diag_mem_region(const void *address)
{
    if (address == NULL) return "(null)";
    if (esp_ptr_in_dram(address)) return "DRAM";
    if (esp_ptr_external_ram(address)) return "PSRAM";
    if (esp_ptr_in_iram(address)) return "IRAM";
    if (esp_ptr_in_drom(address)) return "DROM/flash";
    if (esp_ptr_in_rtc_dram_fast(address)) return "RTC-DRAM";
    if (esp_ptr_in_rtc_iram_fast(address)) return "RTC-IRAM";
    if (esp_ptr_in_rtc_slow(address)) return "RTC-slow";
    if (esp_ptr_executable(address)) return "text/flash-XIP";
    return "?";
}

bool diag_mem_track(const char *static_name, const void *address, size_t bytes)
{
    if (s_num_allocations >= MAX_TRACKED_ALLOCATIONS) {
        ESP_LOGW(TAG, "table full (%d), not tracking '%s'",
                 MAX_TRACKED_ALLOCATIONS, static_name ? static_name : "?");
        return false;
    }
    s_allocations[s_num_allocations].name    = static_name ? static_name : "?";
    s_allocations[s_num_allocations].address = address;
    s_allocations[s_num_allocations].bytes   = bytes;
    s_num_allocations++;
    return true;
}

void diag_mem_report(void)
{
    ESP_LOGI(TAG, "placement map: name              addr       region        size");
    for (uint8_t i = 0; i < s_num_allocations; i++) {
        const tracked_allocation_t *allocation = &s_allocations[i];
        if (allocation->address == NULL) {
            ESP_LOGW(TAG, "  %-16s (failed - allocation returned NULL)", allocation->name);
            continue;
        }
        ESP_LOGI(TAG, "  %-16s %p %-13s %6u KB",
                 allocation->name, allocation->address, diag_mem_region(allocation->address),
                 (unsigned)(allocation->bytes / 1024u));
    }

    ESP_LOGI(TAG,
             "placement heap: internal free=%u largest=%u | psram free=%u largest=%u"
             " | dma free=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA));
}

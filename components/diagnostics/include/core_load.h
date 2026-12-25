#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "sdkconfig.h"

#define CORE_LOAD_NUM_CORES CONFIG_FREERTOS_NUMBER_OF_CORES

bool core_load_end_window(uint8_t busy_pct[CORE_LOAD_NUM_CORES]);
bool core_load_last_window(uint8_t busy_pct[CORE_LOAD_NUM_CORES]);

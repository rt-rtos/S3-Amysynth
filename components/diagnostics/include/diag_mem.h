#pragma once
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

const char *diag_mem_region(const void *address);
bool diag_mem_track(const char *static_name, const void *address, size_t bytes);
void diag_mem_report(void);

#ifdef __cplusplus
}
#endif

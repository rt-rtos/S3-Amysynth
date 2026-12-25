#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROJECT_FS_BASE "/proj"

bool project_fs_init(void);

bool project_fs_ok(void);

bool project_fs_stats(size_t *total_bytes, size_t *used_bytes);

#ifdef __cplusplus
}
#endif

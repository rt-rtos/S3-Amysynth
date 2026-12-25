#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char    *name;
    const uint8_t *image;
    size_t         image_len;
} project_template_t;

size_t project_templates_count(void);

const char *project_templates_name(size_t index);

bool project_templates_load(size_t index);

#ifdef __cplusplus
}
#endif

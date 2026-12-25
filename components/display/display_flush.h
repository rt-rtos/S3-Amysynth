#pragma once

#include "u8g2.h"

#ifdef __cplusplus
extern "C" {
#endif

void display_flush_init(void);

/* Only from the task that draws: the u8g2 buffer and the panel shadow have no lock. */
void display_flush(u8g2_t *u8g2);

void display_flush_invalidate(void);

#ifdef __cplusplus
}
#endif

#pragma once

#include <stdint.h>

static inline uint32_t xorshift32_next(uint32_t *state)
{
    uint32_t next = *state;
    next ^= next << 13;
    next ^= next >> 17;
    next ^= next << 5;
    return *state = next;
}

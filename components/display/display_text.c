#include "display_text.h"
#include <stdio.h>

#define ROUNDS_TO_1000_HZ    999.5f
#define ROUNDS_TO_10_0_KHZ  9950.0f

void display_hz_label(char out[HZ_LABEL_SIZE], float hz)
{
    if (hz < ROUNDS_TO_1000_HZ)       snprintf(out, HZ_LABEL_SIZE, "%u", (unsigned)(hz + 0.5f));
    else if (hz < ROUNDS_TO_10_0_KHZ) snprintf(out, HZ_LABEL_SIZE, "%.1fk", (double)(hz / 1000.0f));
    else                              snprintf(out, HZ_LABEL_SIZE, "%uk", (unsigned)(hz / 1000.0f + 0.5f));
}

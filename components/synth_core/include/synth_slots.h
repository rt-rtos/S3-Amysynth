#pragma once

#include "sdkconfig.h"
#include "seq_model.h"

#define SYNTH_SLOT_NONE        0
#define SEQ_ARP_SYNTH          (SYNTH_SLOT_NONE + 1)
#define DRONE_SYNTH_MAIN       (SEQ_ARP_SYNTH + 1)
#define DRONE_SYNTH_SUB        (DRONE_SYNTH_MAIN + 1)
#define SEQ_DRUM_SYNTH_BASE    (DRONE_SYNTH_SUB + 1)
#define LIVE_SYNTH             (SEQ_DRUM_SYNTH_BASE + SEQ_MAX_TRACKS)
#define CLIP_SYNTH_BASE        (LIVE_SYNTH + 1)
#define CLIP_SLOT_COUNT        2
#define DROP_SYNTH             (CLIP_SYNTH_BASE + CLIP_SLOT_COUNT)
#define DROP_SUB_SYNTH         (DROP_SYNTH + 1)
#define SEQ_MEL_SYNTH_BASE     (DROP_SUB_SYNTH + 1)

#define SEQ_MEL_SLOT_COUNT     CONFIG_SEQ_MEL_SLOT_COUNT
#define SYNTH_SLOT_COUNT       (SEQ_MEL_SYNTH_BASE + SEQ_MEL_SLOT_COUNT)
#define SEQ_LAST_SYNTH         (SYNTH_SLOT_COUNT - 1)

#if CONFIG_SEQ_LFO_SHARED
#define LFO_SYNTH_COUNT        CONFIG_LFO_SYNTH_MAX
#else
#define LFO_SYNTH_COUNT        0
#endif
#define LFO_SYNTH_BASE         SYNTH_SLOT_COUNT
#define AMY_SYNTH_COUNT        (SYNTH_SLOT_COUNT + LFO_SYNTH_COUNT)
_Static_assert(AMY_SYNTH_COUNT <= 256, "AMY synth numbers are 8-bit (amy_event.synth)");

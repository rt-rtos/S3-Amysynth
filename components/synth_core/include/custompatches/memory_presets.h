#pragma once

#include "sequencer_core.h"
#include "synth_slots.h"

#define WT_BANK_PRESET_BASE      32u
#define WT_BUILDER_PRESET        (WT_BANK_PRESET_BASE + SEQ_PATCH_WAVETABLE_APP_SLOTS)
#define SAMPLE_REC_PRESET        100u
#define CLIP_PRESET_BASE         200u
#define GAMMA9001_FIRST_PRESET   256u
#define GAMMA9001_PRESET_COUNT   136u

#define BLOCKS_TO_APPLY_QUEUED_RESET     1u
#define UNLOAD_SAFETY_MARGIN_BLOCKS      3u
#define BLOCKS_UNTIL_OSCS_RELEASE_PRESET (BLOCKS_TO_APPLY_QUEUED_RESET + UNLOAD_SAFETY_MARGIN_BLOCKS)

_Static_assert(WT_BUILDER_PRESET < SAMPLE_REC_PRESET, "wavetables end below the recording");
_Static_assert(SAMPLE_REC_PRESET < CLIP_PRESET_BASE, "the recording sits below the clips");
_Static_assert(CLIP_PRESET_BASE + CLIP_SLOT_COUNT <= GAMMA9001_FIRST_PRESET, "clips end below AMY's drum bank");

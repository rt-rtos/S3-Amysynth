#include "synth_ui/synth_ui_internal.h"
#include "amy.h"
#include "seq_core_config.h"
#include <stdio.h>

#define PHRASE_OFF_BARS 0
#define PHRASE_LAST_IDX (UI_CLOCK_PHRASE_COUNT - 1)

static const uint8_t s_phrase_bars[UI_CLOCK_PHRASE_COUNT] = {
    [UI_CLOCK_SAVED_PHRASE_OFF]     = PHRASE_OFF_BARS,
    [UI_CLOCK_SAVED_PHRASE_2_BARS]  = 2,
    [UI_CLOCK_SAVED_PHRASE_4_BARS]  = 4,
    [UI_CLOCK_SAVED_PHRASE_8_BARS]  = 8,
    [UI_CLOCK_SAVED_PHRASE_16_BARS] = 16,
    [UI_CLOCK_SAVED_PHRASE_32_BARS] = 32,
};

static uint8_t s_phrase_idx = UI_CLOCK_SAVED_PHRASE_OFF;

static uint8_t clamp_phrase_idx(uint8_t phrase_idx)
{
    return phrase_idx < UI_CLOCK_PHRASE_COUNT ? phrase_idx : PHRASE_LAST_IDX;
}

uint8_t ui_clock_default_phrase_idx(void) { return UI_CLOCK_SAVED_PHRASE_OFF; }

uint8_t ui_clock_phrase_bars(uint8_t phrase_idx)
{
    return s_phrase_bars[clamp_phrase_idx(phrase_idx)];
}

uint8_t ui_clock_get_phrase_idx(void) { return s_phrase_idx; }

void ui_clock_set_phrase_idx(uint8_t phrase_idx)
{
    s_phrase_idx = clamp_phrase_idx(phrase_idx);
}

static unsigned step_number_in_bar(int32_t ticks_into_bar)
{
    return (unsigned)(ticks_into_bar / (int32_t)SEQ_TICKS_PER_STEP + 1);
}

void ui_clock_text(char *out, size_t out_size, int32_t play_ticks, uint8_t phrase_idx)
{
    const int32_t ticks_per_bar = (int32_t)SEQ_TICKS_PER_BAR;

    const bool counting_in = play_ticks < 0;
    if (counting_in) {
        int32_t ticks_into_count_in = play_ticks + ticks_per_bar;
        if (ticks_into_count_in < 0) ticks_into_count_in = 0;
        snprintf(out, out_size, "0.%u", step_number_in_bar(ticks_into_count_in));
        return;
    }

    const unsigned bar_idx     = (unsigned)(play_ticks / ticks_per_bar);
    const unsigned step_number = step_number_in_bar(play_ticks % ticks_per_bar);
    const unsigned phrase_bars = ui_clock_phrase_bars(phrase_idx);
    if (phrase_bars == PHRASE_OFF_BARS) {
        snprintf(out, out_size, "%u.%u", bar_idx + 1, step_number);
    } else {
        snprintf(out, out_size, "%u:%u.%u", bar_idx / phrase_bars + 1,
                 bar_idx % phrase_bars + 1, step_number);
    }
}

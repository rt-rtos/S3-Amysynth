#include "usb_audio_watchdog.h"

#if CONFIG_OUTPUT_WATCHDOG

#include "usb_audio.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define OWD_SCAN_SAMPLES     2048u

#define OWD_CLIPPING_HOLD_MS 500
#define OWD_CLIPPING_POLLS   (OWD_CLIPPING_HOLD_MS / OUTPUT_WD_CALLER_POLL_PERIOD_MS)

#define OWD_LOUD_MEAN        13000
#define OWD_LOUD_HOLD_MS     2500
#define OWD_LOUD_POLLS       (OWD_LOUD_HOLD_MS / OUTPUT_WD_CALLER_POLL_PERIOD_MS)

#define NO_WRITE_IDX         ((size_t)-1)

static size_t   s_last_write_idx = NO_WRITE_IDX;
static uint16_t s_consecutive_clipping_polls;
static uint16_t s_consecutive_loud_polls;
static output_wd_state_t s_state = OUTPUT_WD_OK;

static void count_consecutive(uint16_t *polls, bool over_threshold, uint16_t max_polls)
{
    if (!over_threshold) {
        *polls = 0;
    } else if (*polls < max_polls) {
        ++*polls;
    }
}

void output_wd_poll(void)
{
    int32_t peak, mean;
    size_t write_idx;
    bool has_new_audio = usb_audio_peek_levels(OWD_SCAN_SAMPLES, &peak, &mean, &write_idx)
                         && write_idx != s_last_write_idx;
    if (!has_new_audio) {
        s_consecutive_clipping_polls = 0;
        s_consecutive_loud_polls = 0;
        s_state = OUTPUT_WD_OK;
        return;
    }
    s_last_write_idx = write_idx;

    count_consecutive(&s_consecutive_clipping_polls, peak >= OUTPUT_WD_CLIPPING_PEAK, OWD_CLIPPING_POLLS);
    count_consecutive(&s_consecutive_loud_polls, mean >= OWD_LOUD_MEAN, OWD_LOUD_POLLS);

    if (s_consecutive_clipping_polls >= OWD_CLIPPING_POLLS)  s_state = OUTPUT_WD_CLIPPING;
    else if (s_consecutive_loud_polls >= OWD_LOUD_POLLS)     s_state = OUTPUT_WD_LOUD;
    else                                                     s_state = OUTPUT_WD_OK;
}

output_wd_state_t output_wd_state(void)
{
    return s_state;
}

#endif

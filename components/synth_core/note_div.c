#include "note_div.h"
#include <stdbool.h>

_Static_assert(NOTE_DIV_8BAR == 18 && NOTE_DIV_16BAR == 19,
               "note_div_t values are saved in projects");

#define WHOLE          (4 * NOTE_DIV_PPQ)
#define BARS(count)    ((count) * WHOLE)
#define TRIPLET(ticks) ((ticks) * 2 / 3)
#define DOTTED(ticks)  ((ticks) * 3 / 2)

static const struct { uint16_t ticks; char label[6]; } s_divs[NOTE_DIV_COUNT] = {
    [NOTE_DIV_16BAR] = { BARS(16),            "16BAR" },
    [NOTE_DIV_8BAR]  = { BARS(8),             "8BAR"  },
    [NOTE_DIV_4BAR]  = { BARS(4),             "4BAR"  },
    [NOTE_DIV_2BAR]  = { BARS(2),             "2BAR"  },
    [NOTE_DIV_1_1]   = { WHOLE,               "1/1"   },
    [NOTE_DIV_1_2]   = { WHOLE / 2,           "1/2"   },
    [NOTE_DIV_1_4]   = { WHOLE / 4,           "1/4"   },
    [NOTE_DIV_1_8]   = { WHOLE / 8,           "1/8"   },
    [NOTE_DIV_1_16]  = { WHOLE / 16,          "1/16"  },
    [NOTE_DIV_1_32]  = { WHOLE / 32,          "1/32"  },
    [NOTE_DIV_1_2T]  = { TRIPLET(WHOLE / 2),  "1/2T"  },
    [NOTE_DIV_1_4T]  = { TRIPLET(WHOLE / 4),  "1/4T"  },
    [NOTE_DIV_1_8T]  = { TRIPLET(WHOLE / 8),  "1/8T"  },
    [NOTE_DIV_1_16T] = { TRIPLET(WHOLE / 16), "1/16T" },
    [NOTE_DIV_1_32T] = { TRIPLET(WHOLE / 32), "1/32T" },
    [NOTE_DIV_1_2D]  = { DOTTED(WHOLE / 2),   "1/2D"  },
    [NOTE_DIV_1_4D]  = { DOTTED(WHOLE / 4),   "1/4D"  },
    [NOTE_DIV_1_8D]  = { DOTTED(WHOLE / 8),   "1/8D"  },
    [NOTE_DIV_1_16D] = { DOTTED(WHOLE / 16),  "1/16D" },
    [NOTE_DIV_1_32D] = { DOTTED(WHOLE / 32),  "1/32D" },
};

static const uint8_t s_lfo_picker_order[NOTE_DIV_COUNT] = {
    NOTE_DIV_16BAR, NOTE_DIV_8BAR,
    NOTE_DIV_4BAR, NOTE_DIV_2BAR, NOTE_DIV_1_1, NOTE_DIV_1_2, NOTE_DIV_1_4,
    NOTE_DIV_1_8, NOTE_DIV_1_16, NOTE_DIV_1_32,
    NOTE_DIV_1_2T, NOTE_DIV_1_4T, NOTE_DIV_1_8T, NOTE_DIV_1_16T, NOTE_DIV_1_32T,
    NOTE_DIV_1_2D, NOTE_DIV_1_4D, NOTE_DIV_1_8D, NOTE_DIV_1_16D, NOTE_DIV_1_32D,
};

static inline bool note_div_is_valid(note_div_t div)
{
    return (unsigned)div < NOTE_DIV_COUNT;
}

uint16_t note_div_ticks(note_div_t div)
{
    return note_div_is_valid(div) ? s_divs[div].ticks : s_divs[NOTE_DIV_1_4].ticks;
}

const char *note_div_label(note_div_t div)
{
    return note_div_is_valid(div) ? s_divs[div].label : "?";
}

note_div_t note_div_lfo_picker_step(note_div_t div, int direction)
{
    if (!note_div_is_valid(div)) return NOTE_DIV_1_4;
    unsigned pos = 0;
    while (pos < NOTE_DIV_COUNT - 1u && s_lfo_picker_order[pos] != (uint8_t)div) pos++;
    if (direction > 0)      pos = (pos + 1u) % NOTE_DIV_COUNT;
    else if (direction < 0) pos = (pos + NOTE_DIV_COUNT - 1u) % NOTE_DIV_COUNT;
    return (note_div_t)s_lfo_picker_order[pos];
}

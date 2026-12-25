#pragma once

static inline int ui_turn_direction(int delta)
{
    return (delta > 0) - (delta < 0);
}

static inline int ui_wrap_index(int index, int count)
{
    index %= count;
    return index < 0 ? index + count : index;
}

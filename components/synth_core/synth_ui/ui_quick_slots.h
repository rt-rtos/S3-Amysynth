#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "mixer.h"
#include "ctl_param.h"

#define QUICK_SLOT_COUNT       4
#define QUICK_TARGET_NAME_SIZE 12

enum { QUICK_AXIS_ENCODER_A, QUICK_AXIS_ENCODER_B, QUICK_AXIS_COUNT };

typedef enum { QUICK_PAGE_HOME, QUICK_PAGE_EG, QUICK_PAGE_FILT } quick_page_t;

bool        quick_view_target(mix_src_t *target);

void        quick_slots_set_page(quick_page_t page, bool show_eg1);
bool        quick_slots_encoder_b_is_fine_step(void);

const char *quick_slots_view_name(void);
void        quick_slots_target_name(char name[QUICK_TARGET_NAME_SIZE]);
uint8_t     quick_slots_count(void);
bool        quick_slot_has(uint8_t slot, uint8_t axis);
const char *quick_slot_label(uint8_t slot, uint8_t axis);
void        quick_slot_text(uint8_t slot, uint8_t axis, char text[CTL_PARAM_TEXT_SIZE]);
void        quick_slot_step(uint8_t slot, uint8_t axis, int detents);

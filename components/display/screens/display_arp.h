#pragma once

#include "u8g2.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ARP_VIEW_SLOTS 8

typedef enum {
    ARP_CUR_ENABLE,
    ARP_CUR_MODE,
    ARP_CUR_OCT,
    ARP_CUR_RATE,
    ARP_CUR_GATE,
    ARP_CUR_PORTA,
    ARP_CUR_QUANT,
    ARP_CUR_SLOT0,
    ARP_CUR_COUNT = ARP_CUR_SLOT0 + ARP_VIEW_SLOTS,
} arp_cursor_stop_t;

typedef enum {
    ARP_VIEW_SLOT_EMPTY,
    ARP_VIEW_SLOT_REST,
    ARP_VIEW_SLOT_NOTE,
} arp_view_slot_kind_t;

typedef struct {
    bool        enabled;
    const char *mode_str;
    uint8_t     octaves;
    const char *rate_str;
    uint8_t     gate_pct;
    char        slot_name[ARP_VIEW_SLOTS][4];
    arp_view_slot_kind_t slot_kind[ARP_VIEW_SLOTS];
    uint8_t     cursor;
    bool        editing;
    uint16_t    portamento_ms;
    uint8_t     quant_mode;
    uint16_t    patch;
    bool        patch_select;
    const char *patch_name;
    const char *banner;
} arp_view_t;

void display_arp_draw_frame(u8g2_t *u8g2, const arp_view_t *view);

#ifdef __cplusplus
}
#endif

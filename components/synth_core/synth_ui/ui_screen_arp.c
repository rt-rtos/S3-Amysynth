#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "arp_core.h"
#include "patch_names.h"
#include "seq_clamp.h"
#include "seq_core_config.h"

_Static_assert(ARP_VIEW_SLOTS == ARP_MAX_SLOTS, "display_arp.h mirrors arp_core.h");

#define GATE_PCT_PER_DETENT 5

static uint8_t s_cursor  = ARP_CUR_ENABLE;
static bool    s_editing = false;

static void build_slot_view(arp_view_t *out, uint8_t slot)
{
    int16_t stored_note   = arp_get_slot(slot);
    int16_t sounding_note = arp_get_slot_snapped(slot);
    if (sounding_note >= 0) {
        out->slot_kind[slot] = ARP_VIEW_SLOT_NOTE;
        ui_note_name((uint8_t)sounding_note, out->slot_name[slot]);
    } else {
        out->slot_kind[slot] = stored_note == ARP_SLOT_REST ? ARP_VIEW_SLOT_REST : ARP_VIEW_SLOT_EMPTY;
        out->slot_name[slot][0] = '\0';
    }
}

void arp_build_view(arp_view_t *out)
{
    static const char *s_direction_names[ARP_DIR_COUNT] = {
        [ARP_UP] = "UP", [ARP_DOWN] = "DOWN", [ARP_SLOT_ORDER] = "SLOT",
    };
    out->enabled       = arp_get_enabled();
    out->mode_str      = s_direction_names[arp_get_direction()];
    out->octaves       = arp_get_octaves();
    out->rate_str      = note_div_label(arp_get_rate());
    out->gate_pct      = arp_get_gate_pct();
    for (uint8_t slot = 0; slot < ARP_VIEW_SLOTS; slot++) build_slot_view(out, slot);
    out->cursor        = s_cursor;
    out->editing       = s_editing;
    out->portamento_ms = arp_get_portamento_ms();
    out->quant_mode    = (uint8_t)arp_get_quant_mode();
    out->patch         = arp_get_patch();
    out->patch_select  = ui_state.patch_select_held;
    out->patch_name    = patch_name_for(out->patch);
    out->banner        = ui_solo_banner_text();
}

#define DIRECTION_NAME_HASH_LEN 4

uint32_t arp_view_build_and_hash(arp_view_t *out)
{
    arp_build_view(out);
    uint32_t hash = FNV1A_OFFSET;
    hash = FNV1A_VALUE(hash, out->enabled);
    hash = FNV1A_VALUE(hash, out->octaves);
    hash = FNV1A_VALUE(hash, out->gate_pct);
    hash = FNV1A_VALUE(hash, out->cursor);
    hash = FNV1A_VALUE(hash, out->editing);
    hash = FNV1A_VALUE(hash, out->patch);
    hash = FNV1A_VALUE(hash, out->patch_select);
    hash = FNV1A_VALUE(hash, out->portamento_ms);
    hash = FNV1A_VALUE(hash, out->quant_mode);
    hash = FNV1A_VALUE(hash, out->banner);
    uint8_t rate = (uint8_t)arp_get_rate();
    hash = FNV1A_VALUE(hash, rate);
    hash = fnv1a_bytes(hash, out->mode_str, DIRECTION_NAME_HASH_LEN);
    for (uint8_t slot = 0; slot < ARP_VIEW_SLOTS; slot++) {
        hash = FNV1A_VALUE(hash, out->slot_kind[slot]);
        hash = FNV1A_VALUE(hash, out->slot_name[slot]);
    }
    return hash;
}

static void step_slot(uint8_t slot, int dir)
{
    if (slot >= ARP_VIEW_SLOTS) return;
    bool up = dir > 0;
    int16_t value = arp_get_slot(slot);
    if (value == ARP_SLOT_REST) {
        if (up) arp_set_slot(slot, ARP_SLOT_EMPTY);
    } else if (value == ARP_SLOT_EMPTY) {
        arp_set_slot(slot, up ? (int16_t)arp_get_root_note() : ARP_SLOT_REST);
    } else {
        int note = (int)value + dir;
        arp_set_slot(slot, note < SEQ_MELODIC_NOTE_MIN ? ARP_SLOT_EMPTY : (int16_t)note);
    }
}

static void edit_field_at_cursor(int dir)
{
    switch (s_cursor) {
        case ARP_CUR_ENABLE:
            arp_set_enabled(!arp_get_enabled());
            break;
        case ARP_CUR_MODE:
            arp_set_direction((arp_dir_t)(((int)arp_get_direction() + dir + ARP_DIR_COUNT)
                                          % ARP_DIR_COUNT));
            break;
        case ARP_CUR_OCT:
            arp_set_octaves((uint8_t)SEQ_CLAMP_INT((int)arp_get_octaves() + dir, 1, ARP_OCT_MAX));
            break;
        case ARP_CUR_RATE:
            arp_set_rate((note_div_t)SEQ_CLAMP_INT((int)arp_get_rate() + dir,
                                                   0, NOTE_DIV_STD_COUNT - 1));
            break;
        case ARP_CUR_GATE:
            arp_set_gate_pct((uint8_t)SEQ_CLAMP_INT(
                (int)arp_get_gate_pct() + dir * GATE_PCT_PER_DETENT,
                ARP_GATE_PCT_MIN, ARP_GATE_PCT_MAX));
            break;
        case ARP_CUR_PORTA:
            arp_set_portamento_ms((uint16_t)SEQ_CLAMP_INT((int)arp_get_portamento_ms() + dir,
                                                          0, ARP_PORTAMENTO_MAX_MS));
            break;
        case ARP_CUR_QUANT:
            arp_set_quant_mode((arp_quant_mode_t)(((int)arp_get_quant_mode() + dir + ARP_QUANT_COUNT)
                                                  % ARP_QUANT_COUNT));
            break;
        default:
            step_slot((uint8_t)(s_cursor - ARP_CUR_SLOT0), dir);
            break;
    }
}

void synth_ui_arp_handle_encoder(long delta)
{
    if (delta == 0) return;
    if (s_editing) {
        edit_field_at_cursor(delta > 0 ? 1 : -1);
    } else {
        s_cursor = (uint8_t)SEQ_CLAMP_INT((int)s_cursor + (int)delta, 0, ARP_CUR_COUNT - 1);
    }
    ui_force_redraw = true;
}

void synth_ui_arp_handle_button(void)
{
    s_editing = !s_editing;
    ui_force_redraw = true;
}

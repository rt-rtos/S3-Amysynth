#include "synth_ui/synth_ui_internal.h"
#include "synth_ui/ui_menu_row.h"
#include "synth_ui.h"
#include "sequencer_core.h"
#include "voice_config.h"
#include "amy.h"
#include "seq_clamp.h"
#include <stdio.h>

#define PCM_MODE_ENGINE_DEFAULT 0

typedef enum {
    UNISON_ROW_ENABLE = 0,
    UNISON_ROW_COPIES,
    UNISON_ROW_DETUNE,
    UNISON_ROW_STACK,
    UNISON_ROW_SHIFT,
    UNISON_ROW_SPREAD,
    UNISON_ROW_BLEND,
    UNISON_ROW_FRAME,
    UNISON_ROW_STEREO,
    UNISON_ROW_PHASE,
    UNISON_ROW_BACK,
    UNISON_NUM_ROWS
} unison_row_t;

static menu_item_view_t s_unison_items[UNISON_NUM_ROWS];

static const char *const UNISON_ROW_LABELS[UNISON_NUM_ROWS] = {
    [UNISON_ROW_ENABLE] = "Unison",
    [UNISON_ROW_COPIES] = "Count",
    [UNISON_ROW_DETUNE] = "Detune",
    [UNISON_ROW_STACK]  = "Stack",
    [UNISON_ROW_SHIFT]  = "Shift",
    [UNISON_ROW_SPREAD] = "Spread",
    [UNISON_ROW_BLEND]  = "Blend",
    [UNISON_ROW_FRAME]  = "Frame",
    [UNISON_ROW_STEREO] = "Stereo",
    [UNISON_ROW_PHASE]  = "Phase",
    [UNISON_ROW_BACK]   = "< Back",
};

static const char *const UNISON_STACK_NAMES[] = {
    [VOICE_UNISON_STACK_OFF]     = "Off",
    [VOICE_UNISON_STACK_OCT]     = "Oct",
    [VOICE_UNISON_STACK_SUB]     = "Sub",
    [VOICE_UNISON_STACK_OCT_SUB] = "Oct+Sub",
    [VOICE_UNISON_STACK_FIFTH]   = "5th",
    [VOICE_UNISON_STACK_POWER]   = "Power",
    [VOICE_UNISON_STACK_OCT2]    = "2xOct",
    [VOICE_UNISON_STACK_FOURTH]  = "4th",
    [VOICE_UNISON_STACK_MAJOR]   = "Major",
    [VOICE_UNISON_STACK_MINOR]   = "Minor",
    [VOICE_UNISON_STACK_HARM3]   = "Harm3",
    [VOICE_UNISON_STACK_HARM4]   = "Harm4",
};
_Static_assert(sizeof(UNISON_STACK_NAMES) / sizeof(UNISON_STACK_NAMES[0])
                   == VOICE_UNISON_STACK_COUNT, "one name per stack");

const char *layer_uni_menu_title(void)
{
    static char s_title[20];
    uint8_t     layer       = ui_state.active_layer_idx;
    const char *voice_title = vt_title(layermenu_menu_voice_target());
    if (voice_title)
        snprintf(s_title, sizeof(s_title), "UNISON %s", voice_title);
    else if (sequencer_core_get_patch_scope(layer) == SEQ_PATCH_SCOPE_TRACK)
        snprintf(s_title, sizeof(s_title), "UNISON L%u T%u", (unsigned)(layer + 1u),
                 (unsigned)(ui_state.selected_track + 1u));
    else
        snprintf(s_title, sizeof(s_title), "UNISON L%u", (unsigned)(layer + 1u));
    return s_title;
}

uint8_t layer_uni_menu_item_count(void)
{
    return UNISON_NUM_ROWS;
}

static bool unison_row_applies(uint8_t row, voice_target_kind_t kind,
                               const voice_unison_t *unison)
{
    switch (row) {
    case UNISON_ROW_COPIES: return vt_unison_max_copies(kind) > 0u;
    case UNISON_ROW_FRAME:  return vt_unison_frame_applies(kind);
    case UNISON_ROW_STEREO: return !vt_unison_mono_only(kind);
    case UNISON_ROW_SPREAD: return !vt_unison_mono_only(kind) && unison->stereo;
    default:                return true;
    }
}

static void format_unison_value(char *value, uint8_t row, const voice_unison_t *unison)
{
    switch (row) {
    case UNISON_ROW_ENABLE:
        snprintf(value, MENU_VALUE_LEN, "%s", unison->bypass ? "Off" : "On");
        break;
    case UNISON_ROW_COPIES:
        snprintf(value, MENU_VALUE_LEN, "%u", (unsigned)unison->count);
        break;
    case UNISON_ROW_DETUNE:
        snprintf(value, MENU_VALUE_LEN, "%uc", (unsigned)unison->detune_cents);
        break;
    case UNISON_ROW_STACK: {
        uint8_t stack = unison->stack < VOICE_UNISON_STACK_COUNT ? unison->stack
                                                                 : VOICE_UNISON_STACK_OFF;
        snprintf(value, MENU_VALUE_LEN, "%s", UNISON_STACK_NAMES[stack]);
        break;
    }
    case UNISON_ROW_SHIFT:
        snprintf(value, MENU_VALUE_LEN, "%+d%%", (int)unison->shift - (int)VOICE_UNISON_SHIFT_CENTER);
        break;
    case UNISON_ROW_SPREAD:
        snprintf(value, MENU_VALUE_LEN, "%u%%", (unsigned)unison->spread_pct);
        break;
    case UNISON_ROW_BLEND:
        snprintf(value, MENU_VALUE_LEN, "%u%%", (unsigned)unison->blend_pct);
        break;
    case UNISON_ROW_FRAME:
        snprintf(value, MENU_VALUE_LEN, "%u%%", (unsigned)unison->frame_spread_pct);
        break;
    case UNISON_ROW_STEREO:
        snprintf(value, MENU_VALUE_LEN, "%s", unison->stereo ? "On" : "Off");
        break;
    case UNISON_ROW_PHASE:
        snprintf(value, MENU_VALUE_LEN, "%s", unison->phase_random ? "Random" : "Fixed");
        break;
    default:
        value[0] = '\0';
        break;
    }
}

const menu_item_view_t *layer_uni_menu_build_items(void)
{
    voice_target_kind_t kind = layermenu_menu_voice_target();
    voice_unison_t      unison;
    vt_get_unison(kind, &unison);

    for (uint8_t row = 0; row < UNISON_NUM_ROWS; row++) {
        menu_item_view_t *item = &s_unison_items[row];
        snprintf(item->label, MENU_LABEL_LEN, "%s", UNISON_ROW_LABELS[row]);
        if (row == UNISON_ROW_BACK)
            item->value[0] = '\0';
        else if (!vt_has_unison(kind))
            snprintf(item->value, MENU_VALUE_LEN, "--");
        else if (!unison_row_applies(row, kind, &unison))
            snprintf(item->value, MENU_VALUE_LEN, "n/a");
        else
            format_unison_value(item->value, row, &unison);
    }
    return s_unison_items;
}

bool layer_uni_menu_item_is_back(uint8_t idx)
{
    return idx == UNISON_ROW_BACK;
}

bool layer_uni_menu_handle_click(uint8_t idx)
{
    voice_target_kind_t kind = layermenu_menu_voice_target();
    if (!vt_has_unison(kind) || idx >= UNISON_ROW_BACK) return false;
    voice_unison_t unison;
    vt_get_unison(kind, &unison);
    return unison_row_applies(idx, kind, &unison) && !ui_state.menu_editing;
}

static uint8_t step_clamped(uint8_t value, int delta, unsigned max)
{
    return (uint8_t)SEQ_CLAMP_INT((int)value + delta, 0, (int)max);
}

static bool set_copies_per_stack_note(voice_unison_t *unison, int copies_per_note,
                                      int max_copies)
{
    int stack_notes         = voice_unison_stack_notes(unison->stack);
    int max_copies_per_note = max_copies / stack_notes;
    if (max_copies_per_note == 0) return false;
    unison->count =
        (uint8_t)(SEQ_CLAMP_INT(copies_per_note, 1, max_copies_per_note) * stack_notes);
    return true;
}

void layer_uni_menu_edit_value(uint8_t idx, int delta)
{
    voice_target_kind_t kind = layermenu_menu_voice_target();
    if (!vt_has_unison(kind) || delta == 0) return;
    voice_unison_t unison;
    vt_get_unison(kind, &unison);
    if (!unison_row_applies(idx, kind, &unison)) return;

    switch (idx) {
    case UNISON_ROW_ENABLE:
        unison.bypass = !unison.bypass;
        break;
    case UNISON_ROW_COPIES: {
        int dir             = (delta > 0) ? 1 : -1;
        int copies_per_note = unison.count / voice_unison_stack_notes(unison.stack);
        if (!set_copies_per_stack_note(&unison, copies_per_note + dir,
                                       vt_unison_max_copies(kind))) return;
        break;
    }
    case UNISON_ROW_DETUNE:
        unison.detune_cents = step_clamped(unison.detune_cents, delta, VOICE_UNISON_MAX_DETUNE);
        break;
    case UNISON_ROW_STACK:
        unison.stack = step_clamped(unison.stack, delta, VOICE_UNISON_MAX_STACK);
        (void)set_copies_per_stack_note(&unison,
                                        unison.count / voice_unison_stack_notes(unison.stack),
                                        vt_unison_max_copies(kind));
        break;
    case UNISON_ROW_SHIFT:
        unison.shift = step_clamped(unison.shift, delta, VOICE_UNISON_MAX_SHIFT);
        break;
    case UNISON_ROW_SPREAD:
        unison.spread_pct = step_clamped(unison.spread_pct, delta, 100u);
        break;
    case UNISON_ROW_BLEND:
        unison.blend_pct = step_clamped(unison.blend_pct, delta, 100u);
        break;
    case UNISON_ROW_FRAME:
        unison.frame_spread_pct =
            step_clamped(unison.frame_spread_pct, delta, VOICE_UNISON_MAX_FRAME_SPREAD);
        break;
    case UNISON_ROW_STEREO:
        unison.stereo = !unison.stereo;
        break;
    case UNISON_ROW_PHASE:
        unison.phase_random = !unison.phase_random;
        break;
    default:
        return;
    }
    vt_set_unison(kind, &unison);
}

typedef enum {
    PCM_ROW_MODE = 0,
    PCM_ROW_BACK,
    PCM_NUM_ROWS
} pcm_row_t;

static menu_item_view_t s_pcm_items[PCM_NUM_ROWS];

static const char *const PCM_MODE_NAMES[] = {
    [PCM_MODE_ENGINE_DEFAULT] = "DFLT",
    [PCM_PLAY]                = "PLAY",
    [PCM_LOOP]                = "LOOP",
    [PCM_LOOP_STOP]           = "LOOPST",
    [PCM_LOOP_FOREVER]        = "FRVR",
};
#define PCM_MODE_COUNT ((int)(sizeof(PCM_MODE_NAMES) / sizeof(PCM_MODE_NAMES[0])))

const char *layer_pcm_menu_title(void)
{
    static char s_title[20];
    snprintf(s_title, sizeof(s_title), "PCM L%u T%u",
             (unsigned)(ui_state.active_layer_idx + 1u),
             (unsigned)(ui_state.selected_track + 1u));
    return s_title;
}

uint8_t layer_pcm_menu_item_count(void)
{
    return PCM_NUM_ROWS;
}

const menu_item_view_t *layer_pcm_menu_build_items(void)
{
    uint8_t mode = sequencer_core_get_drum_pcm_mode(ui_state.active_layer_idx,
                                                    ui_state.selected_track);
    if (mode >= PCM_MODE_COUNT) mode = PCM_MODE_ENGINE_DEFAULT;
    menu_row_set(&s_pcm_items[PCM_ROW_MODE], "Mode", "%s", PCM_MODE_NAMES[mode]);
    menu_row_set_action(&s_pcm_items[PCM_ROW_BACK], "< Back");
    return s_pcm_items;
}

bool layer_pcm_menu_item_is_back(uint8_t idx)
{
    return idx == PCM_ROW_BACK;
}

bool layer_pcm_menu_handle_click(uint8_t idx)
{
    return idx == PCM_ROW_MODE && !ui_state.menu_editing;
}

void layer_pcm_menu_edit_value(uint8_t idx, int delta)
{
    if (idx != PCM_ROW_MODE || delta == 0) return;
    uint8_t layer = ui_state.active_layer_idx;
    uint8_t track = ui_state.selected_track;
    int     dir   = (delta > 0) ? 1 : -1;
    int     mode  = (sequencer_core_get_drum_pcm_mode(layer, track) + dir) % PCM_MODE_COUNT;
    if (mode < 0) mode += PCM_MODE_COUNT;
    sequencer_core_set_drum_pcm_mode(layer, track, (uint8_t)mode);
}

#include "sdkconfig.h"
#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "sequencer_core.h"
#include "arp_core.h"
#include "custompatches/drone_core.h"
#include "custompatches/drone_std_core.h"
#include "custompatches/clip_player.h"
#include "quantizer.h"
#include "amy_fx.h"
#include "seq_clamp.h"
#include "transport_stop.h"
#if CONFIG_SYNTH_PROJECT_STORE
#include "project_fs.h"
#endif
#if CONFIG_SYNTH_WIRELESS
#include "radio_manager.h"
#endif
#include "esp_log.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "synth_ui";

/* ════════════════════════════════════════════════════════════════════════
 *  MENU OVERLAY
 * ════════════════════════════════════════════════════════════════════════
 * A small modal list. Items are either ACTIONS (run on click) or VALUE items
 * (click to enter editing, encoder changes the value, click to exit). The model
 * is a static table; values are read/written live from sequencer_core, arp_core
 * and the per-bus FX caches.
 *
 * This file owns the page state (main list plus the sub-pages dived into from
 * it) and routes encoder/button input to the active page; every page shares
 * seq_state.menu_cursor/menu_editing. */

typedef enum {
    MI_TRANSPORT,         /* first row: the Play/Stop toggle */
#if CONFIG_SYNTH_DEV_MENU
    MI_DEV,               /* DEV menu (temporary controls) */
#endif
    MI_LAYER_MENU,        /* dive row: everything scoped to the active layer.
                           * Near the top: the most-visited page (mute/solo). */
    MI_SCREEN_SEQ,
    MI_SCREEN_MIXER,
    MI_SCREEN_ARP,
    MI_SCREEN_DROP,
    MI_SCREEN_DRONE,
    MI_SCREEN_PROG,
#if CONFIG_SYNTH_CUSTOM_FM
    MI_SCREEN_FM,
#endif
#if CONFIG_SYNTH_CUSTOM_WT
    MI_SCREEN_WT,
#endif
    MI_BPM,
    MI_QUANT_ENABLED,
    MI_QUANT_SCALE,
    MI_QUANT_ROOT,
    MI_ARP_ENABLED,
    MI_DRONE_ENABLED,     /* normal drone (drone_std_core) */
    MI_STUTTER_ENABLED,   /* stutter drone (drone_core)    */
    MI_DRUM_ENGINE,
    MI_ADD_LAYER,
    MI_REMOVE_LAYER,
    MI_CHORDS,
    MI_BOUNCE,
    MI_PROGGEN,
    MI_FX_MENU,
    MI_SETTINGS,
#if CONFIG_SYNTH_PROJECT_STORE
    MI_PROJECTS,
#endif
#if CONFIG_SYNTH_WIRELESS
    MI_WIRELESS,
#endif
    MI_VOLUME,
    MI_COUNT
} menu_item_id_t;

static menu_item_view_t s_menu_items[MI_COUNT];

/* Page state: false = main list, true = the FX hub (one row per AMY bus). The
 * main-page cursor is parked here while the hub is open so Back restores it. */
static bool    s_fx_page = false;
static uint8_t s_main_cursor = 0;
/* The per-bus FX page is the hub's sub-page; it parks the hub cursor so Back
 * lands on the bus row it came from. */
static bool    s_fxbus_page = false;
static uint8_t s_fxhub_cursor = 0;
/* The Dynamics page is the hub's other sub-page (item model in
 * ui_screen_dyn.c); Back lands on its hub row through s_fxhub_cursor. */
static bool    s_dyn_page = false;
/* Settings page (item model in ui_screen_settings.c). */
static bool    s_settings_page = false;
/* Per-layer page (item model in ui_screen_layermenu.c). */
static bool    s_layer_page = false;
/* The Layer page's sub-pages (item model in ui_screen_layer_sub.c). Back
 * lands on the dive row by id, since the Layer page's row list is dynamic. */
static bool    s_layer_uni_page = false;
static bool    s_layer_pcm_page = false;
#if CONFIG_SYNTH_PROJECT_STORE
static bool    s_projects_page = false;
#endif
/* Chord-preset editor page (item model in ui_screen_chords.c). */
static bool    s_chords_page = false;
/* Loop-bounce page (item model in ui_screen_bounce.c). */
static bool    s_bounce_page = false;
/* Progression-generator page (item model in ui_screen_proggen.c). */
static bool    s_proggen_page = false;
#if CONFIG_SYNTH_WIRELESS
/* BLE MIDI session page (item model in ui_screen_wireless.c). */
static bool    s_wireless_page = false;
#endif

/* Title for the menu overlay's header bar (drawn by ui_view_resolve.c). */
const char *menu_page_title(void)
{
    if (s_layer_page) return layermenu_menu_title();
    if (s_layer_uni_page) return layer_uni_menu_title();
    if (s_layer_pcm_page) return layer_pcm_menu_title();
    if (s_fxbus_page) return fx_menu_title();
    if (s_dyn_page) return "DYNAMICS";
    if (s_fx_page) return "GLOBAL FX";
    if (s_settings_page) return "SETTINGS";
#if CONFIG_SYNTH_PROJECT_STORE
    if (s_projects_page) return "PROJECTS";
#endif
    if (s_chords_page) return chords_menu_title();
    if (s_bounce_page) return bounce_menu_title();
    if (s_proggen_page) return proggen_menu_title();
#if CONFIG_SYNTH_WIRELESS
    if (s_wireless_page) return "WIRELESS";
#endif
    return "MENU";
}

/* True while the overlay is showing the Bounce page; the page's redraw pump
 * runs only then (see bounce_menu_service). */
bool menu_bounce_page_open(void)
{
    return seq_state.menu_open && s_bounce_page;
}

/* True while the overlay is showing its Wireless page. The editors bind to the
 * live-play voice on this, since the page is not a ui_mode. It stays true while
 * an editor draws over the overlay (the menu is still open underneath), which
 * is what makes the filter tab and the editor cycle route to the same target as
 * the ADSR tab. Defined unconditionally so callers need no build-time guard. */
bool synth_ui_wireless_page_is_open(void)
{
#if CONFIG_SYNTH_WIRELESS
    return seq_state.menu_open && s_wireless_page;
#else
    return false;
#endif
}

/* Format the current value of each menu item into the flat view array. */
void menu_build_view(menu_view_t *out)
{
    if (s_layer_page) {
        out->items   = layermenu_menu_build_items();
        out->count   = layermenu_menu_item_count();
        /* Clamped on the view only: this path must stay side-effect-free, and
         * the row list shrinks when the last solo is cleared elsewhere. The
         * input handlers pull seq_state.menu_cursor itself back into range. */
        out->cursor  = (seq_state.menu_cursor < out->count)
                       ? seq_state.menu_cursor : (uint8_t)(out->count - 1u);
        out->editing = seq_state.menu_editing;
        return;
    }
    if (s_layer_uni_page) {
        out->items   = layer_uni_menu_build_items();
        out->count   = layer_uni_menu_item_count();
        out->cursor  = seq_state.menu_cursor;
        out->editing = seq_state.menu_editing;
        return;
    }
    if (s_layer_pcm_page) {
        out->items   = layer_pcm_menu_build_items();
        out->count   = layer_pcm_menu_item_count();
        out->cursor  = seq_state.menu_cursor;
        out->editing = seq_state.menu_editing;
        return;
    }
    if (s_fxbus_page) {
        out->items   = fx_menu_build_items();
        out->count   = fx_menu_item_count();
        out->cursor  = seq_state.menu_cursor;
        out->editing = seq_state.menu_editing;
        return;
    }
    if (s_dyn_page) {
        out->items   = dyn_menu_build_items();
        out->count   = dyn_menu_item_count();
        out->cursor  = seq_state.menu_cursor;
        out->editing = seq_state.menu_editing;
        return;
    }
    if (s_fx_page) {
        out->items   = fxhub_build_items();
        out->count   = fxhub_item_count();
        out->cursor  = seq_state.menu_cursor;
        out->editing = seq_state.menu_editing;
        return;
    }
    if (s_settings_page) {
        out->items   = settings_menu_build_items();
        out->count   = settings_menu_item_count();
        out->cursor  = seq_state.menu_cursor;
        out->editing = seq_state.menu_editing;
        return;
    }
#if CONFIG_SYNTH_PROJECT_STORE
    if (s_projects_page) {
        out->items   = projects_menu_build_items();
        out->count   = projects_menu_item_count();
        out->cursor  = seq_state.menu_cursor;
        out->editing = seq_state.menu_editing;
        return;
    }
#endif
    if (s_chords_page) {
        out->items   = chords_menu_build_items();
        out->count   = chords_menu_item_count();
        out->cursor  = seq_state.menu_cursor;
        out->editing = seq_state.menu_editing;
        return;
    }
    if (s_bounce_page) {
        out->items   = bounce_menu_build_items();
        out->count   = bounce_menu_item_count();
        out->cursor  = seq_state.menu_cursor;
        out->editing = seq_state.menu_editing;
        return;
    }
    if (s_proggen_page) {
        out->items   = proggen_menu_build_items();
        out->count   = proggen_menu_item_count();
        out->cursor  = seq_state.menu_cursor;
        out->editing = seq_state.menu_editing;
        return;
    }
#if CONFIG_SYNTH_WIRELESS
    if (s_wireless_page) {
        out->items   = wireless_menu_build_items();
        out->count   = wireless_menu_item_count();
        out->cursor  = seq_state.menu_cursor;
        out->editing = seq_state.menu_editing;
        return;
    }
#endif

    for (int i = 0; i < MI_COUNT; i++) {
        s_menu_items[i].value[0] = '\0';
    }

    snprintf(s_menu_items[MI_TRANSPORT].label, MENU_LABEL_LEN, "%s",
             !seq_state.playing ? "Play"
             : transport_stop_is_armed() ? "Stop.." : "Stop");
#if CONFIG_SYNTH_DEV_MENU
    snprintf(s_menu_items[MI_DEV].label, MENU_LABEL_LEN, "DEV");
#endif
    snprintf(s_menu_items[MI_SCREEN_SEQ].label, MENU_LABEL_LEN, "Sequencer");
    snprintf(s_menu_items[MI_SCREEN_MIXER].label, MENU_LABEL_LEN, "Mixer");
    snprintf(s_menu_items[MI_SCREEN_ARP].label, MENU_LABEL_LEN, "Arpeggiator");
    snprintf(s_menu_items[MI_SCREEN_DROP].label, MENU_LABEL_LEN, "Ball Drop");
    snprintf(s_menu_items[MI_SCREEN_DRONE].label, MENU_LABEL_LEN, "Drones");
    snprintf(s_menu_items[MI_SCREEN_PROG].label, MENU_LABEL_LEN, "Progression");
#if CONFIG_SYNTH_CUSTOM_FM
    snprintf(s_menu_items[MI_SCREEN_FM].label, MENU_LABEL_LEN, "FM");
#endif
#if CONFIG_SYNTH_CUSTOM_WT
    snprintf(s_menu_items[MI_SCREEN_WT].label, MENU_LABEL_LEN, "Wavetable");
#endif

    snprintf(s_menu_items[MI_BPM].label, MENU_LABEL_LEN, "BPM");
    snprintf(s_menu_items[MI_BPM].value, MENU_VALUE_LEN, "%u",
             (unsigned)seq_get_bpm());

    snprintf(s_menu_items[MI_QUANT_ENABLED].label, MENU_LABEL_LEN, "Quant");
    snprintf(s_menu_items[MI_QUANT_ENABLED].value, MENU_VALUE_LEN, "%s",
             sequencer_core_get_quantizer_enabled() ? "ON" : "OFF");

    snprintf(s_menu_items[MI_QUANT_SCALE].label, MENU_LABEL_LEN, "Scale");
    {
        const musical_scale_t *sc =
            quantizer_get_scale(sequencer_core_get_quantizer_scale());
        snprintf(s_menu_items[MI_QUANT_SCALE].value, MENU_VALUE_LEN, "%s",
                 sc ? sc->name : "?");
    }

    snprintf(s_menu_items[MI_QUANT_ROOT].label, MENU_LABEL_LEN, "Root");
    /* Pitch class only: the snapper searches all octaves relative to the root,
     * so showing "C4" would imply a choice that does nothing. */
    snprintf(s_menu_items[MI_QUANT_ROOT].value, MENU_VALUE_LEN, "%s",
             chord_root_name(sequencer_core_get_quantizer_root_note() % 12));

    snprintf(s_menu_items[MI_ARP_ENABLED].label, MENU_LABEL_LEN, "Arp");
    snprintf(s_menu_items[MI_ARP_ENABLED].value, MENU_VALUE_LEN, "%s",
             arp_get_enabled() ? "ON" : "OFF");

    snprintf(s_menu_items[MI_DRONE_ENABLED].label, MENU_LABEL_LEN, "Drone");
    snprintf(s_menu_items[MI_DRONE_ENABLED].value, MENU_VALUE_LEN, "%s",
             drone_std_get_enabled() ? "ON" : "OFF");

    snprintf(s_menu_items[MI_STUTTER_ENABLED].label, MENU_LABEL_LEN, "Stutter");
    snprintf(s_menu_items[MI_STUTTER_ENABLED].value, MENU_VALUE_LEN, "%s",
             drone_get_enabled() ? "ON" : "OFF");

    snprintf(s_menu_items[MI_DRUM_ENGINE].label, MENU_LABEL_LEN, "Drum Bank");
    snprintf(s_menu_items[MI_DRUM_ENGINE].value, MENU_VALUE_LEN, "%s",
             sequencer_core_drum_source_name(sequencer_core_get_drum_source()));

    snprintf(s_menu_items[MI_ADD_LAYER].label, MENU_LABEL_LEN, "Add Layer");
    snprintf(s_menu_items[MI_ADD_LAYER].value, MENU_VALUE_LEN, "%u/%u",
             (unsigned)seq_state.num_layers, (unsigned)MAX_LAYERS);

    {
        uint8_t li = seq_state.active_layer_idx;
        bool can_del = (li > 0 && seq_state.num_layers > 1);
        snprintf(s_menu_items[MI_REMOVE_LAYER].label, MENU_LABEL_LEN, "Del Layer");
        if (can_del)
            snprintf(s_menu_items[MI_REMOVE_LAYER].value, MENU_VALUE_LEN,
                     "L%u", (unsigned)(li + 1));
        else
            snprintf(s_menu_items[MI_REMOVE_LAYER].value, MENU_VALUE_LEN, "--");
        /* Everything else scoped to this layer lives on its own page
         * (ui_screen_layermenu.c). */
        snprintf(s_menu_items[MI_LAYER_MENU].label, MENU_LABEL_LEN, "Layer");
        snprintf(s_menu_items[MI_LAYER_MENU].value, MENU_VALUE_LEN, ">");
    }

    /* Chord presets live on their own page (ui_screen_chords.c). */
    snprintf(s_menu_items[MI_CHORDS].label, MENU_LABEL_LEN, "Chords");
    snprintf(s_menu_items[MI_CHORDS].value, MENU_VALUE_LEN, "%u/%u",
             (unsigned)seq_chords_defined_count(), (unsigned)SEQ_CHORD_SLOTS);

    /* Loop bounce and the clip players live on their own page
     * (ui_screen_bounce.c); the row counts the slots holding a clip. */
    {
        unsigned loaded = 0;
        for (uint8_t s = 0; s < CLIP_SLOT_COUNT; s++) {
            if (clip_player_slot_state(s) == CLIP_SLOT_LOADED) loaded++;
        }
        snprintf(s_menu_items[MI_BOUNCE].label, MENU_LABEL_LEN, "Bounce");
        snprintf(s_menu_items[MI_BOUNCE].value, MENU_VALUE_LEN, "%u/%u",
                 loaded, (unsigned)CLIP_SLOT_COUNT);
    }

    /* The progression generator lives on its own page (ui_screen_proggen.c). */
    snprintf(s_menu_items[MI_PROGGEN].label, MENU_LABEL_LEN, "Prog Gen");
    snprintf(s_menu_items[MI_PROGGEN].value, MENU_VALUE_LEN, ">");

    /* FX live on their own hub page, one row per bus (ui_screen_fxmenu.c). */
    snprintf(s_menu_items[MI_FX_MENU].label, MENU_LABEL_LEN, "FX");
    snprintf(s_menu_items[MI_FX_MENU].value, MENU_VALUE_LEN, ">");

    /* Instrument-wide settings live on their own page (ui_screen_settings.c). */
    snprintf(s_menu_items[MI_SETTINGS].label, MENU_LABEL_LEN, "Settings");
    snprintf(s_menu_items[MI_SETTINGS].value, MENU_VALUE_LEN, ">");

#if CONFIG_SYNTH_PROJECT_STORE
    /* Persistent project storage lives on its own page (ui_screen_projects.c). */
    snprintf(s_menu_items[MI_PROJECTS].label, MENU_LABEL_LEN, "Projects");
    snprintf(s_menu_items[MI_PROJECTS].value, MENU_VALUE_LEN, "%s",
             project_fs_ok() ? ">" : "ERR");
#endif

#if CONFIG_SYNTH_WIRELESS
    /* BLE MIDI session lives on its own page (ui_screen_wireless.c). */
    snprintf(s_menu_items[MI_WIRELESS].label, MENU_LABEL_LEN, "Wireless");
    snprintf(s_menu_items[MI_WIRELESS].value, MENU_VALUE_LEN, "%s",
             radio_manager_state() == RADIO_ACTIVE ? "ON" : ">");
#endif

    /* Master output volume (0..200%, unity 100%), written to amy_global.volume[]. */
    snprintf(s_menu_items[MI_VOLUME].label, MENU_LABEL_LEN, "Volume");
    snprintf(s_menu_items[MI_VOLUME].value, MENU_VALUE_LEN, "%.0f%%",
             (double)(amy_fx_get_master_volume() * 100.0f));

    out->items   = s_menu_items;
    out->count   = MI_COUNT;
    out->cursor  = seq_state.menu_cursor;
    out->editing = seq_state.menu_editing;
}

/* Signature of the menu overlay. Builds the view into *out so the caller draws
 * from it without a second full snprintf pass. */
uint32_t menu_view_signature(menu_view_t *out)
{
    uint32_t h = FNV1A_OFFSET;
    menu_build_view(out);
    h = fnv1a_bytes(h, &out->cursor, sizeof(out->cursor));
    h = fnv1a_bytes(h, &out->editing, sizeof(out->editing));
    for (uint8_t i = 0; i < out->count; i++) {
        h = fnv1a_bytes(h, out->items[i].label, sizeof(out->items[i].label));
        h = fnv1a_bytes(h, out->items[i].value, sizeof(out->items[i].value));
    }
    return h;
}

/* True for items that hold an adjustable value (vs. one-shot actions). */
static bool menu_item_is_value(menu_item_id_t id)
{
    switch (id) {
        case MI_BPM:
        case MI_QUANT_ENABLED:
        case MI_QUANT_SCALE:
        case MI_QUANT_ROOT:
        case MI_ARP_ENABLED:
        case MI_DRONE_ENABLED:
        case MI_STUTTER_ENABLED:
        case MI_DRUM_ENGINE:
        case MI_VOLUME:
            return true;
        default:
            return false;
    }
}

/* Apply an encoder delta to the currently-entered menu value. */
static void menu_edit_value(menu_item_id_t id, int delta)
{
    int dir = (delta > 0) ? 1 : (delta < 0 ? -1 : 0);
    switch (id) {
        case MI_BPM:
            synth_ui_set_bpm((uint16_t)((int)seq_get_bpm() + delta));
            break;
        case MI_QUANT_ENABLED:
            if (dir != 0)
                sequencer_core_set_quantizer_enabled(
                    !sequencer_core_get_quantizer_enabled());
            break;
        case MI_QUANT_SCALE: {
            int n = (int)quantizer_scale_count();
            int cur = (int)sequencer_core_get_quantizer_scale();
            int ni = (cur + dir + n) % n;
            sequencer_core_set_quantizer_scale((uint8_t)ni);
            break;
        }
        case MI_QUANT_ROOT: {
            /* Cycle the 12 pitch classes - only the class matters to the
             * snapper - but store as a MIDI note in octave 4 (60..71) so
             * snapshots and the Kconfig default keep their meaning. */
            int pc = ((int)sequencer_core_get_quantizer_root_note() % 12 + delta) % 12;
            if (pc < 0) pc += 12;
            sequencer_core_set_quantizer_root_note((uint8_t)(60 + pc));
            break;
        }
        case MI_ARP_ENABLED:
            if (dir != 0) arp_set_enabled(!arp_get_enabled());
            break;
        case MI_DRONE_ENABLED:
            if (dir != 0) drone_std_set_enabled(!drone_std_get_enabled());
            break;
        case MI_STUTTER_ENABLED:
            if (dir != 0) drone_set_enabled(!drone_get_enabled());
            break;
        case MI_DRUM_ENGINE:
            if (dir != 0) {
                int n = (int)sequencer_core_drum_source_count();
                int ni = ((int)sequencer_core_get_drum_source() + dir + n) % n;
                sequencer_core_set_drum_source((uint8_t)ni);
                /* The bank seed rewrote the core's per-track presets; refresh
                 * the UI mirror so the drum screen's labels follow. */
                for (uint8_t i = 0; i < seq_state.num_layers; i++) {
                    if (seq_state.layers[i].type != SEQ_LAYER_DRUM) continue;
                    for (uint8_t t = 0; t < SEQ_TRACKS; t++) {
                        seq_state.layers[i].track_pcm_preset[t] =
                            sequencer_core_get_drum_pcm_preset(i, t);
                    }
                }
            }
            break;
        case MI_VOLUME: {
            /* 5% steps; the setter clamps and writes amy_global.volume[]. */
            amy_fx_set_master_volume(amy_fx_get_master_volume() + (float)dir * 0.05f);
            break;
        }
        default:
            break;
    }
}

/* True while a sub-page (not the main list) is showing. */
static bool menu_on_subpage(void)
{
    return s_layer_page || s_layer_uni_page || s_layer_pcm_page ||
           s_fxbus_page || s_dyn_page || s_fx_page || s_settings_page ||
#if CONFIG_SYNTH_PROJECT_STORE
           s_projects_page ||
#endif
#if CONFIG_SYNTH_WIRELESS
           s_wireless_page ||
#endif
           s_chords_page || s_bounce_page || s_proggen_page;
}

/* Row count of the page that is showing. */
static int menu_page_item_count(void)
{
    return s_layer_page ? (int)layermenu_menu_item_count() :
           s_layer_uni_page ? (int)layer_uni_menu_item_count() :
           s_layer_pcm_page ? (int)layer_pcm_menu_item_count() :
           s_fxbus_page ? (int)fx_menu_item_count() :
           s_dyn_page ? (int)dyn_menu_item_count() :
           s_fx_page ? (int)fxhub_item_count() :
           s_settings_page ? (int)settings_menu_item_count() :
#if CONFIG_SYNTH_PROJECT_STORE
           s_projects_page ? (int)projects_menu_item_count() :
#endif
           s_chords_page ? (int)chords_menu_item_count() :
           s_bounce_page ? (int)bounce_menu_item_count() :
           s_proggen_page ? (int)proggen_menu_item_count() :
#if CONFIG_SYNTH_WIRELESS
           s_wireless_page ? (int)wireless_menu_item_count() :
#endif
           (int)MI_COUNT;
}

void synth_ui_menu_toggle(void)
{
    /* The ADSR editor is the top overlay; don't let the menu fight it. */
    if (synth_ui_adsr_is_active()) return;
    seq_state.menu_open    = !seq_state.menu_open;
    seq_state.menu_editing = false;
    if (seq_state.menu_open) {
        /* Reopen on the page and row it was closed on, so a page used back and
         * forth with the grid (Layer: mute/solo) costs no scrolling. Only
         * per-visit state is refreshed: the Layer page re-seeds its Track row
         * from the grid cursor, and the Projects page drops an armed load/save
         * or a half-typed rename, so one click after reopening cannot fire
         * what was armed before the menu closed. A Layer sub-page collapses to
         * the Layer page on its dive row: the layer, track or drum engine it
         * was bound to may have changed meanwhile. */
        if (s_layer_uni_page || s_layer_pcm_page) {
            uint8_t dive = s_layer_uni_page ? (uint8_t)LM_UNISON : (uint8_t)LM_PCM;
            s_layer_uni_page = false;
            s_layer_pcm_page = false;
            s_layer_page = true;
            layermenu_menu_reset();
            /* 0xFF when the row went away; the clamp below lands on Back. */
            seq_state.menu_cursor = layermenu_menu_row_index(dive);
        } else if (s_layer_page) {
            layermenu_menu_reset();
        }
#if CONFIG_SYNTH_PROJECT_STORE
        if (s_projects_page) projects_menu_reset();
#endif
        int n = menu_page_item_count();
        if (seq_state.menu_cursor >= n) seq_state.menu_cursor = (uint8_t)(n - 1);
    }
    s_force_redraw = true;
    ESP_LOGI(TAG, "menu %s", seq_state.menu_open ? "open" : "closed");
}

bool synth_ui_menu_is_active(void)
{
    return seq_state.menu_open;
}

/* Projects-page rename hooks (see synth_ui.h). The overlay owns the page state,
 * so it gates the projects module's rename flag with menu_open +
 * s_projects_page; reopening onto the page resets the rename, so an
 * uncommitted rename cannot leak onto another screen or survive a close, and
 * callers poll one always-coherent predicate.
 * Compiles to false/no-op when the project store is off. */
bool synth_ui_menu_rename_active(void)
{
#if CONFIG_SYNTH_PROJECT_STORE
    return seq_state.menu_open && s_projects_page && projects_menu_is_renaming();
#else
    return false;
#endif
}

void synth_ui_menu_rename_save(void)
{
#if CONFIG_SYNTH_PROJECT_STORE
    if (synth_ui_menu_rename_active()) projects_menu_rename_commit();
#endif
}

void synth_ui_menu_rename_discard(void)
{
#if CONFIG_SYNTH_PROJECT_STORE
    if (synth_ui_menu_rename_active()) projects_menu_rename_cancel();
#endif
}

bool menu_shoulder_goes_main(void)
{
    return seq_state.menu_open && menu_on_subpage();
}

static void menu_clear_subpages(void)
{
    s_fx_page = false;
    s_fxbus_page = false;
    s_dyn_page = false;
    s_settings_page = false;
    s_layer_page = false;
    s_layer_uni_page = false;
    s_layer_pcm_page = false;
#if CONFIG_SYNTH_PROJECT_STORE
    s_projects_page = false;
#endif
    s_chords_page = false;
    s_bounce_page = false;
    s_proggen_page = false;
#if CONFIG_SYNTH_WIRELESS
    s_wireless_page = false;
#endif
}

bool synth_ui_menu_go_main(void)
{
    if (!menu_shoulder_goes_main()) return false;
    menu_clear_subpages();
    seq_state.menu_cursor  = s_main_cursor;
    seq_state.menu_editing = false;
    s_force_redraw = true;
    return true;
}

void synth_ui_menu_toggle_layer_page(void)
{
    if (seq_state.menu_open) {
        if (s_layer_page) {
            synth_ui_menu_toggle();
#if CONFIG_SYNTH_WIRELESS
        } else if (s_wireless_page) {
            /* The live voice's per-voice rows, from the page that plays it. */
            s_wireless_page = false;
            layermenu_menu_set_kind(VT_LIVE);
            s_layer_page = true;
            seq_state.menu_cursor  = layermenu_menu_row_index(LM_LEVEL);
            seq_state.menu_editing = false;
            s_force_redraw = true;
#endif
        }
        return;
    }
    if (synth_ui_adsr_is_active()) return;
    voice_target_kind_t kind = (seq_state.ui_mode == UI_MODE_ARP)       ? VT_ARP
                             : (seq_state.ui_mode == UI_MODE_DROP)      ? VT_DROP
                             : (seq_state.ui_mode == UI_MODE_DRONE)     ? VT_DRONE
                             : (seq_state.ui_mode == UI_MODE_DRONE_STD) ? VT_DRONE_STD
                             : VT_MELODIC;
    if (!s_layer_page || layermenu_menu_kind() != kind) {
        /* Not closed on the Layer page, or closed on another entry: dive as
         * the main list's Layer row does, but land on Gate (layer), Unison
         * (a drone) or Level (arp, drop). */
        menu_clear_subpages();
        s_main_cursor = MI_LAYER_MENU;
        layermenu_menu_set_kind(kind);
        s_layer_page = true;
        uint8_t land = (kind == VT_MELODIC) ? LM_GATE
                     : (kind == VT_DRONE || kind == VT_DRONE_STD) ? LM_UNISON : LM_LEVEL;
        seq_state.menu_cursor = layermenu_menu_row_index(land);
    }
    synth_ui_menu_toggle();
}

bool synth_ui_menu_handle_encoder(long delta)
{
    if (!seq_state.menu_open) return false;
    if (delta == 0) return true;

    if (seq_state.menu_editing) {
        if (s_layer_page) {
            layermenu_menu_edit_value(seq_state.menu_cursor, (int)delta);
        } else if (s_layer_uni_page) {
            layer_uni_menu_edit_value(seq_state.menu_cursor, (int)delta);
        } else if (s_layer_pcm_page) {
            layer_pcm_menu_edit_value(seq_state.menu_cursor, (int)delta);
        } else if (s_fxbus_page) {
            fx_menu_edit_value(seq_state.menu_cursor, (int)delta);
        } else if (s_dyn_page) {
            dyn_menu_edit_value(seq_state.menu_cursor, (int)delta);
        } else if (s_settings_page) {
            settings_menu_edit_value(seq_state.menu_cursor, (int)delta);
#if CONFIG_SYNTH_PROJECT_STORE
        } else if (s_projects_page) {
            projects_menu_edit_value(seq_state.menu_cursor, (int)delta);
#endif
        } else if (s_chords_page) {
            chords_menu_edit_value(seq_state.menu_cursor, (int)delta);
        } else if (s_bounce_page) {
            bounce_menu_edit_value(seq_state.menu_cursor, (int)delta);
        } else if (s_proggen_page) {
            proggen_menu_edit_value(seq_state.menu_cursor, (int)delta);
#if CONFIG_SYNTH_WIRELESS
        } else if (s_wireless_page) {
            wireless_menu_edit_value(seq_state.menu_cursor, (int)delta);
#endif
        } else {
            menu_edit_value((menu_item_id_t)seq_state.menu_cursor, (int)delta);
        }
    } else {
        int n = menu_page_item_count();
        int c = (int)seq_state.menu_cursor + (int)delta;
        /* wrap: the lists are long enough that top-to-bottom in one click
         * beats scrolling the whole way */
        c %= n;
        if (c < 0) c += n;
        seq_state.menu_cursor = (uint8_t)c;
    }
    s_force_redraw = true;
    return true;
}

bool synth_ui_menu_handle_button(void)
{
    if (!seq_state.menu_open) return false;

    if (s_layer_page) {
        layermenu_menu_clamp_cursor();
        uint8_t idx = seq_state.menu_cursor;
        if (layermenu_menu_item_is_back(idx)) {
            s_layer_page = false;
            seq_state.menu_editing = false;
#if CONFIG_SYNTH_WIRELESS
            if (layermenu_menu_kind() == VT_LIVE) {
                /* The LIVE entry was reached from the Wireless page. */
                s_wireless_page = true;
                seq_state.menu_cursor = 0;
                wireless_menu_reset();
            } else
#endif
            {
                seq_state.menu_cursor = s_main_cursor;
            }
        } else if (idx == layermenu_menu_row_index(LM_UNISON) ||
                   idx == layermenu_menu_row_index(LM_PCM)) {
            /* Dive into the sub-page; Back finds the row again by id. */
            s_layer_uni_page = (idx == layermenu_menu_row_index(LM_UNISON));
            s_layer_pcm_page = !s_layer_uni_page;
            s_layer_page = false;
            seq_state.menu_cursor  = 0;
            seq_state.menu_editing = false;
        } else {
            seq_state.menu_editing = layermenu_menu_handle_click(idx);
            layermenu_menu_clamp_cursor();   /* ClrSolo may have just vanished */
        }
        s_force_redraw = true;
        return true;
    }

    if (s_layer_uni_page || s_layer_pcm_page) {
        uint8_t idx = seq_state.menu_cursor;
        bool uni = s_layer_uni_page;
        if (uni ? layer_uni_menu_item_is_back(idx) : layer_pcm_menu_item_is_back(idx)) {
            /* Back to the Layer page, on the row this page was dived from. */
            s_layer_uni_page = false;
            s_layer_pcm_page = false;
            s_layer_page = true;
            seq_state.menu_cursor  = layermenu_menu_row_index(uni ? LM_UNISON : LM_PCM);
            seq_state.menu_editing = false;
            layermenu_menu_clamp_cursor();   /* the dive row may have gone */
        } else {
            seq_state.menu_editing = uni ? layer_uni_menu_handle_click(idx)
                                         : layer_pcm_menu_handle_click(idx);
        }
        s_force_redraw = true;
        return true;
    }

    if (s_fxbus_page) {
        uint8_t idx = seq_state.menu_cursor;
        if (fx_menu_item_is_value(idx)) {
            seq_state.menu_editing = !seq_state.menu_editing;
        } else if (fx_menu_item_is_back(idx)) {
            /* Back returns to the hub row this bus was dived from. */
            s_fxbus_page = false;
            s_fx_page = true;
            seq_state.menu_cursor  = s_fxhub_cursor;
            seq_state.menu_editing = false;
        }
        s_force_redraw = true;
        return true;
    }

    if (s_dyn_page) {
        uint8_t idx = seq_state.menu_cursor;
        if (dyn_menu_item_is_shape(idx)) {
            /* The graph draws over the page; closing it shows this row. */
            synth_ui_duck_open();
        } else if (dyn_menu_item_is_value(idx)) {
            seq_state.menu_editing = !seq_state.menu_editing;
        } else if (dyn_menu_item_is_back(idx)) {
            s_dyn_page = false;
            s_fx_page = true;
            seq_state.menu_cursor  = s_fxhub_cursor;
            seq_state.menu_editing = false;
        }
        s_force_redraw = true;
        return true;
    }

    if (s_fx_page) {
        uint8_t idx = seq_state.menu_cursor;
        uint8_t bus = FX_BUS_HOME;
        if (fxhub_item_is_dyn(idx)) {
            s_fxhub_cursor = seq_state.menu_cursor;
            s_fx_page = false;
            s_dyn_page = true;
            seq_state.menu_cursor  = 0;
            seq_state.menu_editing = false;
        } else if (fxhub_item_is_bus(idx, &bus)) {
            /* Dive into that bus's FX page; park the hub cursor. */
            s_fxhub_cursor = seq_state.menu_cursor;
            fx_menu_set_bus(bus);
            s_fx_page = false;
            s_fxbus_page = true;
            seq_state.menu_cursor  = 0;
            seq_state.menu_editing = false;
        } else if (fxhub_item_is_back(idx)) {
            s_fx_page = false;
            seq_state.menu_cursor  = s_main_cursor;
            seq_state.menu_editing = false;
        }
        s_force_redraw = true;
        return true;
    }

    if (s_settings_page) {
        uint8_t idx = seq_state.menu_cursor;
        if (settings_menu_item_is_value(idx)) {
            seq_state.menu_editing = !seq_state.menu_editing;
        } else if (settings_menu_item_is_back(idx)) {
            s_settings_page = false;
            seq_state.menu_cursor  = s_main_cursor;
            seq_state.menu_editing = false;
        }
        s_force_redraw = true;
        return true;
    }

#if CONFIG_SYNTH_PROJECT_STORE
    if (s_projects_page) {
        uint8_t idx = seq_state.menu_cursor;
        if (projects_menu_item_is_back(idx)) {
            s_projects_page = false;
            seq_state.menu_cursor  = s_main_cursor;
            seq_state.menu_editing = false;
        } else if (projects_menu_item_is_value(idx)) {
            seq_state.menu_editing = projects_menu_handle_click(idx);
        }
        s_force_redraw = true;
        return true;
    }
#endif

    if (s_chords_page) {
        uint8_t idx = seq_state.menu_cursor;
        if (chords_menu_item_is_back(idx)) {
            s_chords_page = false;
            seq_state.menu_cursor  = s_main_cursor;
            seq_state.menu_editing = false;
        } else {
            seq_state.menu_editing = chords_menu_handle_click(idx);
        }
        s_force_redraw = true;
        return true;
    }

    if (s_bounce_page) {
        uint8_t idx = seq_state.menu_cursor;
        if (bounce_menu_item_is_back(idx)) {
            s_bounce_page = false;
            seq_state.menu_cursor  = s_main_cursor;
            seq_state.menu_editing = false;
        } else {
            seq_state.menu_editing = bounce_menu_handle_click(idx);
        }
        s_force_redraw = true;
        return true;
    }

    if (s_proggen_page) {
        uint8_t idx = seq_state.menu_cursor;
        if (proggen_menu_item_is_back(idx)) {
            s_proggen_page = false;
            seq_state.menu_cursor  = s_main_cursor;
            seq_state.menu_editing = false;
        } else {
            seq_state.menu_editing = proggen_menu_handle_click(idx);
        }
        s_force_redraw = true;
        return true;
    }

#if CONFIG_SYNTH_WIRELESS
    if (s_wireless_page) {
        uint8_t idx = seq_state.menu_cursor;
        if (wireless_menu_item_is_back(idx)) {
            s_wireless_page = false;
            seq_state.menu_cursor  = s_main_cursor;
            seq_state.menu_editing = false;
        } else {
            seq_state.menu_editing = wireless_menu_handle_click(idx);
        }
        s_force_redraw = true;
        return true;
    }
#endif

    menu_item_id_t id = (menu_item_id_t)seq_state.menu_cursor;

    if (menu_item_is_value(id)) {
        /* Toggle in/out of editing this value. */
        seq_state.menu_editing = !seq_state.menu_editing;
    } else {
        /* Action item: run it and close the menu. */
        switch (id) {
            case MI_TRANSPORT:
                /* The transport toggle; the menu stays open. */
                synth_ui_toggle_playing();
                break;
            case MI_SCREEN_SEQ:
                seq_state.ui_mode = UI_MODE_SEQUENCER;
                seq_state.menu_open = false;
                break;
            case MI_SCREEN_MIXER:
                seq_state.ui_mode = UI_MODE_MIXER;
                seq_state.menu_open = false;
                break;
            case MI_SCREEN_ARP:
                seq_state.ui_mode = UI_MODE_ARP;
                seq_state.menu_open = false;
                break;
            case MI_SCREEN_DROP:
                seq_state.ui_mode = UI_MODE_DROP;
                seq_state.menu_open = false;
                break;
            case MI_SCREEN_DRONE:
                /* Opens the normal drone; its STUTTER row dives to the
                 * stutter screen (UI_MODE_DRONE). */
                seq_state.ui_mode = UI_MODE_DRONE_STD;
                seq_state.menu_open = false;
                break;
            case MI_SCREEN_PROG:
                seq_state.ui_mode = UI_MODE_PROG;
                seq_state.menu_open = false;
                break;
#if CONFIG_SYNTH_DEV_MENU
            case MI_DEV:
                seq_state.ui_mode = UI_MODE_DEV;
                seq_state.menu_open = false;
                break;
#endif
#if CONFIG_SYNTH_CUSTOM_FM
            case MI_SCREEN_FM:
                seq_state.ui_mode = UI_MODE_FM;
                seq_state.menu_open = false;
                break;
#endif
#if CONFIG_SYNTH_CUSTOM_WT
            case MI_SCREEN_WT:
                seq_state.ui_mode = UI_MODE_WT;
                seq_state.menu_open = false;
                break;
#endif
            case MI_ADD_LAYER:
                if (seq_state.num_layers < MAX_LAYERS)
                    synth_ui_request_add_layer();
                seq_state.menu_open = false;
                break;
            case MI_REMOVE_LAYER:
                synth_ui_request_delete_active_layer();
                seq_state.menu_open = false;
                break;
            case MI_LAYER_MENU:
                /* Dive into the per-layer page; the menu stays open. */
                s_main_cursor = seq_state.menu_cursor;
                layermenu_menu_set_kind(VT_MELODIC);
                s_layer_page = true;
                seq_state.menu_cursor = 0;
                layermenu_menu_reset();
                break;
            case MI_CHORDS:
                /* Dive into the chord-preset page; the menu stays open. */
                s_main_cursor = seq_state.menu_cursor;
                s_chords_page = true;
                seq_state.menu_cursor = 0;
                chords_menu_reset();
                break;
            case MI_BOUNCE:
                /* Dive into the loop-bounce page; the menu stays open. */
                s_main_cursor = seq_state.menu_cursor;
                s_bounce_page = true;
                seq_state.menu_cursor = 0;
                bounce_menu_reset();
                break;
            case MI_PROGGEN:
                /* Dive into the progression-generator page; the menu stays open. */
                s_main_cursor = seq_state.menu_cursor;
                s_proggen_page = true;
                seq_state.menu_cursor = 0;
                proggen_menu_reset();
                break;
            case MI_FX_MENU:
                /* Dive into the FX hub; the menu stays open. */
                s_main_cursor = seq_state.menu_cursor;
                s_fx_page = true;
                seq_state.menu_cursor = 0;
                break;
            case MI_SETTINGS:
                /* Dive into the settings page; the menu stays open. */
                s_main_cursor = seq_state.menu_cursor;
                s_settings_page = true;
                seq_state.menu_cursor = 0;
                break;
#if CONFIG_SYNTH_PROJECT_STORE
            case MI_PROJECTS:
                /* Dive into the projects page; the menu stays open. */
                s_main_cursor = seq_state.menu_cursor;
                s_projects_page = true;
                seq_state.menu_cursor = 0;
                projects_menu_reset();
                break;
#endif
#if CONFIG_SYNTH_WIRELESS
            case MI_WIRELESS:
                /* Dive into the wireless page; the menu stays open. */
                s_main_cursor = seq_state.menu_cursor;
                s_wireless_page = true;
                seq_state.menu_cursor = 0;
                wireless_menu_reset();
                break;
#endif
            default:
                break;
        }
        seq_state.menu_editing = false;
    }
    s_force_redraw = true;
    return true;
}

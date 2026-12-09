#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "custompatches/drone_core.h"
#include "sdkconfig.h"

/* ════════════════════════════════════════════════════════════════════════
 *  View resolver + the descriptor table over it
 * ════════════════════════════════════════════════════════════════════════
 * Precedence is documented at synth_ui_active_view() in synth_ui.h. The
 * STEPEDIT branch is only correct because synth_ui_stepedit_is_active()
 * self-gates to the sequencer screen; RATCHET gates on STEPEDIT. */

ui_view_id_t synth_ui_active_view(void)
{
    if (s_filter_active)                return UI_VIEW_FILTER;
    if (s_lfo_active)                   return UI_VIEW_LFO;
    if (s_dist_active)                  return UI_VIEW_DIST;
    if (synth_ui_ratchet_is_active())   return UI_VIEW_RATCHET;  /* self-gated */
    if (synth_ui_stepedit_is_active())  return UI_VIEW_STEPEDIT; /* self-gated */
    if (synth_ui_dropseg_is_active())   return UI_VIEW_DROP_SEG; /* self-gated */
    if (synth_ui_adsr_is_active())      return UI_VIEW_ADSR;
    if (synth_ui_duck_is_active())      return UI_VIEW_DUCK;
    if (seq_state.menu_open)            return UI_VIEW_MENU;
    switch (seq_state.ui_mode) {
        case UI_MODE_ARP:       return UI_VIEW_ARP;
        case UI_MODE_DROP:      return UI_VIEW_DROP;
        case UI_MODE_DRONE:     return UI_VIEW_DRONE;
        case UI_MODE_PROG:      return UI_VIEW_PROG;
#if CONFIG_SYNTH_CUSTOM_FM
        case UI_MODE_FM:        return UI_VIEW_FM;
#endif
#if CONFIG_SYNTH_DEV_MENU
        case UI_MODE_DEV:       return UI_VIEW_DEV;
#endif
#if CONFIG_SYNTH_CUSTOM_WT
        case UI_MODE_WT:        return UI_VIEW_WT;
#endif
        case UI_MODE_MIXER:     return UI_VIEW_MIXER;
        default:                return UI_VIEW_SEQ;
    }
}

/* ─── Signature thunks (build vw once, return the FNV render-gate hash) ─── */
static uint32_t sig_filter(ui_view_vw_t *vw)    { (void)vw; return filter_view_signature(); }
static uint32_t sig_lfo(ui_view_vw_t *vw)       { (void)vw; return lfo_view_signature(); }
static uint32_t sig_dist(ui_view_vw_t *vw)      { (void)vw; return dist_view_signature(); }
static uint32_t sig_ratchet(ui_view_vw_t *vw)   { return ratchet_view_signature(&vw->ratchet); }
static uint32_t sig_stepedit(ui_view_vw_t *vw)  { return stepedit_view_signature(&vw->stepedit); }
static uint32_t sig_dropseg(ui_view_vw_t *vw)   { return dropseg_view_signature(&vw->dropseg); }
static uint32_t sig_adsr(ui_view_vw_t *vw)      { (void)vw; return adsr_view_signature(); }
static uint32_t sig_duck(ui_view_vw_t *vw)      { (void)vw; return duck_view_signature(); }
static uint32_t sig_menu(ui_view_vw_t *vw)      { return menu_view_signature(&vw->menu); }
static uint32_t sig_arp(ui_view_vw_t *vw)       { return arp_view_signature(&vw->arp); }
static uint32_t sig_drop(ui_view_vw_t *vw)      { return drop_view_signature(&vw->drop); }
static uint32_t sig_drone(ui_view_vw_t *vw)     { return drone_view_signature(&vw->drone); }
static uint32_t sig_prog(ui_view_vw_t *vw)      { return prog_view_signature(&vw->prog); }
static uint32_t sig_mixer(ui_view_vw_t *vw)     { return mixer_view_signature(&vw->mixer); }
static uint32_t sig_seq(ui_view_vw_t *vw)       { (void)vw; return seq_view_signature(); }

/* ─── Draw thunks (reuse the vw the signature already built) ───────────── */
static void draw_filter(u8g2_t *g, ui_view_vw_t *vw)    { (void)vw; synth_ui_filter_view_draw(g); }
static void draw_lfo(u8g2_t *g, ui_view_vw_t *vw)       { (void)vw; synth_ui_lfo_view_draw(g); }
static void draw_dist(u8g2_t *g, ui_view_vw_t *vw)      { (void)vw; synth_ui_dist_view_draw(g); }
static void draw_ratchet(u8g2_t *g, ui_view_vw_t *vw)   { display_ratchet_draw_frame(g, &vw->ratchet); }
static void draw_stepedit(u8g2_t *g, ui_view_vw_t *vw)  { display_stepedit_draw_frame(g, &vw->stepedit); }
static void draw_dropseg(u8g2_t *g, ui_view_vw_t *vw)   { display_dropseg_draw_frame(g, &vw->dropseg); }
static void draw_adsr(u8g2_t *g, ui_view_vw_t *vw)      { (void)vw; synth_ui_adsr_view_draw(g); }
static void draw_duck(u8g2_t *g, ui_view_vw_t *vw)      { (void)vw; synth_ui_duck_view_draw(g); }
static void draw_menu(u8g2_t *g, ui_view_vw_t *vw)      { display_menu_draw_frame_titled(g, menu_page_title(), &vw->menu); }
static void draw_arp(u8g2_t *g, ui_view_vw_t *vw)       { display_arp_draw_frame(g, &vw->arp); }
static void draw_drop(u8g2_t *g, ui_view_vw_t *vw)      { display_drop_draw_frame(g, &vw->drop); }
static void draw_drone(u8g2_t *g, ui_view_vw_t *vw)     { display_drone_draw_frame_titled(g, "DRONE", &vw->drone); }
static void draw_prog(u8g2_t *g, ui_view_vw_t *vw)      { display_prog_draw_frame(g, &vw->prog); }
static void draw_mixer(u8g2_t *g, ui_view_vw_t *vw)     { display_mixer_draw_frame(g, &vw->mixer); }
static void draw_seq(u8g2_t *g, ui_view_vw_t *vw)       { (void)vw; display_seq_draw_frame(g, &seq_state, seq_get_bpm()); }

#if CONFIG_SYNTH_CUSTOM_FM
static uint32_t sig_fm(ui_view_vw_t *vw)  { return fm_view_signature(&vw->fm); }
static void     draw_fm(u8g2_t *g, ui_view_vw_t *vw) { display_fm_draw_frame(g, &vw->fm); }
#endif

#if CONFIG_SYNTH_CUSTOM_WT
static uint32_t sig_wt(ui_view_vw_t *vw)  { return wt_view_signature(&vw->wt); }
static void     draw_wt(u8g2_t *g, ui_view_vw_t *vw) { display_wt_draw_frame(g, &vw->wt); }
#endif

#if CONFIG_SYNTH_DEV_MENU
static uint32_t sig_dev(ui_view_vw_t *vw)  { return dev_view_signature(&vw->dev); }
static void     draw_dev(u8g2_t *g, ui_view_vw_t *vw) { display_dev_draw_frame(g, &vw->dev); }
#endif

/* ─── Dynamic hint labels (state the view id does not carry) ─────────────
 * SHIFT gestures are not shown on the 3-button strip. */
/* MENU b1/b2: Save/Discard while a project name is being edited, the only menu
 * sub-state that gives buttons 1/2 a job; otherwise "-", since the menu owns
 * the encoder and the patch/pitch holds have nothing to turn.
 * synth_ui_menu_rename_active() is false when the project store is off. */
static const char *hint_menu_b1(void)
{
    return synth_ui_menu_rename_active() ? "Save" : "-";
}
static const char *hint_menu_b2(void)
{
    return synth_ui_menu_rename_active() ? "Disc" : "-";
}
/* MENU SHOULDER: back to the main list, shown only on a sub-page. */
static const char *hint_menu_bs(void)
{
    return menu_shoulder_goes_main() ? "Main" : NULL;
}
#if CONFIG_SYNTH_CUSTOM_FM
/* FM SHOULDER: flips to the page not shown. */
static const char *hint_fm_bs(void)
{
    return synth_ui_fm_page() ? "Pg1" : "Pg2";
}
/* FM button 1: link mode, page 0 only. */
static const char *hint_fm_b1(void)
{
    return synth_ui_fm_page() ? "-" : "Link";
}
/* FM button 3: ends link mode while linking, else the menu. */
static const char *hint_fm_b3(void)
{
    return synth_ui_fm_link_active() ? "Done" : "Menu";
}
#endif
#if CONFIG_SYNTH_CUSTOM_WT
/* WT button 1: copy the focused keyframe, nothing on the harmonics cell or the scan tab. */
static const char *hint_wt_b1(void)
{
    return (synth_ui_wt_on_harmonics() || synth_ui_wt_keyframe() > 2u) ? "-" : "Copy";
}
/* WT button 2: blends M from A and B while M is focused, else resets;
 * nothing on the scan tab. */
static const char *hint_wt_b2(void)
{
    if (synth_ui_wt_keyframe() > 2u) return "-";
    return (synth_ui_wt_keyframe() == 1u && !synth_ui_wt_on_harmonics()) ? "Blend" : "Reset";
}
/* WT SHOULDER: cycles the focused keyframe. */
static const char *hint_wt_bs(void)
{
    return "Key";
}
#endif

/* MIXER button 2: flips between the row list and the row's quick cells. */
static const char *hint_mixer_b2(void)
{
    return mixer_page_mode_param() ? "List" : "Param";
}
/* MIXER button 3: out of a layer's track rows, else the menu. */
static const char *hint_mixer_b3(void)
{
    return mixer_page_in_dive() ? "Back" : "Menu";
}
/* MIXER SHOULDER: the main menu from anywhere on the page. */
static const char *hint_mixer_bs(void)
{
    return "Main";
}

/* ─── The table: one row per view, indexed by ui_view_id_t ─────────────── */
/* Preferred x of the BLE badge per view; 0 lets display_badge_draw() choose.
 * The badge never draws over lit pixels, so these only need to be close.
 * Rows name only the label callbacks they set; the rest stay NULL. */
const ui_view_desc_t ui_view_table[UI_VIEW_COUNT] = {
    [UI_VIEW_FILTER]    = { "FILTER", sig_filter,    draw_filter,    "On/Off", "-",     "Next",  .badge_x =  52 },
    [UI_VIEW_LFO]       = { "LFO",    sig_lfo,       draw_lfo,       "On/Off", NULL,    "Next",  .badge_x =  68,
                            .b2_fn = synth_ui_lfo_hint_b2 },
    [UI_VIEW_DIST]      = { "DIST",   sig_dist,      draw_dist,      "-",      "-",     "Next",  .badge_x =   0 },
    [UI_VIEW_RATCHET]   = { "RTCH",   sig_ratchet,   draw_ratchet,   "-",      "-",     "Back",  .badge_x =   0 },
    [UI_VIEW_STEPEDIT]  = { "STEP",   sig_stepedit,  draw_stepedit,  "-",      "-",     "Close", .badge_x =   0 },
    [UI_VIEW_DROP_SEG]  = { "SEG",    sig_dropseg,   draw_dropseg,   "-",      "-",     "Close", .badge_x =   0 },
    [UI_VIEW_ADSR]      = { "ADSR",   sig_adsr,      draw_adsr,      "Type",   NULL,    "Next",  .badge_x =  52,
                            .b2_fn = synth_ui_adsr_hint_b2 },
    [UI_VIEW_DUCK]      = { "DUCK",   sig_duck,      draw_duck,      "-",      "-",     "Back",  .badge_x =  52 },
    [UI_VIEW_MENU]      = { "MENU",   sig_menu,      draw_menu,      NULL,     NULL,    "Menu",  .badge_x =  52,
                            .b1_fn = hint_menu_b1, .b2_fn = hint_menu_b2, .bs_fn = hint_menu_bs },
    [UI_VIEW_ARP]       = { "ARP",    sig_arp,       draw_arp,       "Patch",  "-",     "Menu",  .badge_x =  52 },
    [UI_VIEW_DROP]      = { "DROP",   sig_drop,      draw_drop,      "Focus",  "Jackpt", "Menu", .badge_x = 108 },
    [UI_VIEW_DRONE]     = { "DRONE",  sig_drone,     draw_drone,     "Patch",  "-",     "Menu",  .badge_x =  52 },
    [UI_VIEW_PROG]      = { "PROG",   sig_prog,      draw_prog,      "Del",    "+Add",  "Menu",  .badge_x =  30 },
#if CONFIG_SYNTH_CUSTOM_FM
    [UI_VIEW_FM]        = { "FM",     sig_fm,        draw_fm,        NULL,     "Mute",  NULL,    .badge_x =  64,
                            .b1_fn = hint_fm_b1, .b3_fn = hint_fm_b3, .bs_fn = hint_fm_bs },
#else
    [UI_VIEW_FM]        = { "FM",     NULL,          NULL,           "Patch",  "-",     "Menu",  .badge_x =  64 },
#endif
#if CONFIG_SYNTH_DEV_MENU
    [UI_VIEW_DEV]       = { "DEV",    sig_dev,       draw_dev,       "-",      "-",     "Menu",  .badge_x =  30 },
#else
    [UI_VIEW_DEV]       = { "DEV",    NULL,          NULL,           "-",      "-",     "Menu",  .badge_x =  30 },
#endif
#if CONFIG_SYNTH_CUSTOM_WT
    [UI_VIEW_WT]        = { "WT",     sig_wt,        draw_wt,        NULL,     NULL,    "Menu",  .badge_x = 110,
                            .b1_fn = hint_wt_b1, .b2_fn = hint_wt_b2, .bs_fn = hint_wt_bs },
#else
    [UI_VIEW_WT]        = { "WT",     NULL,          NULL,           "-",      "-",     "Menu",  .badge_x =   0 },
#endif
    [UI_VIEW_MIXER]     = { "MIXER",  sig_mixer,     draw_mixer,     "Mute",   NULL,    NULL,    .badge_x = 110,
                            .b2_fn = hint_mixer_b2, .b3_fn = hint_mixer_b3, .bs_fn = hint_mixer_bs },
    [UI_VIEW_SEQ]       = { "SEQ",    sig_seq,       draw_seq,       "Patch",  "Pitch", "Menu",  .badge_x =  44 },
};

#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "sequencer_core.h"
#include "arp_core.h"
#include "drop_core.h"
#include "custompatches/drone_core.h"
#include "custompatches/fm_voice.h"
#include "custompatches/additive_voice.h"
#include "custompatches/sample_rec.h"
#include "custompatches/clip_bounce.h"
#include "custompatches/clip_player.h"
#include "custompatches/drum_cache.h"
#include "custompatches/wavetable_bank.h"
#if CONFIG_SYNTH_CUSTOM_WT
#include "custompatches/wt_builder.h"
#endif
#include "priv_i2c_u8g2.h"
#include "display_seq.h"
#include "display_drone.h"
#include "display_prog.h"
#include "display_menu.h"
#include "display_arp.h"
#include "display_drop.h"
#include "display_hint.h"
#include "display_badge.h"
#include "display_flush.h"
#include "synth_ui_hint.h"
#include "usb_audio_watchdog.h"
#include "amy_helpers.h"
#include "lfo_bank.h"
#include "synth_level.h"
#include "mixer.h"
#include "amy_fx.h"
#include "bus_dyn.h"
#include "transport_stop.h"
#include "midi_map.h"
#include "project_snapshot.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "seq_clamp.h"
#include "esp_log.h"
#include "diag_heap.h"
#include "sdkconfig.h"
#if CONFIG_SYNTH_WIRELESS
#include "radio_manager.h"
#include "live_play.h"
#endif
#include <string.h>

#define UI_TASK_STACK_BYTES 8192
#define UI_TASK_PRIORITY    5
#define UI_TASK_CORE        0

#define DRUM_LAYER_IDX    0
#define MIDI_NOTE_HIGHEST 127

#define OUTPUT_WARNING_X          108
#define OUTPUT_WARNING_WIDTH      20
#define OUTPUT_WARNING_HEIGHT     8
#define OUTPUT_WARNING_TEXT_X     (OUTPUT_WARNING_X + 2)
#define OUTPUT_WARNING_BASELINE_Y (OUTPUT_WARNING_HEIGHT - 1)

#define SIGNATURE_MIX_OUTPUT_WARNING 0x9E3779B9u
#define SIGNATURE_MIX_BOUNCE         0xC2B2AE35u
#define SIGNATURE_MIX_RADIO          0x85EBCA6Bu

static const char *TAG_TASK = "synth_ui";

static u8g2_t *s_u8g2 = NULL;

volatile bool ui_force_redraw = true;

static struct {
    volatile bool    delete_pending;
    volatile uint8_t delete_layer_idx;
    volatile bool    add_pending;
    volatile bool    track_count_pending;
    volatile uint8_t track_count_layer_idx;
    volatile uint8_t track_count;
} s_layer_edits_for_applier_task;

static uint32_t     s_drawn_signature = 0;
static ui_view_id_t s_drawn_view      = UI_VIEW_SEQ;

static void mirror_new_layer(uint8_t layer_idx, seq_layer_type_t type)
{
    const bool melodic = type == SEQ_LAYER_MELODIC;
    seq_layer_t *layer = &ui_state.layers[layer_idx];

    memset(layer, 0, sizeof(*layer));
    layer->type       = type;
    layer->num_steps  = SEQ_STEPS_DEFAULT;
    layer->num_tracks = sequencer_core_get_layer_tracks(layer_idx);

    for (int track = 0; track < SEQ_MAX_TRACKS; track++) {
        uint8_t source_note = sequencer_core_get_track_source_note(layer_idx, track);
        layer->track_base_note[track] = source_note;
        layer->track_patch[track] =
            melodic ? sequencer_core_get_melodic_track_patch(layer_idx, track)
                    : sequencer_core_get_drum_patch(layer_idx, track);
        for (int step = 0; step < SEQ_MAX_STEPS; step++) {
            layer->step_note[track][step] = source_note;
        }
    }

    if (melodic) {
        layer->patch       = sequencer_core_get_layer_patch(layer_idx);
        layer->patch_scope = sequencer_core_get_patch_scope(layer_idx);
    } else {
        layer->patch = layer->track_patch[0];
    }
}

static void add_layer(seq_layer_type_t type)
{
    uint8_t layer_idx = sequencer_core_add_layer(type, SEQ_STEPS_DEFAULT);
    if (layer_idx == SEQ_NO_LAYER) return;
    mixer_on_layer_added(layer_idx);
    mirror_new_layer(layer_idx, type);
    ui_state.num_layers = layer_idx + 1;
    ESP_LOGI(TAG_TASK, "UI layer L%d added (type=%d steps=%d)",
             layer_idx + 1, type, SEQ_STEPS_DEFAULT);
}

static void remove_layer_from_mirror(uint8_t layer_idx)
{
    size_t layers_after = ui_state.num_layers - layer_idx - 1u;
    memmove(&ui_state.layers[layer_idx], &ui_state.layers[layer_idx + 1],
            layers_after * sizeof(ui_state.layers[0]));
    ui_state.num_layers--;
    ui_clamp_index(&ui_state.active_layer_idx, ui_state.num_layers);
    ui_clamp_index(&ui_adsr_layer, ui_state.num_layers);
}

static void reload_layer_mirror(uint8_t layer_idx)
{
    if (layer_idx >= ui_state.num_layers) return;
    seq_layer_t *layer = &ui_state.layers[layer_idx];
    sequencer_core_export_layer(layer_idx, layer);
    if (layer_idx == ui_state.active_layer_idx) {
        ui_clamp_index(&ui_state.selected_track, layer->num_tracks);
    }
    ui_force_redraw = true;
}

static void reload_layer_mirrors(uint8_t layer_mask)
{
    if (layer_mask == 0) return;
    for (uint8_t layer_idx = 0; layer_idx < ui_state.num_layers; layer_idx++) {
        if (layer_mask & (1u << layer_idx)) reload_layer_mirror(layer_idx);
    }
}

static bool take_request(volatile bool *pending)
{
    if (!*pending) return false;
    *pending = false;
    return true;
}

static void apply_layer_delete_request(void)
{
    if (!take_request(&s_layer_edits_for_applier_task.delete_pending)) return;
    uint8_t layer_idx = s_layer_edits_for_applier_task.delete_layer_idx;
    if (!sequencer_core_delete_layer(layer_idx)) return;
    mixer_on_layer_deleted(layer_idx);
    clip_bounce_on_layer_deleted(layer_idx);
    remove_layer_from_mirror(layer_idx);
    synth_ui_stepedit_close();
    ESP_LOGI(TAG_TASK, "UI delete layer L%u (%u layers remain)",
             layer_idx + 1u, ui_state.num_layers);
}

static void apply_layer_add_request(void)
{
    if (!take_request(&s_layer_edits_for_applier_task.add_pending)) return;
    if (ui_state.num_layers < SEQ_MAX_LAYERS) add_layer(SEQ_LAYER_MELODIC);
}

static void apply_track_count_request(void)
{
    if (!take_request(&s_layer_edits_for_applier_task.track_count_pending)) return;
    uint8_t layer_idx = s_layer_edits_for_applier_task.track_count_layer_idx;
    if (layer_idx < ui_state.num_layers &&
        sequencer_core_set_layer_tracks(layer_idx, s_layer_edits_for_applier_task.track_count)) {
        reload_layer_mirror(layer_idx);
    }
}

static void service_sound_modules(void)
{
    arp_core_service();
    drop_core_service();
    drone_core_service();
    sequencer_core_software_lfo_service();
    lfo_bank_service();
    seq_grown_layers_mask_t grown_layers_mask = sequencer_core_progression_service();
    reload_layer_mirrors(grown_layers_mask);
    clip_replaced_layers_mask_t replaced_layers_mask = clip_bounce_service();
    reload_layer_mirrors(replaced_layers_mask);
    clip_player_service();
    drum_cache_unload_released_presets();
    mixer_service();
    amy_fx_end_due_tail_drains();
    bus_dyn_publish_drums_split();
#if CONFIG_SEQ_OOM_RESYNC
    sequencer_core_oom_service();
#endif
#if CONFIG_SYNTH_WIRELESS
    live_play_software_lfo_service();
#endif
}

static void count_down_banner(void)
{
    if (ui_state.banner_frames_left == 0) return;
    ui_state.banner_frames_left--;
    if (ui_state.banner_frames_left == 0) ui_force_redraw = true;
}

_Static_assert(UI_FRAME_MS == OUTPUT_WD_CALLER_POLL_PERIOD_MS, "output_wd_poll() runs once per UI frame");

static void service_every_frame(void)
{
    bool panel_reattached = i2c_u8g2_reattach_if_back();
    if (panel_reattached) ui_force_redraw = true;

    service_sound_modules();

    apply_layer_delete_request();
    apply_layer_add_request();
    apply_track_count_request();

#if CONFIG_SYNTH_PROJECT_STORE
    projects_menu_service();
    projects_import_service();
#endif
    bounce_menu_service();
#if CONFIG_SYNTH_WIRELESS
    radio_manager_service();
#endif
    output_wd_poll();
#if CONFIG_SYNTH_DEV_MENU
    synth_ui_dev_heap_bar_poll();
    synth_ui_dev_dropout_bar_poll();
#endif
    synth_ui_editors_live_service();
    count_down_banner();
}

static uint32_t overlay_signature(void)
{
    uint32_t signature = (uint32_t)output_wd_state() * SIGNATURE_MIX_OUTPUT_WARNING;
    signature ^= (uint32_t)clip_bounce_get_state() * SIGNATURE_MIX_BOUNCE;
#if CONFIG_SYNTH_WIRELESS
    uint32_t radio = (uint32_t)radio_manager_state() * 2u +
                     (radio_manager_connected() ? 1u : 0u);
    signature ^= radio * SIGNATURE_MIX_RADIO;
#endif
#if CONFIG_SYNTH_DEV_MENU
    signature ^= synth_ui_dev_heap_bar_signature();
    signature ^= synth_ui_dev_dropout_bar_signature();
#endif
    return signature;
}

static void draw_bottom_strip(void)
{
#if CONFIG_SYNTH_DEV_MENU
    if (synth_ui_dev_heap_bar_active()) {
        display_hint_draw(s_u8g2, synth_ui_dev_heap_bar_text());
        return;
    }
    if (synth_ui_dev_dropout_bar_active()) {
        display_hint_draw(s_u8g2, synth_ui_dev_dropout_bar_text());
        return;
    }
#endif
    if (synth_ui_hint_visible()) {
        display_hint_draw(s_u8g2, synth_ui_hint_text());
    }
}

static void draw_output_warning(void)
{
    output_wd_state_t output = output_wd_state();
    if (output == OUTPUT_WD_OK) return;
    u8g2_SetFont(s_u8g2, u8g2_font_4x6_tr);
    u8g2_SetDrawColor(s_u8g2, 1);
    u8g2_DrawBox(s_u8g2, OUTPUT_WARNING_X, 0, OUTPUT_WARNING_WIDTH, OUTPUT_WARNING_HEIGHT);
    u8g2_SetDrawColor(s_u8g2, 0);
    u8g2_DrawStr(s_u8g2, OUTPUT_WARNING_TEXT_X, OUTPUT_WARNING_BASELINE_Y,
                 output == OUTPUT_WD_CLIPPING ? "CLIP" : "LOUD");
    u8g2_SetDrawColor(s_u8g2, 1);
}

static void draw_badges_on_blank_pixels(uint8_t preferred_x)
{
#if CONFIG_SYNTH_WIRELESS
    if (radio_manager_state() == RADIO_ACTIVE) {
        display_badge_draw_bluetooth(s_u8g2, preferred_x, radio_manager_connected());
    }
#endif
    if (clip_bounce_get_state() != CLIP_BOUNCE_IDLE) {
        display_badge_draw_text(s_u8g2, preferred_x, "REC");
    }
}

static void ui_render(void)
{
    ui_state.current_step =
        sequencer_core_get_current_step(ui_state.active_layer_idx);
    if (s_u8g2 == NULL) return;

    const ui_view_id_t view = synth_ui_active_view();
    const ui_view_desc_t *desc = &ui_view_table[view];
    ui_view_data_t view_data;
    uint32_t signature = desc->build_and_hash(&view_data);
    signature ^= overlay_signature();

    const bool full_redraw = ui_force_redraw || view != s_drawn_view;
    if (!full_redraw && signature == s_drawn_signature) return;

    desc->draw_to_buffer(s_u8g2, &view_data);
    draw_bottom_strip();
    draw_output_warning();
    draw_badges_on_blank_pixels(desc->badge_preferred_x);

    if (full_redraw) display_flush_invalidate();
    display_flush(s_u8g2);
    s_drawn_signature = signature;
    s_drawn_view      = view;
    ui_force_redraw   = false;
}

static bool playhead_moved_since_render(void)
{
    return sequencer_core_get_current_step(ui_state.active_layer_idx) !=
           ui_state.current_step;
}

static void service_every_slice(void)
{
#if CONFIG_SYNTH_CUSTOM_WT
    wt_builder_service();
#endif
    wavetable_bank_service();
    _Static_assert(SYNTH_UI_SLICE_MS == 10, "transport_stop_service() moves its ramps one step per call");
    transport_stop_service();
    midi_map_service();
}

void synth_ui_slice(uint8_t slice_in_frame)
{
    service_every_slice();
    if (slice_in_frame == 0) {
        service_every_frame();
        ui_render();
    } else if (playhead_moved_since_render()) {
        ui_render();
    }
}

static void synth_ui_task(void *unused)
{
    (void)unused;
    TickType_t last_wake_time = xTaskGetTickCount();
    uint8_t slice_in_frame = 0;
    for (;;) {
        synth_ui_slice(slice_in_frame);
        slice_in_frame = (uint8_t)((slice_in_frame + 1) % SYNTH_UI_SLICES_PER_FRAME);
        vTaskDelayUntil(&last_wake_time, pdMS_TO_TICKS(SYNTH_UI_SLICE_MS));
    }
}

static void ui_solo_change(bool any_solo)
{
    arp_set_solo_muted(any_solo && !sequencer_core_get_arp_solo());
    drop_set_solo_muted(DROP_VOICE_MAIN,
                        any_solo && !sequencer_core_get_drop_solo(DROP_VOICE_MAIN));
    drop_set_solo_muted(DROP_VOICE_SUB,
                        any_solo && !sequencer_core_get_drop_solo(DROP_VOICE_SUB));
    drone_set_solo_muted(any_solo);
}

static void ui_transport_change(bool playing)
{
    drone_set_transport_stopped(!playing);
}

static void init_sound_modules(void)
{
    bus_dyn_init();
    amy_fx_init();
    amy_helpers_init();
    synth_level_init();
    mixer_init();
    sequencer_core_init();
    DIAG_HEAP_CHECK("ui_init: after sequencer_core_init");
    arp_core_init();
    DIAG_HEAP_CHECK("ui_init: after arp_core_init");
    drop_core_init();
    DIAG_HEAP_CHECK("ui_init: after drop_core_init");
    drone_core_init();
    DIAG_HEAP_CHECK("ui_init: after drone_core_init");
    sequencer_core_set_solo_change_cb(ui_solo_change);
    sequencer_core_set_transport_change_cb(ui_transport_change);
#if CONFIG_SYNTH_CUSTOM_FM
    fm_voice_default(&fm_custom_voice);
#endif
#if CONFIG_SYNTH_ADDITIVE
    additive_voice_default(&additive_custom_voice);
#endif
    sample_rec_init();
    clip_player_init();
    clip_bounce_init();
    DIAG_HEAP_CHECK("ui_init: after sample_rec_init");
}

static void write_boot_groove(seq_layer_t *drum_layer)
{
    enum { KICK, SNARE, HAT, PERC, GROOVE_TRACKS };
    static const char groove[GROOVE_TRACKS][SEQ_STEPS_DEFAULT + 1] = {
        [KICK]  = "X...X...X...X...",
        [SNARE] = "....X.......X...",
        [HAT]   = "X.X.X.X.X.X.X.X.",
        [PERC]  = ".......X.......X",
    };
    for (int track = 0; track < GROOVE_TRACKS; track++) {
        for (int step = 0; step < SEQ_STEPS_DEFAULT; step++) {
            drum_layer->grid[track][step] = groove[track][step] == 'X';
        }
    }
}

static void send_boot_groove_to_core(const seq_layer_t *drum_layer)
{
    for (int track = 0; track < drum_layer->num_tracks; track++) {
        for (int step = 0; step < drum_layer->num_steps; step++) {
            if (drum_layer->grid[track][step]) {
                sequencer_core_set_step(DRUM_LAYER_IDX, track, step, true);
            }
        }
    }
}

void synth_ui_init(u8g2_t *u8g2)
{
    s_u8g2 = u8g2;
    synth_ui_state_init();

    DIAG_HEAP_CHECK("ui_init: entry");
    init_sound_modules();

    add_layer(SEQ_LAYER_DRUM);
    DIAG_HEAP_CHECK("ui_init: after add_layer(drum)");
    seq_layer_t *drum_layer = &ui_state.layers[DRUM_LAYER_IDX];
    write_boot_groove(drum_layer);
    send_boot_groove_to_core(drum_layer);
    DIAG_HEAP_CHECK("ui_init: after send_boot_groove_to_core");
    sequencer_core_set_playing(true);
    DIAG_HEAP_CHECK("ui_init: after set_playing");

    add_layer(SEQ_LAYER_MELODIC);
    DIAG_HEAP_CHECK("ui_init: after add_layer(melodic)");

#if CONFIG_SYNTH_PROJECT_SELFTEST
    project_snapshot_selftest();
    sequencer_core_set_playing(true);
    ui_state.playing = true;
#endif

#if CONFIG_SYNTH_PROJECT_STORE
    projects_create_request_queues();
#endif

    TaskHandle_t layers_applier_task = NULL;
    xTaskCreatePinnedToCore(synth_ui_task, "seq_ui", UI_TASK_STACK_BYTES, NULL,
                            UI_TASK_PRIORITY, &layers_applier_task, UI_TASK_CORE);
    sequencer_core_set_layer_edit_task(layers_applier_task);
    ESP_LOGI(TAG_TASK, "Sequencer UI + Core initialized");
}

void synth_ui_request_layer_tracks(uint8_t layer_idx, uint8_t num_tracks)
{
    if (layer_idx >= ui_state.num_layers) return;
    s_layer_edits_for_applier_task.track_count_layer_idx = layer_idx;
    s_layer_edits_for_applier_task.track_count           = num_tracks;
    s_layer_edits_for_applier_task.track_count_pending   = true;
}

void synth_ui_request_add_layer(void)
{
    if (ui_state.num_layers >= SEQ_MAX_LAYERS) return;
    s_layer_edits_for_applier_task.add_pending = true;
}

void synth_ui_request_delete_active_layer(void)
{
    uint8_t layer_idx = ui_state.active_layer_idx;
    if (layer_idx == DRUM_LAYER_IDX || ui_state.num_layers <= 1) return;
    if (layer_idx >= ui_state.num_layers) return;
    if (ui_state.layers[layer_idx].type == SEQ_LAYER_DRUM) return;
    s_layer_edits_for_applier_task.delete_layer_idx = layer_idx;
    s_layer_edits_for_applier_task.delete_pending   = true;
}

void synth_ui_cycle_active_layer(void)
{
    if (ui_state.num_layers <= 1) return;
    synth_ui_stepedit_close();
    ui_state.active_layer_idx =
        (uint8_t)((ui_state.active_layer_idx + 1) % ui_state.num_layers);
    ui_state.selected_track = 0;
    ui_state.selected_step  = 0;
    ESP_LOGI(TAG_TASK, "Active layer -> L%d (%s)",
             ui_state.active_layer_idx + 1,
             ui_state.layers[ui_state.active_layer_idx].type == SEQ_LAYER_DRUM
             ? "drum" : "melodic");
}

static void select_track_cyclic(int track, uint8_t num_tracks)
{
    ui_state.selected_track = (uint8_t)((track + num_tracks) % num_tracks);
}

void synth_ui_seq_handle_encoder(long delta)
{
    if (delta == 0) return;

    const seq_layer_t *layer = &ui_state.layers[ui_state.active_layer_idx];
    const int last_step = layer->num_steps - 1;
    int step = ui_state.selected_step + (int)delta;

    if (step < 0) {
        select_track_cyclic(ui_state.selected_track - 1, layer->num_tracks);
        step = last_step;
    } else if (step > last_step) {
        select_track_cyclic(ui_state.selected_track + 1, layer->num_tracks);
        step = 0;
    }
    ui_state.selected_step = (uint8_t)step;
}

bool synth_ui_set_layer_steps(uint8_t layer_idx, uint8_t num_steps)
{
    if (layer_idx >= ui_state.num_layers) return false;
    seq_layer_t *layer = &ui_state.layers[layer_idx];
    if (layer->num_steps == num_steps) return true;
    if (!sequencer_core_set_layer_steps(layer_idx, num_steps)) return false;
    if (num_steps == SEQ_MAX_STEPS) {
        for (uint8_t track = 0; track < layer->num_tracks; track++) {
            seq_layer_copy_first_half(layer, track);
        }
    }
    layer->num_steps = num_steps;
    ui_clamp_index(&ui_state.selected_step, num_steps);
    return true;
}

void synth_ui_toggle_step_at_cursor(void)
{
    uint8_t layer_idx = ui_state.active_layer_idx;
    uint8_t track     = ui_state.selected_track;
    uint8_t step      = ui_state.selected_step;
    bool *cell = &ui_state.layers[layer_idx].grid[track][step];
    *cell = !*cell;
    sequencer_core_set_step(layer_idx, track, step, *cell);
}

static void show_banner(uint8_t banner_value)
{
    ui_state.banner_code = banner_value;
    ui_state.banner_frames_left = UI_BANNER_FRAMES;
    ui_force_redraw = true;
}

static void clear_all_solos(void)
{
    sequencer_core_clear_all_solos();
    show_banner(DISPLAY_BANNER_SOLO_CLEARED);
    ESP_LOGI(TAG_TASK, "solos cleared");
}

static void toggle_solo(voice_target_kind_t target)
{
    bool soloed = !vt_get_solo(target);
    vt_set_solo(target, soloed);
    show_banner(soloed ? DISPLAY_BANNER_SOLO_ON : DISPLAY_BANNER_SOLO_OFF);
    if (target == VT_ARP) {
        ESP_LOGI(TAG_TASK, "solo arp %s", soloed ? "on" : "off");
    } else {
        ESP_LOGI(TAG_TASK, "solo L%u T%u %s", ui_state.active_layer_idx + 1u,
                 ui_state.selected_track + 1u, soloed ? "on" : "off");
    }
}

void synth_ui_seq_solo_press(bool long_press)
{
    if (long_press) clear_all_solos();
    else            toggle_solo(VT_SELECTED_TRACK);
}

void synth_ui_arp_solo_press(bool long_press)
{
    if (long_press) clear_all_solos();
    else            toggle_solo(VT_ARP);
}

void synth_ui_seq_handle_button(void)
{
    synth_ui_toggle_step_at_cursor();
}

void synth_ui_toggle_playing(void)
{
    if (ui_state.playing) transport_stop_press();
    else                  transport_stop_play_press();
    ESP_LOGI(TAG_TASK, "Playback %s", ui_state.playing ? "started" : "stopped");
}

void synth_ui_set_bpm(uint16_t bpm)
{
    sequencer_core_set_bpm(bpm);
}

static uint8_t step_through_notes_and_chords(uint8_t note, int detents)
{
    const int direction = detents > 0 ? 1 : -1;
    for (int remaining = detents * direction; remaining > 0; remaining--) {
        note = seq_chords_selector_step(note, direction);
    }
    return note;
}

void synth_ui_adjust_track_note(int delta)
{
    uint8_t layer_idx = ui_state.active_layer_idx;
    uint8_t track     = ui_state.selected_track;
    seq_layer_t *layer = &ui_state.layers[layer_idx];
    bool melodic = layer_idx < ui_state.num_layers && layer->type == SEQ_LAYER_MELODIC;

    uint8_t source_note = sequencer_core_get_track_source_note(layer_idx, track);
    source_note = melodic ? step_through_notes_and_chords(source_note, delta)
                          : SEQ_CLAMP_U8(source_note + delta, 0, MIDI_NOTE_HIGHEST);
    sequencer_core_set_track_midi_note(layer_idx, track, source_note);

    uint8_t quantized_note = sequencer_core_get_track_resolved_note(layer_idx, track);
    layer->track_base_note[track] = quantized_note;
}

void synth_ui_set_pitch_edit_held(bool held)
{
    ui_state.pitch_edit_held = held;
}

void synth_ui_set_patch_select_held(bool held)
{
    ui_state.patch_select_held = held;
}

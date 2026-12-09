# Custom DX7-style FM/ALGO voices are a WIP feature, gated off by default
# (CONFIG_SYNTH_CUSTOM_FM). When disabled, none of the FM voice/preset/editor
# code is compiled; all reference sites are guarded by #if CONFIG_SYNTH_CUSTOM_FM.
set(fm_srcs)
if(CONFIG_SYNTH_CUSTOM_FM)
    list(APPEND fm_srcs
        "custompatches/fm_voice.c"
        "custompatches/fm_graph.c"
        "custompatches/fm_presets.c"
        "synth_ui/ui_screen_fm.c")
endif()

# Custom wavetable builder (CONFIG_SYNTH_CUSTOM_WT): the table math, its
# owner module and the WT screen; all reference sites are guarded by
# #if CONFIG_SYNTH_CUSTOM_WT.
set(wt_srcs)
if(CONFIG_SYNTH_CUSTOM_WT)
    list(APPEND wt_srcs
        "custompatches/wt_synth.c"
        "custompatches/wt_builder.c"
        "synth_ui/ui_screen_wt.c")
endif()

# Additive/partials voices are likewise WIP, gated off by default
# (CONFIG_SYNTH_ADDITIVE); all reference sites are guarded by
# #if CONFIG_SYNTH_ADDITIVE. No editor screen yet (fixed presets ship first).
set(additive_srcs)
if(CONFIG_SYNTH_ADDITIVE)
    list(APPEND additive_srcs
        "custompatches/additive_voice.c"
        "custompatches/additive_presets.c")
endif()

# DEV menu: temporary controls / diagnostics (CONFIG_SYNTH_DEV_MENU); all
# reference sites are guarded by #if CONFIG_SYNTH_DEV_MENU.
set(dev_srcs)
if(CONFIG_SYNTH_DEV_MENU)
    list(APPEND dev_srcs
        "synth_ui/ui_screen_dev.c"
        "synth_ui/ui_dev_riff.c"
        "sequencer_core/seq_core_dump.c")
endif()

idf_component_register(SRCS "live_play.c" "amy_helpers.c" "amy_fx.c" "fx_bus.c" "arp_core.c" "drop_core.c" "note_div.c" "quantizer.c" "prog_gen.c" "voice_config.c"
                            "synth_level.c" "mixer.c" "transport_stop.c"
                            "bus_dyn.c" "bus_dyn_duck.c" "bus_dyn_comp.c" "bus_dyn_lim.c"
                            "bus_dyn_env.c" "bus_dyn_kernels.c"
                            "lfo_bank.c" "lfo_targets.c"
                            "filter_scope.c"
                            "param_range.c"
                            "synth_ui/synth_ui_state.c"
                            "synth_ui/synth_ui_task.c"
                            "synth_ui/synth_ui_hint.c"
                            "synth_ui/ui_view_resolve.c"
                            "synth_ui/ui_editors.c"
                            "synth_ui/eg_shape.c"
                            "synth_ui/ui_patch_cycle.c"
                            "synth_ui/ui_screen_menu.c"
                            "synth_ui/ui_screen_fxmenu.c"
                            "synth_ui/ui_screen_dyn.c"
                            "synth_ui/ui_duck_graph.c"
                            "synth_ui/ui_screen_settings.c"
                            "synth_ui/ui_clock.c"
                            "synth_ui/ui_screen_layermenu.c"
                            "synth_ui/ui_screen_layer_sub.c"
                            "synth_ui/ui_voice_target.c"
                            "synth_ui/ui_screen_projects.c"
                            "synth_ui/ui_screen_arp.c"
                            "synth_ui/ui_screen_drop.c"
                            "synth_ui/ui_screen_drone.c"
                            "synth_ui/ui_screen_prog.c"
                            "synth_ui/ui_screen_chords.c"
                            "synth_ui/ui_screen_bounce.c"
                            "synth_ui/ui_screen_mixer.c"
                            "synth_ui/ui_mixer_quick.c"
                            "synth_ui/ui_quick_slots.c"
                            "synth_ui/ctl_param.c"
                            "synth_ui/midi_map.c"
                            "synth_ui/ui_ext_scheme.c"
                            "synth_ui/ui_screen_proggen.c"
                            "synth_ui/ui_screen_wireless.c"
                            "synth_ui/ui_screen_stepedit.c"
                            "synth_ui/ui_screen_ratchet.c"
                            "synth_ui/ui_screen_dropseg.c"
                            "sequencer_core/seq_core_state.c"
                            "sequencer_core/seq_core_engine.c"
                            "sequencer_core/seq_core_synth.c"
                            "sequencer_core/seq_core_editors.c"
                            "sequencer_core/seq_core_env.c"
                            "sequencer_core/seq_core_filter.c"
                            "sequencer_core/seq_core_dist.c"
                            "sequencer_core/seq_core_lfo.c"
                            "sequencer_core/seq_core_progression.c"
                            "sequencer_core/seq_core_tempo.c"
                            "sequencer_core/seq_core_trig.c"
                            "sequencer_core/seq_trig_pump.c"
                            "sequencer_core/seq_core_snapshot.c"
                            "sequencer_core/seq_chords.c"
                            "custompatches/drone_core.c"
                            "custompatches/drone_common.c"
                            "custompatches/bass_presets.c"
                            "custompatches/sample_rec.c"
                            "custompatches/clip_bounce.c"
                            "custompatches/clip_player.c"
                            "custompatches/drum_cache.c"
                            "custompatches/wavetable_bank.c"
                            "project/project_snapshot.c"
                            ${fm_srcs}
                            ${wt_srcs}
                            ${additive_srcs}
                            ${dev_srcs}
                       INCLUDE_DIRS "include" "sequencer_core" "project"
                       PRIV_INCLUDE_DIRS "."
                       REQUIRES u8g2 display amy ext_ctrl_proto
                       PRIV_REQUIRES seq_clamp project_store usb_audio wireless diagnostics esp_app_format esp_partition)

# Built-in project templates: gen_templates.py checks its codec against the
# firmware sources it reads (fails the build on drift), then writes every
# template spec as an embedded .amp image (project_templates.h). It writes the
# firmware headers it parsed to a depfile; DEPENDS carries only the Python side.
if(CONFIG_SYNTH_PROJECT_STORE)
    idf_build_get_property(python PYTHON)
    set(tpl_dir "${CMAKE_CURRENT_LIST_DIR}/project/templates")
    set(tpl_out "${CMAKE_CURRENT_BINARY_DIR}/project_templates_data.c")
    file(GLOB tpl_py CONFIGURE_DEPENDS "${tpl_dir}/*.py")
    set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/..")
    add_custom_command(
        OUTPUT "${tpl_out}"
        COMMAND ${python} gen_templates.py --check-src "${comp_dir}" --out "${tpl_out}"
                --depfile "${tpl_out}.d"
        DEPENDS ${tpl_py}
        DEPFILE "${tpl_out}.d"
        WORKING_DIRECTORY "${tpl_dir}"
        VERBATIM)
    target_sources(${COMPONENT_LIB} PRIVATE "${tpl_out}" "${CMAKE_CURRENT_LIST_DIR}/project/project_templates.c")
endif()
# -Wstack-usage is GCC-only; clang rejects the unknown warning option under -Werror.
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(${COMPONENT_LIB} PRIVATE "-Wstack-usage=1024")
endif()
set_source_files_properties(
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/synth_ui_state.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/synth_ui_task.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_view_resolve.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_editors.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_patch_cycle.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_screen_menu.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_screen_fxmenu.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_screen_dyn.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_screen_settings.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_screen_projects.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_screen_wireless.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_screen_arp.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_screen_drop.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_screen_drone.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_screen_prog.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_screen_layermenu.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_screen_stepedit.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_screen_ratchet.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_screen_dropseg.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_screen_fm.c"
    "${CMAKE_CURRENT_LIST_DIR}/synth_ui/ui_screen_wt.c"
    PROPERTIES COMPILE_OPTIONS "-Os"
)
set_source_files_properties(
    "${CMAKE_CURRENT_LIST_DIR}/sequencer_core/seq_core_state.c"
    "${CMAKE_CURRENT_LIST_DIR}/sequencer_core/seq_core_engine.c"
    "${CMAKE_CURRENT_LIST_DIR}/sequencer_core/seq_core_synth.c"
    "${CMAKE_CURRENT_LIST_DIR}/sequencer_core/seq_core_editors.c"
    "${CMAKE_CURRENT_LIST_DIR}/sequencer_core/seq_core_env.c"
    "${CMAKE_CURRENT_LIST_DIR}/sequencer_core/seq_core_filter.c"
    "${CMAKE_CURRENT_LIST_DIR}/sequencer_core/seq_core_dist.c"
    "${CMAKE_CURRENT_LIST_DIR}/sequencer_core/seq_core_lfo.c"
    "${CMAKE_CURRENT_LIST_DIR}/sequencer_core/seq_core_progression.c"
    "${CMAKE_CURRENT_LIST_DIR}/sequencer_core/seq_core_tempo.c"
    "${CMAKE_CURRENT_LIST_DIR}/sequencer_core/seq_core_trig.c"
    PROPERTIES COMPILE_OPTIONS "-O2"
)

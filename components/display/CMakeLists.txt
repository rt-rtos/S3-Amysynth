idf_component_register(
    SRCS
         "screens/display_arp.c" "screens/display_dev.c" "screens/display_drone.c" "screens/display_drop.c" "screens/display_dropseg.c" "screens/display_fm.c" "screens/display_menu.c" "screens/display_mixer.c" "screens/display_prog.c" "screens/display_ratchet.c" "screens/display_seq.c" "screens/display_stepedit.c" "screens/display_wt.c"
         "overlays/display_badge.c" "overlays/display_dist.c" "overlays/display_env.c" "overlays/display_hint.c" "overlays/display_lfo.c" "overlays/filter_graph.c" "overlays/graph_popup.c"
         "common/display_draw.c" "common/display_text.c" "common/display_ticklane.c" "common/patch_names.c"
         "panel/display_flush.c" "panel/display_flush_runs.c" "panel/priv_i2c_u8g2.c"
    INCLUDE_DIRS "screens" "overlays" "common" "panel"
    # synth_core provides seq_model.h (engine-owned data model consumed by the
    # renderer). IDF resolves the resulting synth_core <-> display requirement
    # cycle; a header-only seq_model component would remove it (spec-08 Option B).
    REQUIRES esp_driver_i2c esp_driver_gpio u8g2 synth_core
    PRIV_REQUIRES seq_clamp
)
# -Wstack-usage is GCC-only; clang rejects the unknown warning option under -Werror.
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(${COMPONENT_LIB} PRIVATE "-Wstack-usage=1024")
endif()
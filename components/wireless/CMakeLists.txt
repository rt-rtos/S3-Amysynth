# On-demand wireless services (BLE MIDI transport and the radio manager); the
# MIDI parser they feed is the midi_core component. Sources compile only when
# CONFIG_SYNTH_WIRELESS is enabled; otherwise this registers as a header-only
# component so dependents can keep an unconditional PRIV_REQUIRES on it.
set(srcs)
if(CONFIG_SYNTH_WIRELESS)
    list(APPEND srcs
        "radio_manager.c"
        "ble_midi.c")
endif()

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "include"
    REQUIRES midi_core
    PRIV_REQUIRES bt nvs_flash
)

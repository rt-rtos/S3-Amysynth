/*
 @licstart  The following is the entire license notice for the JavaScript code in this file.

 The MIT License (MIT)

 Copyright (C) 1997-2020 by Dimitri van Heesch

 Permission is hereby granted, free of charge, to any person obtaining a copy of this software
 and associated documentation files (the "Software"), to deal in the Software without restriction,
 including without limitation the rights to use, copy, modify, merge, publish, distribute,
 sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is
 furnished to do so, subject to the following conditions:

 The above copyright notice and this permission notice shall be included in all copies or
 substantial portions of the Software.

 THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING
 BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
 DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 @licend  The above is the entire license notice for the JavaScript code in this file
*/
var NAVTREE =
[
  [ "S3-Amysynth", "index.html", [
    [ "Try it in the browser", "index.html#autotoc_md0", null ],
    [ "Prototype Video", "index.html#autotoc_md1", null ],
    [ "What it does", "index.html#autotoc_md2", null ],
    [ "Hardware", "index.html#autotoc_md3", null ],
    [ "Software", "index.html#autotoc_md4", null ],
    [ "Architecture notes", "index.html#autotoc_md5", [
      [ "Project storage", "index.html#autotoc_md6", null ]
    ] ],
    [ "Optimization & performance", "index.html#autotoc_md7", null ],
    [ "Diagnostics", "index.html#autotoc_md8", [
      [ "Always on - render heartbeat", "index.html#autotoc_md9", null ],
      [ "Always on - status LED", "index.html#autotoc_md10", null ],
      [ "CONFIG_USB_AUDIO_DIAGNOSTICS - ring-buffer detail", "index.html#autotoc_md11", null ],
      [ "CONFIG_AMYSYNTH_RTOS_STATS - task & core profiling", "index.html#autotoc_md12", null ],
      [ "CONFIG_AMYSYNTH_HEAP_CHECK - heap-corruption bisection", "index.html#autotoc_md13", null ],
      [ "Performance implications of leaving diagnostics on", "index.html#autotoc_md14", null ]
    ] ],
    [ "Usage Guide", "index.html#autotoc_md15", [
      [ "Controls", "index.html#autotoc_md16", null ],
      [ "Screens and navigation", "index.html#autotoc_md18", null ],
      [ "Sequencer", "index.html#autotoc_md20", null ],
      [ "Mixer", "index.html#autotoc_md22", null ],
      [ "Menu - runtime parameters", "index.html#autotoc_md24", null ],
      [ "Effects page (menu → FX)", "index.html#autotoc_md26", null ],
      [ "Settings (menu → Settings)", "index.html#autotoc_md28", null ],
      [ "Chord presets (menu → Chords)", "index.html#autotoc_md30", null ],
      [ "Projects (menu → Projects)", "index.html#autotoc_md32", null ],
      [ "Wireless - BLE MIDI in (menu → Wireless)", "index.html#autotoc_md34", null ],
      [ "Loop bounce and clips (menu → Bounce)", "index.html#autotoc_md36", null ],
      [ "Resampler (menu → Bounce → Sample)", "index.html#autotoc_md38", null ],
      [ "Arpeggiator", "index.html#autotoc_md40", null ],
      [ "Drones", "index.html#autotoc_md42", null ],
      [ "Ball drop (early prototype)", "index.html#autotoc_md43", null ],
      [ "Chord progression (Prog screen)", "index.html#autotoc_md45", null ],
      [ "Non-obvious quirks", "index.html#autotoc_md47", null ]
    ] ],
    [ "Voice editors", "index.html#autotoc_md49", [
      [ "Envelope (ADSR) editor", "index.html#autotoc_md50", null ],
      [ "Filter editor", "index.html#autotoc_md52", null ],
      [ "LFO editor", "index.html#autotoc_md54", null ],
      [ "Distortion editor", "index.html#autotoc_md56", null ]
    ] ],
    [ "Voice builders", "index.html#autotoc_md57", null ],
    [ "Documentation", "index.html#autotoc_md59", null ],
    [ "Building", "index.html#autotoc_md60", null ],
    [ "Project context", "index.html#autotoc_md61", null ],
    [ "Controls", "md_CONTROLS.html", [
      [ "Inputs", "md_CONTROLS.html#autotoc_md63", null ],
      [ "Screen and overlay precedence", "md_CONTROLS.html#autotoc_md64", null ],
      [ "Global gestures", "md_CONTROLS.html#autotoc_md65", null ],
      [ "Hint strip", "md_CONTROLS.html#autotoc_md66", null ],
      [ "Sequencer screen (Seq)", "md_CONTROLS.html#autotoc_md67", null ],
      [ "Step Trig popup", "md_CONTROLS.html#autotoc_md68", null ],
      [ "Ratchet grid", "md_CONTROLS.html#autotoc_md69", null ],
      [ "Menu", "md_CONTROLS.html#autotoc_md70", [
        [ "Projects page", "md_CONTROLS.html#autotoc_md71", null ]
      ] ],
      [ "ADSR (graph) editor", "md_CONTROLS.html#autotoc_md72", null ],
      [ "Duck shape graph", "md_CONTROLS.html#autotoc_md73", null ],
      [ "Filter editor", "md_CONTROLS.html#autotoc_md74", null ],
      [ "LFO editor", "md_CONTROLS.html#autotoc_md75", null ],
      [ "DIST editor", "md_CONTROLS.html#autotoc_md76", null ],
      [ "Mixer screen", "md_CONTROLS.html#autotoc_md77", null ],
      [ "Arp screen", "md_CONTROLS.html#autotoc_md78", null ],
      [ "Ball drop screen", "md_CONTROLS.html#autotoc_md79", null ],
      [ "Drone screen", "md_CONTROLS.html#autotoc_md80", null ],
      [ "Prog screen", "md_CONTROLS.html#autotoc_md81", null ],
      [ "FM screen", "md_CONTROLS.html#autotoc_md82", [
        [ "Linking", "md_CONTROLS.html#autotoc_md83", null ]
      ] ],
      [ "WT screen", "md_CONTROLS.html#autotoc_md84", null ],
      [ "DEV screen", "md_CONTROLS.html#autotoc_md85", null ]
    ] ],
    [ "Voice builders", "md_VOICE-BUILDERS.html", [
      [ "FM Custom (patch 276)", "md_VOICE-BUILDERS.html#autotoc_md88", [
        [ "Screen", "md_VOICE-BUILDERS.html#autotoc_md89", null ],
        [ "Controls", "md_VOICE-BUILDERS.html#autotoc_md90", null ],
        [ "Page 2: frequency and envelope", "md_VOICE-BUILDERS.html#autotoc_md91", null ],
        [ "Custom topologies and their limits", "md_VOICE-BUILDERS.html#autotoc_md92", null ],
        [ "Ranges and guard rails", "md_VOICE-BUILDERS.html#autotoc_md93", null ],
        [ "Presets and the Custom voice", "md_VOICE-BUILDERS.html#autotoc_md94", null ],
        [ "How it is built", "md_VOICE-BUILDERS.html#autotoc_md95", null ]
      ] ],
      [ "Custom wavetable (patch 288)", "md_VOICE-BUILDERS.html#autotoc_md97", [
        [ "What the parameters do", "md_VOICE-BUILDERS.html#autotoc_md98", null ],
        [ "Things to try", "md_VOICE-BUILDERS.html#autotoc_md99", null ],
        [ "Frame position: Frame and FRM", "md_VOICE-BUILDERS.html#autotoc_md100", null ],
        [ "What it will not let you build", "md_VOICE-BUILDERS.html#autotoc_md101", null ],
        [ "Known limits", "md_VOICE-BUILDERS.html#autotoc_md102", null ],
        [ "How it is built", "md_VOICE-BUILDERS.html#autotoc_md103", null ]
      ] ]
    ] ],
    [ "Multi-Layer Sequencer Architecture", "md_SEQUENCER-ARCHITECTURE.html", [
      [ "</blockquote>", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md105", null ],
      [ "Overview", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md106", null ],
      [ "Data Model", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md108", [
        [ "seq_layer_t  (sequencer_core/seq_model.h)", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md109", null ],
        [ "UI state", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md110", null ],
        [ "Compile-time limits (seq_model.h)", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md111", null ]
      ] ],
      [ "AMY Scheduling", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md113", [
        [ "Tag layout", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md114", null ],
        [ "Period derivation", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md115", null ],
        [ "Freeze horizon", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md116", null ],
        [ "Gate widths", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md117", null ]
      ] ],
      [ "AMY Synth Slot Assignment", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md119", null ],
      [ "Public API", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md121", null ],
      [ "Button Mapping", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md123", null ],
      [ "OLED Display Layout", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md125", null ],
      [ "FreeRTOS Task Summary", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md127", null ],
      [ "Initialization Sequence", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md129", null ],
      [ "Future Development Considerations", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md131", [
        [ "More than 4 layers", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md132", null ],
        [ "Whole-layer mute / play-stop per layer", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md133", null ],
        [ "Saving patterns", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md134", null ],
        [ "AMY write_samples_fn / future upstream UAC support", "md_SEQUENCER-ARCHITECTURE.html#autotoc_md135", null ]
      ] ]
    ] ],
    [ "AMY Local Edits", "md_AMY-EDITS.html", [
      [ "Dropped (merged upstream)", "md_AMY-EDITS.html#autotoc_md137", [
        [ "Retired without an upstream equivalent", "md_AMY-EDITS.html#autotoc_md138", null ]
      ] ],
      [ "Active local edits", "md_AMY-EDITS.html#autotoc_md139", [
        [ "amy.h + amy.c + envelope.c + patches.c + api.c - mod source named by synth, phase warp, free-running mod synths (experimental)", "md_AMY-EDITS.html#autotoc_md140", null ],
        [ "patches.c - a synth-addressed reset_osc keeps the instrument's bus (upstream PR candidate)", "md_AMY-EDITS.html#autotoc_md141", null ],
        [ "amy.c + amy.h + patches.c - highest_bus raised when a delta plays; user patches keep bus numbers (upstream PR candidate)", "md_AMY-EDITS.html#autotoc_md142", null ],
        [ "pcm.c + amy.h - pcm_wavetable_ladder_rebuild_rung() (local)", "md_AMY-EDITS.html#autotoc_md143", null ],
        [ "oscillators.c — render-path arithmetic (2026-09-18 asmdiff probe)", "md_AMY-EDITS.html#autotoc_md144", null ],
        [ "oscillators.c + amy.h - Karplus-Strong excitation shaping (local trial)", "md_AMY-EDITS.html#autotoc_md145", null ],
        [ "algorithms.c + amy.h — amy_num_algorithms count export (upstream PR candidate)", "md_AMY-EDITS.html#autotoc_md146", null ],
        [ "algorithms.c + amy.h — custom operator programs + amy_algorithm_ops() read accessor", "md_AMY-EDITS.html#autotoc_md147", null ],
        [ "amy.c - a zero CONST amp coef means off in amp_combine_controls (upstream PR candidate)", "md_AMY-EDITS.html#autotoc_md148", null ],
        [ "algorithms.c / amy.c — PIE block clears in amy_render() (local extension of upstream's kernel)", "md_AMY-EDITS.html#autotoc_md149", null ],
        [ "src/amy.c — skip the dead dual-core bus sum", "md_AMY-EDITS.html#autotoc_md150", null ],
        [ "src/amy.h — 48 kHz sample rate on ESP", "md_AMY-EDITS.html#autotoc_md151", null ],
        [ "src/amy.h — Kconfig-gated fixed-point toggle", "md_AMY-EDITS.html#autotoc_md152", null ],
        [ "src/amy_fixedpoint.h — ldexpf SHIFTL/SHIFTR", "md_AMY-EDITS.html#autotoc_md153", null ],
        [ "src/amy.c — Render lock", "md_AMY-EDITS.html#autotoc_md154", null ],
        [ "src/amy.c — delta-pool PSRAM spill, no-abort cap", "md_AMY-EDITS.html#autotoc_md155", null ],
        [ "src/filters.c + src/oscillators.c — residual IRAM annotations", "md_AMY-EDITS.html#autotoc_md156", null ],
        [ "src/saw_lutset_fxpt.h — saw LUT set pinned to internal DRAM", "md_AMY-EDITS.html#autotoc_md157", null ],
        [ "src/sequencer.c — sequencer_init() OOM guard", "md_AMY-EDITS.html#autotoc_md158", null ],
        [ "src/sequencer.c + src/sequencer.h — periodic-entry horizon (upstream PR candidate)", "md_AMY-EDITS.html#autotoc_md159", null ],
        [ "src/sequencer.c + src/sequencer.h - periodic-entry start (upstream PR candidate, with the horizon)", "md_AMY-EDITS.html#autotoc_md160", null ],
        [ "src/amy.h + src/amy.c - RESET_NOTE_CUT, synth-scoped hard stop (upstream PR candidate)", "md_AMY-EDITS.html#autotoc_md161", null ],
        [ "src/sequencer.c + src/sequencer.h — sequencer_tag_count() read accessor", "md_AMY-EDITS.html#autotoc_md162", null ],
        [ "pcm.c + amy.h — pcm_osc_frame() read accessor (upstream PR candidate)", "md_AMY-EDITS.html#autotoc_md163", null ],
        [ "pcm.c + amy.h — pcm_shrink_preset() (upstream PR candidate)", "md_AMY-EDITS.html#autotoc_md164", null ],
        [ "src/amy.h + src/amy.c — COARSE profiler mode", "md_AMY-EDITS.html#autotoc_md165", null ],
        [ "Kconfig + CMakeLists.txt — wavetable oscillator build flag", "md_AMY-EDITS.html#autotoc_md166", null ],
        [ "Kconfig + CMakeLists.txt — Gamma TR-808 PCM bank flag", "md_AMY-EDITS.html#autotoc_md167", null ],
        [ "pcm.c + amy.h — gamma9001 map read accessors (upstream PR candidate)", "md_AMY-EDITS.html#autotoc_md168", null ],
        [ "pcm.c + amy.h — amy_gamma9001_pcm_bytes() accessor (LOCAL EDIT)", "md_AMY-EDITS.html#autotoc_md169", null ],
        [ "amy.h + api.c + parse.c + sequencer.c - ram_caps_sequencer for sequencer wire strings", "md_AMY-EDITS.html#autotoc_md170", null ],
        [ "patches.c + amy.h - amy_voice_base_osc() read accessor", "md_AMY-EDITS.html#autotoc_md171", null ],
        [ "patches.c + amy.h - amy_patch_oscs_per_voice() read accessor", "md_AMY-EDITS.html#autotoc_md172", null ],
        [ "instrument.c - instrument_get_num_voices() clamps the voice-list copy", "md_AMY-EDITS.html#autotoc_md173", null ],
        [ "CMakeLists.txt - component build settings", "md_AMY-EDITS.html#autotoc_md174", null ]
      ] ],
      [ "Deferred / needs porting", "md_AMY-EDITS.html#autotoc_md175", null ],
      [ "AMY Local Edits", "md_AMY-EDITS.html#autotoc_md177", [
        [ "2026-12-08 — Upstream sync v1.2.200 -> v1.2.222", "md_AMY-EDITS.html#autotoc_md178", null ],
        [ "2026-10-24 — No ESP output halving", "md_AMY-EDITS.html#autotoc_md179", null ],
        [ "2026-10-23 — Wavetable pitch ladder", "md_AMY-EDITS.html#autotoc_md180", null ],
        [ "2026-10-23 — Unison frame spread", "md_AMY-EDITS.html#autotoc_md181", null ],
        [ "2026-10-20 — Unison cluster: upstream PR shape", "md_AMY-EDITS.html#autotoc_md182", null ],
        [ "2026-10-16 — Sequencer: helper, NULL-wire guard, tick re-check", "md_AMY-EDITS.html#autotoc_md183", null ],
        [ "2026-10-16 — Sequencer clear and alloc cost", "md_AMY-EDITS.html#autotoc_md184", null ],
        [ "2026-10-14 — Upstream sync v1.2.163 -> v1.2.200", "md_AMY-EDITS.html#autotoc_md185", null ],
        [ "2026-09-05 — Upstream sync v1.2.160 -> v1.2.163", "md_AMY-EDITS.html#autotoc_md186", null ],
        [ "2026-08-28 — Upstream sync v1.2.145 -> v1.2.160", "md_AMY-EDITS.html#autotoc_md187", null ],
        [ "2026-08-07 — amy_patch_oscs_per_voice() read accessor", "md_AMY-EDITS.html#autotoc_md188", null ],
        [ "2026-08-07 — PSRAM fallback for wire-string allocations (post-sync fix)", "md_AMY-EDITS.html#autotoc_md189", null ],
        [ "2026-08-11 — ram_caps_oscs config knob (PSRAM osc-state arena)", "md_AMY-EDITS.html#autotoc_md190", null ],
        [ "2026-08-07 — ram_caps_sequencer config knob (PSRAM-first wire storage)", "md_AMY-EDITS.html#autotoc_md191", null ],
        [ "2026-08-07 — Upstream sync v1.2.104 -> v1.2.121", "md_AMY-EDITS.html#autotoc_md192", null ],
        [ "2026-08-04", "md_AMY-EDITS.html#autotoc_md193", null ],
        [ "2026-07-28 — Upstream sync v1.2.31 -> v1.2.104", "md_AMY-EDITS.html#autotoc_md194", null ],
        [ "2026-07-28", "md_AMY-EDITS.html#autotoc_md195", null ],
        [ "2026-07-25", "md_AMY-EDITS.html#autotoc_md196", null ],
        [ "2026-07-23", "md_AMY-EDITS.html#autotoc_md197", null ],
        [ "2026-06-20 - Not Active", "md_AMY-EDITS.html#autotoc_md198", null ],
        [ "2026-06-19", "md_AMY-EDITS.html#autotoc_md199", null ],
        [ "2026-06-18", "md_AMY-EDITS.html#autotoc_md200", null ],
        [ "2026-06-17", "md_AMY-EDITS.html#autotoc_md201", null ],
        [ "2026-03-21", "md_AMY-EDITS.html#autotoc_md202", null ],
        [ "2026-03-31", "md_AMY-EDITS.html#autotoc_md203", null ],
        [ "2026-04-02", "md_AMY-EDITS.html#autotoc_md204", null ],
        [ "2026-04-03", "md_AMY-EDITS.html#autotoc_md205", null ],
        [ "2026-03-22", "md_AMY-EDITS.html#autotoc_md206", null ]
      ] ]
    ] ],
    [ "usb_device_uac Local Edits", "md_UAC-EDITS.html", [
      [ "Active edits", "md_UAC-EDITS.html#autotoc_md208", [
        [ "1. MIC EP-IN FIFO depth as a Kconfig tunable", "md_UAC-EDITS.html#autotoc_md209", null ],
        [ "2. EP-IN FIFO prefill at stream open", "md_UAC-EDITS.html#autotoc_md210", null ],
        [ "3. Direct-write room-sized mic supply (mailbox retired, async source)", "md_UAC-EDITS.html#autotoc_md211", null ],
        [ "4. Supply-path diagnostics (Kconfig-gated)", "md_UAC-EDITS.html#autotoc_md212", null ]
      ] ],
      [ "Dropped / superseded", "md_UAC-EDITS.html#autotoc_md213", null ],
      [ "Re-vendor checklist", "md_UAC-EDITS.html#autotoc_md214", null ]
    ] ],
    [ "display — display layer", "md_components_2display_2README.html", [
      [ "What it provides", "md_components_2display_2README.html#autotoc_md216", null ],
      [ "Files", "md_components_2display_2README.html#autotoc_md217", [
        [ "screens/", "md_components_2display_2README.html#autotoc_md218", null ],
        [ "overlays/", "md_components_2display_2README.html#autotoc_md219", null ],
        [ "common/", "md_components_2display_2README.html#autotoc_md220", null ],
        [ "panel/", "md_components_2display_2README.html#autotoc_md221", null ]
      ] ],
      [ "Design", "md_components_2display_2README.html#autotoc_md222", null ],
      [ "Filter editor (filter_graph)", "md_components_2display_2README.html#autotoc_md223", [
        [ "UI overview", "md_components_2display_2README.html#autotoc_md224", null ],
        [ "Cursor and controls", "md_components_2display_2README.html#autotoc_md225", null ],
        [ "filter_graph_t — data struct", "md_components_2display_2README.html#autotoc_md226", null ],
        [ "Response model", "md_components_2display_2README.html#autotoc_md227", null ],
        [ "Constants", "md_components_2display_2README.html#autotoc_md228", null ]
      ] ],
      [ "HAL quick usage", "md_components_2display_2README.html#autotoc_md229", null ],
      [ "Notes", "md_components_2display_2README.html#autotoc_md230", null ]
    ] ],
    [ "Rotary Encoder Component", "md_components_2rotary__encoder_2README.html", [
      [ "Features", "md_components_2rotary__encoder_2README.html#autotoc_md232", null ],
      [ "Primary API", "md_components_2rotary__encoder_2README.html#autotoc_md233", null ]
    ] ],
    [ "status_led Component", "md_components_2status__led_2README.html", [
      [ "Features", "md_components_2status__led_2README.html#autotoc_md235", null ],
      [ "Architecture", "md_components_2status__led_2README.html#autotoc_md236", [
        [ "Load measurement", "md_components_2status__led_2README.html#autotoc_md237", null ],
        [ "Contract", "md_components_2status__led_2README.html#autotoc_md238", null ]
      ] ],
      [ "Public API (status_led.h)", "md_components_2status__led_2README.html#autotoc_md239", null ],
      [ "Configuration", "md_components_2status__led_2README.html#autotoc_md240", null ],
      [ "Notes", "md_components_2status__led_2README.html#autotoc_md241", null ]
    ] ],
    [ "Standalone Arpeggiator Architecture", "md_components_2synth__core_2ARP-ARCHITECTURE.html", [
      [ "</blockquote>", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md243", null ],
      [ "Overview", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md244", null ],
      [ "Architecture", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md245", [
        [ "Emit path", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md246", null ]
      ] ],
      [ "Data Model", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md248", [
        [ "arp_state_t  (arp_core.c, file-static s_arp)", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md249", null ],
        [ "arp_view_t  (display_arp.h)", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md250", null ],
        [ "Compile-time limits", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md251", null ]
      ] ],
      [ "AMY Scheduling", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md253", [
        [ "Tag window", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md254", null ],
        [ "Rate → ticks", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md255", null ],
        [ "Sequence computation (arp_reschedule)", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md256", null ]
      ] ],
      [ "Sound selection", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md258", null ],
      [ "AMY Synth Slot", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md260", null ],
      [ "Refresh Coalescing (performance)", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md262", null ],
      [ "</blockquote>", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md263", null ],
      [ "Public API", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md264", [
        [ "arp_core.h", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md265", null ],
        [ "sequencer_core.h (AMY bridge)", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md266", null ]
      ] ],
      [ "Screen, Input, and Isolation", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md268", [
        [ "Screen selection", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md269", null ],
        [ "Arp screen input", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md270", null ],
        [ "Layer page ARP entry, mute and solo", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md271", null ],
        [ "Seq/Arp isolation (main/input_dispatch.c)", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md272", null ]
      ] ],
      [ "OLED Display Layout (display_arp.c)", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md274", null ],
      [ "Boot Defaults (Kconfig, arp_core_init)", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md276", null ],
      [ "Persistence", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md278", null ],
      [ "Future Development Considerations", "md_components_2synth__core_2ARP-ARCHITECTURE.html#autotoc_md280", null ]
    ] ],
    [ "Stutter House Drone — Architecture", "md_components_2synth__core_2custompatches_2DRONE.html", [
      [ "Files", "md_components_2synth__core_2custompatches_2DRONE.html#autotoc_md282", null ],
      [ "Signal flow", "md_components_2synth__core_2custompatches_2DRONE.html#autotoc_md283", null ],
      [ "Voice model", "md_components_2synth__core_2custompatches_2DRONE.html#autotoc_md284", [
        [ "The stutter gate", "md_components_2synth__core_2custompatches_2DRONE.html#autotoc_md285", null ],
        [ "How the amplitude / stutter math works", "md_components_2synth__core_2custompatches_2DRONE.html#autotoc_md286", null ]
      ] ],
      [ "Chords", "md_components_2synth__core_2custompatches_2DRONE.html#autotoc_md287", [
        [ "Progression follow", "md_components_2synth__core_2custompatches_2DRONE.html#autotoc_md288", null ]
      ] ],
      [ "Tempo sync", "md_components_2synth__core_2custompatches_2DRONE.html#autotoc_md289", null ],
      [ "ADSR envelope (shared ADSR editor)", "md_components_2synth__core_2custompatches_2DRONE.html#autotoc_md290", null ],
      [ "Patches", "md_components_2synth__core_2custompatches_2DRONE.html#autotoc_md291", null ],
      [ "Synth slots & tag budget", "md_components_2synth__core_2custompatches_2DRONE.html#autotoc_md292", null ],
      [ "Persistence", "md_components_2synth__core_2custompatches_2DRONE.html#autotoc_md293", null ],
      [ "Concurrency / safety", "md_components_2synth__core_2custompatches_2DRONE.html#autotoc_md294", null ],
      [ "Input map (drone screen)", "md_components_2synth__core_2custompatches_2DRONE.html#autotoc_md295", null ],
      [ "Screen layout (parameter list)", "md_components_2synth__core_2custompatches_2DRONE.html#autotoc_md296", null ],
      [ "Global FX (related — lives in the menu's FX page, not the drone)", "md_components_2synth__core_2custompatches_2DRONE.html#autotoc_md297", null ]
    ] ],
    [ "Engine semantics - app conventions over AMY", "md_components_2synth__core_2ENGINE-SEMANTICS.html", [
      [ "LFO: native carrier vs software stepper", "md_components_2synth__core_2ENGINE-SEMANTICS.html#autotoc_md299", null ],
      [ "Voice blocks and deferred authority", "md_components_2synth__core_2ENGINE-SEMANTICS.html#autotoc_md300", null ],
      [ "Editor preview and cancel", "md_components_2synth__core_2ENGINE-SEMANTICS.html#autotoc_md301", null ],
      [ "Where each AMY-facing fact is stated", "md_components_2synth__core_2ENGINE-SEMANTICS.html#autotoc_md302", null ]
    ] ],
    [ "synth_core Component", "md_components_2synth__core_2README.html", [
      [ "Layout", "md_components_2synth__core_2README.html#autotoc_md304", null ],
      [ "Highlights", "md_components_2synth__core_2README.html#autotoc_md305", null ],
      [ "Initialization", "md_components_2synth__core_2README.html#autotoc_md306", null ],
      [ "Melodic Envelope System", "md_components_2synth__core_2README.html#autotoc_md307", [
        [ "Data flow", "md_components_2synth__core_2README.html#autotoc_md308", null ],
        [ "Deferred authority over patches", "md_components_2synth__core_2README.html#autotoc_md309", null ],
        [ "Kconfig options", "md_components_2synth__core_2README.html#autotoc_md310", null ],
        [ "ADSR editor (synth_ui/ui_editors.c)", "md_components_2synth__core_2README.html#autotoc_md311", null ],
        [ "Voice sizing", "md_components_2synth__core_2README.html#autotoc_md312", null ]
      ] ],
      [ "Scale Table", "md_components_2synth__core_2README.html#autotoc_md313", null ]
    ] ],
    [ "software_lfo", "md_components_2synth__core_2sequencer__core_2software__lfo.html", null ],
    [ "Unison - detuned copies on one oscillator", "md_components_2synth__core_2UNISON.html", [
      [ "The engine cluster", "md_components_2synth__core_2UNISON.html#autotoc_md316", null ],
      [ "The app model: voice_unison_t", "md_components_2synth__core_2UNISON.html#autotoc_md317", [
        [ "Stack modes", "md_components_2synth__core_2UNISON.html#autotoc_md318", null ],
        [ "Effective count", "md_components_2synth__core_2UNISON.html#autotoc_md319", null ],
        [ "Mapping to AMY fields", "md_components_2synth__core_2UNISON.html#autotoc_md320", null ]
      ] ],
      [ "Who owns a unison setting", "md_components_2synth__core_2UNISON.html#autotoc_md321", null ],
      [ "Which patches carry it", "md_components_2synth__core_2UNISON.html#autotoc_md322", null ],
      [ "LFO", "md_components_2synth__core_2UNISON.html#autotoc_md323", null ],
      [ "Persistence", "md_components_2synth__core_2UNISON.html#autotoc_md324", null ]
    ] ],
    [ "USB Audio Component", "md_components_2usb__audio_2README.html", [
      [ "Features", "md_components_2usb__audio_2README.html#autotoc_md326", null ],
      [ "Architecture", "md_components_2usb__audio_2README.html#autotoc_md327", [
        [ "Dropout counters", "md_components_2usb__audio_2README.html#autotoc_md328", null ]
      ] ],
      [ "Public API (usb_audio.h)", "md_components_2usb__audio_2README.html#autotoc_md329", null ],
      [ "How the project drives it", "md_components_2usb__audio_2README.html#autotoc_md330", null ],
      [ "Configuration", "md_components_2usb__audio_2README.html#autotoc_md331", null ]
    ] ],
    [ "Data Structures", "annotated.html", [
      [ "Data Structures", "annotated.html", "annotated_dup" ],
      [ "Data Structure Index", "classes.html", null ],
      [ "Data Fields", "functions.html", [
        [ "All", "functions.html", "functions_dup" ],
        [ "Variables", "functions_vars.html", "functions_vars" ]
      ] ]
    ] ],
    [ "Files", "files.html", [
      [ "File List", "files.html", "files_dup" ],
      [ "Globals", "globals.html", [
        [ "All", "globals.html", "globals_dup" ],
        [ "Functions", "globals_func.html", "globals_func" ],
        [ "Variables", "globals_vars.html", "globals_vars" ],
        [ "Typedefs", "globals_type.html", null ],
        [ "Enumerations", "globals_enum.html", null ],
        [ "Enumerator", "globals_eval.html", "globals_eval" ],
        [ "Macros", "globals_defs.html", "globals_defs" ]
      ] ]
    ] ]
  ] ]
];

var NAVTREEINDEX =
[
"additive__presets_8c.html",
"amy_8h.html#a0fbcb3dda9d1105743af267666368c4b",
"amy_8h.html#a58c80be3f71f64da8c970f9b9a603a2f",
"amy_8h.html#ac4a75d882dbbe3228a071382e1203f7d",
"amy__fx_8h.html#afa3c19c31bfa0973c094475f923245bd",
"arp__core_8c.html#a638e63958f023c8dee582039196ee856",
"bus__dyn_8c.html#ad13abcf871b029c2dce72897c6245d08",
"bus__dyn__lim_8c.html#a32ce3c73961a9ab7d00cc0f41f5b152e",
"clip__player_8h.html#a59258f00075c13507430f91fcb97a670",
"diag__report_8c.html#a39559ed0c6db8d904ad395353e5a77a2",
"display__dropseg_8c_source.html",
"display__prog_8h.html#a44c7c619ff491ba8fbecbd822a5dc708aa6073ec37cc42e68d814d632822dc0cb",
"drone__core_8c.html#a3df53d7c43be046eba4607f502c9b3a6",
"drop__core_8c.html#a2d725635753d2667ccbecf2a7fffff8a",
"drop__core_8h.html#aa9e478b3b216dd0f7ab67c6e5e7d752f",
"fm__graph_8c.html#a1caa2f002d7bbf2e6c6f0f8c7b417ba8",
"fx__bus_8h.html#a10cf104794ce3351a088989408ae8fd5",
"graph__popup_8h.html#a4702bb9693b58746da040634f4e340b0",
"interp__partials_8h.html#a4b8c4d6c7a2b47e1c72c0f26e5e2374b",
"md_CONTROLS.html#autotoc_md83",
"midi__mappings_8c.html#a55fad89b2b8e1e1d2d5382d26fb1abc4",
"note__output_8c.html#a92dae405570915bd059a334cdad62b0f",
"patches_8c.html#ae2b196e1d866764f0bdbfa61a7f75744",
"project__fs_8c.html#afa46291d7a1dbec741063c113b4223b3",
"project__tlv_8c.html#a106382b314fbd630b0c348a823dd94c9",
"sample__rec_8c.html#aec340eaf710021acf296863d0f8d4b69",
"seq__core__engine_8c.html#a4498a33d2e174eb490be1df810aaa237",
"seq__core__internal_8h.html#ad4c17c4ada9474028f7d0ce76b483b78",
"seq__core__synth_8c.html#a2db9f2ef28cfc2ec7210493f2546e660",
"seq__model_8h.html#a6b804e12b4be538dc2e15a3475728bff",
"sequencer__core_8h.html#a306d2172f5d327a249cfd3bba108bf7a",
"struct__zdump__stream.html#a6b15702bd4f8462faa2e848d668d9577",
"structbus__dyn__params__t.html#a4074fa9ed3f3a23c1f7aa0d94e5277d4",
"structdrop__jackpot__hit__t.html#a8acab915688f6c382dab8f3850cfffe7",
"structfx__lowcut__state__t.html#a1eaae92cc6f7ca8f96c6f23bf500b3de",
"structmidi__cmd__yield__state.html#ab3d1192212f37d6adf944a250af9bf3d",
"structquantizer__state__t.html",
"structstepedit__view__t.html#a98b3b5de6c37d58323d8639bfed6cd04",
"structwt__frame__spec__t.html#a7adb5d34fab3b73c1a013cb67e06cd22",
"synth__ui__hint_8c_source.html",
"synth__ui__task_8c.html#a27da3fc579ca90250660493d59a5fc1a",
"ui__duck__graph_8c.html#acc10ac9451ea584a0316286dcc526655",
"ui__editors_8c.html#ad8f363ff933d96d82155e9da1177f33b",
"ui__screen__drone_8c.html#ae76458a4adeed69768a7da53dcf8581fa74867279ff7916e996837723388ce87d",
"ui__screen__fxmenu_8c.html#a778a83cfa1b80e045647c3b9e406bb1aaf8449034cc73ab8faee09f4a5d5457b2",
"ui__screen__mixer_8c.html",
"ui__view__resolve_8c.html#a83ebb9241c5af692e8b939c2fd3be088",
"voice__config_8c.html#ae55e2f12b57b0cb8bc82c58724e04b99",
"wt__synth_8h.html#ade1422d81e7598b0fa190f62ffedcd15"
];

var SYNCONMSG = 'click to disable panel synchronisation';
var SYNCOFFMSG = 'click to enable panel synchronisation';
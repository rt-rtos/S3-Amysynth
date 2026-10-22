# synth_core Component

The application brain of S3-Amysynth: the multi-layer step sequencer engine,
every UI screen, the scale/chord quantizer, and the standalone instruments
(arpeggiator, ball drop, stutter and normal drones, live-play voice, FM,
additive and custom wavetable voices, resampler, loop bounce). Everything here talks to
AMY exclusively through its queued event API and hands flat view structs to
the `display` component for rendering.

## Layout

**Top level**

| File | Role |
| --- | --- |
| `amy_helpers.c` | AMY ingress seam: shared event scratch and the ingest pump (contract in `amy_helpers.h`) |
| `amy_fx.c` | per-bus FX caches and post-patch-load reassert (`synth_ui_fx_reassert`) |
| `fx_bus.c` | synth-group -> AMY bus routing table (the Split toggles) |
| `quantizer.c` | scale tables and chord math (shared by grid, arp, progression, drone) |
| `include/chord_types.h` | chord type enum, the pickers' display order and steppers (`chord_type_next_real()` skips OFF), and the type/root name lookup tables (header-only; the engine, the drones and the Prog screen include it) |
| `prog_gen.c` | chord-progression generator: style, key, scale and seed to a list of diatonic chords |
| `arp_core.c` | arpeggiator engine — see [ARP-ARCHITECTURE.md](ARP-ARCHITECTURE.md) |
| `drop_core.c` | ball drop engine: an arp-shaped engine whose pattern comes from a ball game (`drop_core.h`) |
| `live_play.c` | live-play voice played from BLE MIDI (`CONFIG_SYNTH_WIRELESS`) |
| `note_div.c` | tempo-synced note divisions behind every rate picker |
| `voice_config.c` | shared voice-config layer: the WAVE voice skeleton and its unison layout, the LFO source pair and its mod-slot wiring (`voice_lfo_wire()`), the canonical LFO depth constants; without `CONFIG_SEQ_LFO_SHARED`, the native-LFO topology |
| `lfo_bank.c` | shared LFO synths: one refcounted AMY synth per distinct LFO source, slots `LFO_SYNTH_BASE` upward (`lfo_bank.h`) |
| `lfo_targets.c` | per patch family, which oscs each LFO target reaches on a shared LFO synth |
| `synth_level.c` | the one writer of each app synth's `synth_level`: LFO cap, mixer, software-LFO AMP and transport factors (`synth_level.h`) |
| `mixer.c` | a fader and a soft mute per sound source (`mixer.h`) |
| `transport_stop.c` | transport stop modes: ring, cut, cut on the quarter, fade (`transport_stop.h`) |
| `filter_scope.c` | live modulated-cutoff tap for the filter editor |

Conventions that span several of these modules (native vs software LFO, voice
blocks and deferred authority, editor preview/cancel) are written up once in
[ENGINE-SEMANTICS.md](ENGINE-SEMANTICS.md).

**`sequencer_core/`** — the engine, split by concern: `seq_model.h` (data
model), `seq_core_state.c` (layer lifecycle), `seq_core_engine.c` (tag
scheduling, transport, mute/solo), `seq_core_trig.c` (per-step
probability/ratchet/conditional trigs), `seq_core_synth.c` (patch loading,
drum Synth/PCM engines), `seq_core_env.c` / `seq_core_filter.c` / `seq_core_lfo.c` /
`seq_core_dist.c` (envelope/filter/LFO/distortion commits),
`seq_core_editors.c` (EG-depth routing pushers, head masks, voice-block source
selector and peer fan-out), `seq_core_tempo.c` (BPM),
`seq_core_progression.c` (chord progression), `seq_chords.c` (chord presets),
`seq_trig_pump.c` (decorated-step trig jobs on the ingest pump),
`seq_core_snapshot.c` (whole-layer export/import for projects),
`seq_core_dump.c` (DEV menu state dump), plus `seq_core_config.h` (limits, tag
layout) and `seq_core_internal.h` (engine-private shared state).

**`synth_ui/`** - the UI task (`synth_ui_task.c`: 10 ms slices, 50 ms frame)
and its state (`synth_ui_state.c`), the per-screen
handlers (`ui_screen_menu.c`, `ui_screen_arp.c`, `ui_screen_drone.c`,
`ui_screen_drone_std.c`, `ui_screen_prog.c`, `ui_screen_proggen.c`,
`ui_screen_chords.c`, `ui_screen_layermenu.c`, `ui_screen_layer_sub.c`,
`ui_screen_stepedit.c`, `ui_screen_drop.c`,
`ui_screen_dropseg.c`, `ui_screen_fxmenu.c`, `ui_screen_bounce.c`, `ui_screen_projects.c`,
`ui_screen_wireless.c`, `ui_screen_fm.c`, `ui_screen_wt.c`, `ui_screen_mixer.c`,
`ui_screen_settings.c`, `ui_screen_dev.c`), the modal
editors (`ui_editors.c`: ADSR, filter, LFO, DIST), the screen/overlay
precedence resolver (`ui_view_resolve.c`), patch cycling
(`ui_patch_cycle.c`), and the bottom hint strip (`synth_ui_hint.c`). Controls:
[CONTROLS.md](../../CONTROLS.md).

**`custompatches/`** — instruments and presets built on AMY's event API:
`drone_core.c` and `drone_std_core.c` with their shared `drone_common.c` (see
[DRONE.md](custompatches/DRONE.md)), `bass_presets.c`
(multi-osc bass patches with EG1-driven filter sweeps), `fm_presets.c` /
`fm_voice.c` / `fm_graph.c` (6-op FM presets + the live-editable FM voice, gated by
`CONFIG_SYNTH_CUSTOM_FM`), `additive_presets.c` / `additive_voice.c`
(additive presets and the live-editable additive voice), `wavetable_bank.c`
(wavetables served to AMY as memory presets), `wt_builder.c` / `wt_synth.c`
(the custom wavetable builder and its synthesis),
`drum_cache.c` (PSRAM windows over the drum sample partition),
`sample_rec.c` (the 1.5 s output resampler), `clip_bounce.c` /
`clip_player.c` (loop bounce capture and the clip slots).

**`project/`** - the project snapshot serializer and loader
(`project_snapshot.c`) and the built-in templates (`project_templates.c`).

## Highlights

- **Per-row synths everywhere.** Every track of every layer (drum and
  melodic) owns its own AMY synth slot: drums 6-10, melodic layers in blocks
  of 5 from `SEQ_MEL_SYNTH_BASE` (map in `synth_slots.h`). AMY routes note-on by
  `(synth, pitch)`, so shared slots would collapse same-pitch notes into one
  voice.
- **Non-blocking UI.** A dedicated FreeRTOS task (`seq_ui`, 10 ms slices, a
  50 ms frame on every fifth) services the arp/drop/drone/progression/LFO
  engines, resolves the active view, and draws.
  Renderers are fill-only; the task issues one differential flush per redraw
  (`display_flush()`), and only when a view signature changed.
- **AMY owns all musical timing.** Steps are repeating AMY sequencer events;
  decorated steps (probability / ratchet / conditional trigs) are evaluated
  per loop pass in `seq_core_trig.c`. No FreeRTOS timer fires audio.
- **One shared voice-parameter block.** `voice_params_t` (EG0 + EG1
  envelopes, filter, LFO, LFO2, distortion, amp trim, with authored flags for
  each group) is embedded per melodic row and once per layer (`vp_layer`), by
  the arp, both drones, each ball drop voice and the live voice; rules in
  [ENGINE-SEMANTICS.md](ENGINE-SEMANTICS.md#voice-blocks-and-deferred-authority).

## Initialization

`synth_ui_init(u8g2)` is the single entry point (called from `app_main` after
`amy_start()` and `usb_audio_init()`). It initializes the FX caches, helpers,
synth levels, mixer, engine, arp, ball drop, both drones, sampler and clip
slots, creates the boot drum + melodic layers, starts playback, and spawns the
UI task. Input arrives via
`synth_ui_handle_encoder(delta)` and the gesture dispatcher in `main/input_dispatch.c`.

## Melodic Envelope System

Melodic layers shape note onset/tail via an AMY EG0 envelope, with a second
envelope (EG1) available for modulation targets such as filter cutoff. The
system is layered: a compile-time **seed**, an optional **startup push**, and
a live **runtime editor**. These cooperate - they are not competing
implementations.

> **Synth model:** each **row** (track) owns its **own** AMY synth slot
> (`synth_id[track]`), so identical pitches on different rows allocate
> independent voices and each row has fully independent live envelopes,
> filter, and LFO. See *Per-row synths* above.

### Data flow

```
Kconfig defaults ──seed──> layer->vp[track].env ──push──> AMY synth (EG0)
                              ▲                            ▲
                              │                            │
                ADSR editor commit ────────────────────────
```

1. **Seed (compile-time).** On layer creation (`sequencer_core_add_layer`),
   every melodic row's `vp[track]` is initialised via
   `voice_params_init_defaults()`, with the EG0 values coming from
   `CONFIG_SEQ_MELODIC_ENV_*`. These are only the *initial* values of the
   per-row store.
2. **Push to AMY.** `sequencer_configure_melodic_envelope_track()` builds an
   AMY event (`bp_is_set[0]`, `eg_type[0]`, breakpoint times/values) and sends
   it, gated by `CONFIG_SEQ_MELODIC_ENVELOPE_ENABLED`. Only **authored** rows
   are pushed (see *Deferred authority*) - unauthored rows let the patch's own
   envelope play. Raw waves and wavetables have no envelope of their own, so
   their rows are always pushed.
3. **Runtime edit.** The ADSR editor commits through
   `sequencer_core_set_melodic_envelope()`, which overwrites the same
   `vp[track].env` struct, marks the row **authored**, and immediately
   re-pushes to AMY. The EG1 breakpoint set follows the same path via its own
   store (`vp[track].env1`), switched in the editor with a MY_BUTTON_3
   tap (EG0, EG1, Filter, LFO1, LFO2 while open, DIST).

### Deferred authority over patches

A patch preset carries its own envelope, so a row's stored envelope is pushed
over a freshly loaded patch only once the user has committed it in the editor
(`env_authored`; the filter, LFO, EG1 and distortion have their own flags).
Full rules: [ENGINE-SEMANTICS.md](ENGINE-SEMANTICS.md#voice-blocks-and-deferred-authority).

```mermaid
flowchart TD
    A["layer created"] --> B["env seeded from Kconfig; authored=false"]
    C["patch change"] --> D["configure_synth: push patch"]
    D --> E{"row authored?"}
    E -->|no| F["patch envelope wins (no env push)"]
    E -->|yes| G["re-push row env over patch"]
    H["user opens ADSR editor + commits"] --> I["set_melodic_envelope: authored=true; push env"]
```

### Kconfig options

| Config | Default | Meaning |
| --- | --- | --- |
| `SEQ_MELODIC_ENVELOPE_ENABLED` | `y` | Master gate for pushing any EG0 envelope to AMY. **If `n`, ADSR editor edits update the stored struct but never reach AMY** (the push is compiled out), so the editor appears broken. Keep `y` whenever the editor is used. |
| `SEQ_MELODIC_ENV_EG0_TYPE` | `0` | `0`=Normal (musical), `1`=Linear, `2`=DX7, `3`=True exp. Type `2` is for DX7 level tables and sounds wrong on a plain A/D/S/R breakpoint set. |
| `SEQ_MELODIC_ENV_ATTACK_MS` | `4` | Seed attack. Overwritten by editor commits. |
| `SEQ_MELODIC_ENV_DECAY_MS` | `100` | Seed decay, about one default gate at the default tempo so the decay finishes before note-off. With `SEQ_ADSR_EXPLICIT_DECAY=n` the editor **auto-derives** decay from attack + sustain (see *Locked sustain X*) and a commit overwrites the seed. |
| `SEQ_MELODIC_ENV_SUSTAIN_PCT` | `60` | Seed sustain level (%). |
| `SEQ_MELODIC_ENV_RELEASE_MS` | `200` | Seed release. |
| `SEQ_ENV_DEBUG_DUMP` | `n` | Logs the exact breakpoint event sent to the row's synth on commit. Off for normal builds. |

The seed values are *not* stale once the editor exists - the editor writes the
exact same struct. Change them only if you want a different starting shape.

### ADSR editor (`synth_ui/ui_editors.c`)

- `synth_ui_adsr_open_envelope()` seeds the 3-point editor (A/D/R, plus
  origin) from the bound target's stored envelope via `adsr_seed_from_env()`.
- `adsr_commit_to_env()` reads the points back, converts X→ms under the active
  range mapping, and commits to whichever instrument opened the editor. Edits
  reach AMY immediately on commit.
- **SHORT/LONG time range:** the X axis is linear in SHORT (2 s) and log-squashed
  in LONG (15 s). `adsr_ms_to_x()`/`adsr_x_to_ms()` are inverse mappings used
  on both seed and commit, so round-trips don't drift. The range auto-switches
  with hysteresis based on total envelope length.
- **Sustain point.** With `SEQ_ADSR_EXPLICIT_DECAY` (the default) it is
  draggable on both axes: X sets the decay time, Y the sustain level, and the
  encoder button switches between the two.
- **Locked sustain X (auto-decay, `SEQ_ADSR_EXPLICIT_DECAY=n`).** The sustain point is **Y-only**: the user
  sets its *level*, but its *X* (the decay time) is derived, not draggable. The
  widget enforces this via `graph_popup_set_adsr_lock_sx()`; the host
  recomputes S.x in `adsr_recompute_decay()` after seeding and after every
  encoder edit. The rule (`adsr_decay_ms()`, constants in `ui_editors.c`):

  ```
  decay_ms = clamp(DECAY_BASE_MS + attack_ms*DECAY_ATTACK_K
                   + (1 - sustain)*DECAY_SUSTAIN_SPAN_MS, MIN, MAX)
  ```

  i.e. **lower sustain → longer, more audible decay**, scaling gently with
  attack. `adsr_commit_to_env()` reconstructs `decay = cum_d - cum_a`, which
  equals the derived value, so the committed `seq_env_t.decay_ms` carries the
  auto-decay.

### Voice sizing

Each row synth uses `SEQ_MEL_VOICES` voices (default **1** - a row only
sounds one pitch at a time). Bump to 2 for note-off/note-on overlap headroom
at the step boundary, at 2× oscillator cost. AMY's osc budget is **250**
(the AMY default); with DX7 patches (8 oscs per voice) the worst case is 3
melodic layers (layer 0 is always the drum layer) × 5 rows × 1 voice = 120
oscs plus the drum, arp, drop, drone and live slots and 2 per live shared LFO
synth. A patch-string row is held to
`SEQ_TRACK_OSC_BUDGET` (32) oscs by clamping its voice count.

## Scale Table

| Index | Scale                   | Notes relative to root (e.g., C) | Character                                                        |
| ----- | ----------------------- | -------------------------------- | ---------------------------------------------------------------- |
| 0     | Chromatic               | C C# D D# E F F# G G# A A# B     | All 12 notes available; no scale restriction.                    |
| 1     | Major (Ionian)          | C D E F G A B                    | Bright, happy, conventional Western major scale.                 |
| 2     | Natural Minor (Aeolian) | C D D# F G G# A#                 | Darker, sadder, common minor scale.                              |
| 3     | Dorian                  | C D D# F G A A#                  | Minor feel with a brighter 6th; common in jazz and funk.         |
| 4     | Phrygian                | C C# D# F G G# A#                | Exotic, Spanish/Middle Eastern flavor due to the flat 2nd.       |
| 5     | Lydian                  | C D E F# G A B                   | Dreamy, floating sound because of the raised 4th.                |
| 6     | Mixolydian              | C D E F G A A#                   | Major-like but bluesier due to the flat 7th.                     |
| 7     | Minor Pentatonic        | C D# F G A#                      | Very common in blues, rock, and solos; hard to make wrong notes. |
| 8     | Major Pentatonic        | C D E G A                        | Open, melodic, folk/country sound; also very forgiving.          |

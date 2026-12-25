# Multi-Layer Sequencer Architecture

> Build target: ESP32-S3-N16R8, ESP-IDF 6.1.

---

## Overview

The sequencer is split into cooperating layers:

```
main/   ──button events──▶  synth_ui/  ──state changes──▶  sequencer_core/  ──amy_add_event──▶  AMY engine
                            (FreeRTOS task + screens)         (engine TUs)
                                   │
                             display_*.c  ──u8g2──▶  SSD1306 OLED
```

| Layer | Location | Responsibility |
|---|---|---|
| UI / input | `components/synth_core/synth_ui/` | Encoder + button dispatch, per-screen input handlers, cursor navigation, layer cycling, OLED refresh (UI task: 10 ms slices, 50 ms frame) |
| Audio core | `components/synth_core/sequencer_core/` | Owns all AMY scheduling; edits to grid, note, BPM immediately call `amy_add_event()` |
| Display | `components/display/screens/display_seq.c` (and siblings) | Pure render functions; read flat view structs and drive U8g2 |
| Types / state | `sequencer_core/seq_model.h` | Shared data structures (`seq_layer_t` and friends) |

The engine side is split by concern rather than living in one file:

| File | Role |
|---|---|
| `seq_model.h` | data model (`seq_layer_t`, per-step decoration fields, LFO/filter/env types) |
| `seq_core_config.h` | compile-time limits, Kconfig fallbacks, synth-slot and tag layout |
| `seq_core_internal.h` | engine-private state and helpers shared by the TUs |
| `seq_core_state.c` | layer table and lifecycle |
| `seq_core_engine.c` | tag scheduling, transport, bar baseline and loop positions, freeze horizon, mute/solo gating |
| `seq_core_trig.c` | per-step probability / ratchet / conditional-trig evaluation |
| `seq_trig_pump.c` | decorated-step trig jobs, drained as the ingest pump's urgent source |
| `seq_chords.c` | chord preset table |
| `seq_core_snapshot.c` | whole-layer export / import for project save and load |
| `seq_core_dump.c` | DEV menu console dump of every layer's state |
| `seq_core_synth.c` | patch loading, drum Synth/PCM engine switch |
| `seq_core_editors.c` | EG-depth routing pushers, head masks, voice-block source selector and peer fan-out |
| `seq_core_env.c` | envelope (EG0 / EG1) and amplitude-trim commits and previews |
| `seq_core_filter.c` | filter commits and previews, generic filter push |
| `seq_core_dist.c` | distortion commits and previews |
| `seq_core_lfo.c` | LFO / LFO2 commits and previews, the rows' shared-LFO bank references, software LFO service, editor preview slot |
| `seq_core_tempo.c` | BPM |
| `seq_core_progression.c` | chord progression |

---

## Data Model

### `seq_layer_t`  (`sequencer_core/seq_model.h`)

One instance per active sequencer layer. Holds everything about a single
pattern. Abridged to its current field groups:

```c
typedef struct {
    seq_layer_type_t type;                        // SEQ_LAYER_DRUM | SEQ_LAYER_MELODIC
    uint8_t  num_steps;                           // 16 or 32
    uint8_t  num_tracks;                          // live rows, SEQ_TRACKS_DEFAULT..SEQ_MAX_TRACKS (4 or 5)
    bool     grid[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];     // step on/off
    uint8_t  step_note[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];// per-step MIDI pitch
    int8_t   step_pitch_ofs[SEQ_MAX_TRACKS][SEQ_MAX_STEPS]; // +-24 st from step_note,
                                                  // 0 = neutral; applied at emit,
                                                  // survives pitch/bank rewrites
    uint8_t  track_base_note[SEQ_MAX_TRACKS];         // base pitch shown on OLED

    voice_params_t track_vp[SEQ_MAX_TRACKS];          // per-row EG0+EG1 envelopes, filter
                                                  // (key tracking = Layer page Key),
                                                  // LFO, LFO2, distortion (each with a
                                                  // deferred-authority flag) + output
                                                  // trim (Layer page Level)
    voice_params_t layer_vp;                      // the layer's shared block
    uint8_t  vp_source[SEQ_MAX_TRACKS];                  // per row: own block or layer_vp
    uint8_t  loops_per_play[SEQ_MAX_TRACKS];          // first of every N loops (1/2/4/8)
    bool     mute[SEQ_MAX_TRACKS];                    // per-track mute
    bool     solo[SEQ_MAX_TRACKS];                    // per-track solo (overrides mute;
                                                  // silences every other layer too)
    uint8_t  follow[SEQ_MAX_TRACKS];                  // seq_follow_t per row
    bool     chord_mode;                          // progression re-voices this layer
    uint8_t  chord_root;                          // chromatic 0-11
    chord_type_t chord_type;
    uint8_t  swing_pct;                           // odd 16ths delayed by % of a step
    uint16_t gate_pct;                            // Layer page Gate (see Gate widths)
    uint16_t portamento_ms;                       // Layer page Glide
    uint8_t  groove_pct;                          // Layer page Groove

    uint8_t  synth_id[SEQ_MAX_TRACKS];                // one AMY synth slot per row
    uint16_t patch;                               // header timbre: every melodic row's
                                                  // in LAYER scope, else track_patch[0]
    uint8_t  patch_scope;                         // seq_patch_scope_t: LAYER or TRACK
    uint16_t track_patch[SEQ_MAX_TRACKS];             // per-track timbre, authoritative for
                                                  // both layer kinds
    uint16_t track_pcm_preset[SEQ_MAX_TRACKS];        // per-track PCM preset (drum/PCM)
    voice_unison_t track_unison[SEQ_MAX_TRACKS];      // melodic per-row unison
    uint8_t  track_wt_frame[SEQ_MAX_TRACKS];                // wavetable rows: frame position
    uint32_t synth_flags;
    uint8_t  num_voices;
    uint8_t  fm_algo_override;                    // melodic FM patches: live algorithm
                                                  // shadowing the patch's baked one;
                                                  // SEQ_FM_ALGO_FROM_PATCH (0xFF) = follow patch

    // per-step decorations (100/1/NONE = "plain" step, zero extra cost)
    uint8_t  step_prob[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];      // 0..100 %
    uint8_t  step_ratchet[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];   // 1..SEQ_MAX_RATCHET (6) hits
    uint8_t  step_every_n_loops[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];     // loop divisor, 1 = every pass
    uint8_t  step_needs_prev_passed[SEQ_MAX_TRACKS][SEQ_MAX_STEPS];      // 1 = only if prev attempt fired
    // further per-step fields: note transform and its scale-snap bypass,
    // velocity offset, micro-timing nudge, ratchet taper (edited in the Step
    // Trig popup), wavetable frame lock
    uint8_t  step_ratchet_hit[SEQ_MAX_TRACKS][SEQ_MAX_STEPS][SEQ_MAX_RATCHET];
                                                  // explicit hits: column (tick in
                                                  // the step) + pitch -3..+3 each;
                                                  // all zero = even spacing
    ...
} seq_layer_t;
```

Two structural points worth noting:

- **`synth_id` is per row.** Both drum and melodic layers give every track its
  own AMY synth slot, which is what keeps same-pitch notes on different rows
  from collapsing into one voice and lets each drum track carry its own patch.
- **`voice_params_t` is the shared voice-config block.** The same struct is
  embedded by the arp (`s_arp.vp`), the drone (`s_d.vp`), each
  ball drop voice and the live voice, so the editors and the deferred-authority
  rules behave identically across the engines. A melodic layer holds one more,
  `layer_vp`, read by every row whose `vp_source` is LAYER
  (rules: [ENGINE-SEMANTICS.md](components/synth_core/ENGINE-SEMANTICS.md#voice-blocks-and-deferred-authority)).

### UI state

The UI-facing state (`ui_state`, owned by `synth_ui/synth_ui_state.c`) wraps
the layer array with cursor / screen-mode / active-layer bookkeeping and is read
by the pure renderers in `components/display/`. See `display_seq.h`.

### Compile-time limits (`seq_model.h`)

| Define | Value | Meaning |
|---|---|---|
| `SEQ_MAX_TRACKS` | 5 | Tracks per layer (array width) |
| `SEQ_TRACKS_DEFAULT` | 4 | Tracks a new layer starts with |
| `SEQ_STEPS_DEFAULT` | 16 | Default steps for a new layer |
| `SEQ_MAX_STEPS` | 32 | Maximum per layer |
| `SEQ_MAX_LAYERS` | 4 | Maximum simultaneous layers |

```mermaid
classDiagram
    class ui_state {
        seq_layer_t layers[SEQ_MAX_LAYERS]
        uint8_t num_layers
        uint8_t active_layer_idx
        uint8_t current_step
        uint8_t selected_track
        uint8_t selected_step
        bool playing
        ui_mode_t ui_mode
    }
    class seq_layer_t {
        seq_layer_type_t type
        uint8_t num_steps
        uint8_t num_tracks
        bool grid[5][32]
        uint8_t step_note[5][32]
        int8_t step_pitch_ofs[5][32]
        voice_params_t track_vp[5]
        voice_params_t layer_vp
        uint8_t vp_source[5]
        uint8_t loops_per_play[5]
        bool mute[5]
        bool solo[5]
        uint8_t synth_id[5]
        uint8_t patch_scope
        uint16_t track_patch[5]
        uint8_t step_prob[5][32]
        uint8_t step_ratchet[5][32]
        uint8_t step_every_n_loops[5][32]
        uint8_t step_needs_prev_passed[5][32]
        uint8_t step_ratchet_hit[5][32][6]
        uint8_t fm_algo_override
    }
    class voice_params_t {
        seq_env_t eg0
        seq_env_t eg1
        seq_filter_t filter
        seq_lfo_t lfo
        seq_lfo_t lfo2
        seq_dist_t dist
        bool eg0_authored
        bool eg1_authored
        bool filter_authored
        bool lfo_authored
        bool lfo2_authored
        bool dist_authored
        float amp_trim
    }
    ui_state "1" *-- "0..4" seq_layer_t : layers
    seq_layer_t "1" *-- "6" voice_params_t : track_vp per row + layer_vp
```

---

## AMY Scheduling

Plain steps are scheduled as **repeating AMY sequencer events** using
`SEQUENCE_TICK` / `SEQUENCE_PERIOD`. No FreeRTOS timer fires audio - all timing
is owned by the AMY tick engine driven by `amy_update()` in
`amy_usb_render_task`.

**Decorated steps take a different path.** A step whose probability is below
100 %, whose ratchet count exceeds 1 or that has a custom ratchet hit list, or
which carries a conditional trigger does not get a periodic tag at all: `sequencer_core_on_render_tick()`
(`seq_core_trig.c`) evaluates it once per loop iteration and schedules one-shot
events instead, so the probability roll and FILL/PREV conditions are decided
fresh on every pass. The service skips its tick while a transport change or a
layer delete is rewriting the state it reads.

```mermaid
flowchart TD
    Step["step enabled in a layer"] --> Q{"decorated?<br/>prob &lt; 100% / ratchets &gt; 1 / custom hits / cond-trig"}
    Q -->|no| Tag["repeating AMY sequencer event<br/>SEQUENCE_TICK / SEQUENCE_PERIOD<br/>fires autonomously every loop"]
    Q -->|yes| Svc["sequencer_core_on_render_tick()<br/>per 48-PPQ tick, on the render task"]
    Svc --> Roll["probability roll + FILL/PREV check,<br/>fresh every loop pass"]
    Roll --> Shot["one-shot events (+ ratchet sub-hits),<br/>scheduled off the render task<br/>via the amy_ingest pump"]
    Tag --> Fire["AMY tick engine fires -> note deltas"]
    Shot --> Fire
```

The tick engine itself runs once per rendered audio block on the core-1 render
task, slaved to the sample clock - see
[RUNTIME-ARCHITECTURE.md](RUNTIME-ARCHITECTURE.md) for that clock chain.

### Tag layout

`SEQUENCE_TAG` is `uint32_t`. Tags are assigned by layer / track / step
position:

```
ON  tag = layer × (SEQ_MAX_TRACKS × SEQ_MAX_STEPS × 2)
          + track × SEQ_MAX_STEPS
          + step

OFF tag = ON tag + (SEQ_MAX_TRACKS × SEQ_MAX_STEPS)

Preview = SEQ_MAX_LAYERS × (SEQ_MAX_TRACKS × SEQ_MAX_STEPS × 2)
          + layer × SEQ_MAX_TRACKS + track

Preview OFF = Preview + SEQ_MAX_LAYERS × SEQ_MAX_TRACKS
```

With `SEQ_MAX_LAYERS=4`, `SEQ_MAX_TRACKS=5`, `SEQ_MAX_STEPS=32` the full map
(`seq_core_config.h`) is:

| Range | Owner |
|---|---|
| 0-1279 | step ON/OFF events, all 4 layers |
| 1280-1319 | one-shot preview events (an ON/OFF pair per layer per track) |
| 1320-1415 | arpeggiator (`SEQ_ARP_TAG_BASE` .. `SEQ_ARP_TAG_MAX`) |
| 1416-1419 | ball drop loops (`SEQ_DROP_TAG_BASE` .. `SEQ_DROP_TAG_MAX`) |
| 1420-1459 | ratchet one-shots for decorated steps, one pair per track (`SEQ_TRIG_TAG_BASE` ..) |
| 1460-1619 | chord one-shots, one pair per track per extra tone (`SEQ_CHORD_TAG_BASE` .. `SEQ_CHORD_TAG_MAX`) |
| 1620-1779 | chord preview one-shots (`SEQ_CHORD_PREVIEW_TAG_BASE` ..) |
| 1780-1783 | bounce clip start tags (`SEQ_CLIP_TAG_BASE` .. `SEQ_CLIP_TAG_MAX`) |

The chord ranges scale with `SEQ_CHORD_MAX_NOTES` (5), so `main.c` does not
hardcode the ceiling: it sets `amy_cfg.max_sequencer_tags =
SEQ_AMY_SEQUENCE_SLOTS` (= 2893 as shipped: `SEQ_CLIP_TAG_MAX + 2` plus the
events beyond their tags' own slots - the drop's, and the decorated-step
budget `SEQ_TRIG_EVENT_SLOTS` past the ratchet and chord pairs, since every
sub-hit of a fire accumulates on its track's pair), clearing the highest used
tag with one spare slot, `SEQ_SPARE_SLOTS` (AMY's `sequencer_add_wire()`
rejects `tag >= max_sequences` - see ARP-ARCHITECTURE.md). Widening a chord
moves the top tag; deriving it is what keeps the two in step.

That budget covers one fire per track. A second fire, scheduled while the first
still has note-offs pending, takes free slots; with none left, AMY prints
`sequencer full` and drops the event, and a dropped note-off leaves its note
sounding.

### Period derivation

Each layer's bar period is `num_steps × SEQ_TICKS_PER_STEP` (where
`SEQ_TICKS_PER_STEP = AMY_SEQUENCER_PPQ / 4 = 12`).

| `num_steps` | Bar period (ticks) | Typical use |
|---|---|---|
| 16 | 192 | Standard 1-bar pattern |
| 32 | 384 | Extended 2-bar pattern |

When a 16-step layer and a 32-step layer run simultaneously, the 16-step
layer's period (192) divides evenly into the 32-step period (384), so the
shorter pattern **repeats exactly twice** per longer cycle - it never goes
silent.

A per-track **repeat rate** (`loops_per_play[track]`, values 1/2/4/8) stretches
this further: a repeat N row plays its first loop and is silent for N-1 loops
(a 32-step layer's loop is two bars). Plain steps carry the N-loop period in
their periodic entries (`seq_emit_step_leaving_previous_note_off`); decorated steps are gated in
the trig path.

Every periodic source (layer rows, repeat-rate windows, the arp cycle, the
drop loop) counts its loop from the bar baseline, the first bar line after
Play (`sequencer_core_loop_pos()`, `sequencer_core.h`). Between Play and that
bar line the sources play the tail of their loops, or nothing when the
Settings page's Start row is silent (`sequencer_core_set_silent_preroll()`: AMY
holds the periodic entries through the `sequencer_set_periodic_start()` LOCAL
EDIT in `AMY-EDITS.md`, the trig service holds decorated fires).

### Freeze horizon

`sequencer_core_block_events_from(end_tick)` stops everything periodic on `end_tick`
exactly: AMY's repeating entries through the `sequencer_set_periodic_horizon()`
LOCAL EDIT (`AMY-EDITS.md`) and the trig engine's decorated one-shots through
its own check; one-shots already scheduled still fire. The loop bounce arms it
at the end of its recording, which starts on the next boundary of the pattern
period (`sequencer_core_pattern_period_bars()`,
`sequencer_core_next_period_tick()`); the transport stop machine takes it for
its armed stops while the bounce is idle (`s_owns_event_block`,
`transport_stop.c`).

### Gate widths

Both layer types gate from the runtime per-layer `gate_pct` (the Layer page's
Gate row, saved with the project):

| `gate_pct` | Note-hold |
|---|---|
| 10..100 | % of one step |
| 101..`SEQ_GATE_PCT_MAX` (800) | % of one step, held across steps; the Layer page offers 2, 3, 4, 6 and 8 steps |
| `SEQ_GATE_HOLD` | until the row's next trig |

At any value the note-off lands at least one tick before the next active step
on the same row fires (`seq_step_hold_ticks()`). The distance is measured
between fire ticks, so swing and nudge count, and it wraps around the row's
loop. It is taken from the grid: a step whose probability or condition keeps
it silent in a given loop still ends the note before it. A row plays one
pitch and note-offs match by note number, so a note-off landing after the
next note-on would release that next note.

Only the default differs between layer types, and up to 100 % melodic steps
get an off-beat shortening drums don't:

| Layer type | Default | Off-beat steps |
|---|---|---|
| Drum | `SEQ_DRUM_GATE_DEFAULT_PCT` 50 % = 6 ticks | plain gate |
| Melodic | `SEQ_MELODIC_GATE_DEFAULT_PCT` 92 % (67 % with `SEQ_MELODIC_EXPRESSIVE_DEFAULTS` off) | 2 ticks shorter |

SYNTH-mode drums honor note-offs, so the drum gate controls choke vs. ring;
PCM drum rows schedule no note-off and ring to the end of the sample. The
near-legato melodic default lets notes connect instead of stabbing.

---

## AMY Synth Slot Assignment

The map lives in one header, `components/synth_core/include/synth_slots.h`:
static consumers pack the bottom of the slot space, and the melodic layers are
an open-ended arena on top.

| Consumer | Synth slots | Patch | Voices |
|---|---|---|---|
| (sentinel) | **0** - reserved, "no such row" in row lookups | - | - |
| Arp | **1** | `CONFIG_SEQ_ARP_DEFAULT_PATCH` | 4 |
| Drone | **2 / 3** (carrier / sub) | build-your-own or AMY preset | up to 5 (`drone_voice_count_for_patch()`) / 1 |
| Drum layer (layer 0) | **4-8** (one per track) | per-track from the curated drum list (defaults 58/245/221/220) or per-track PCM presets in PCM mode | 1 |
| Live play | **9** | live-play patch | 4 |
| Clip players | **10-11** (`CLIP_SYNTH_BASE`) | bounce clips (runtime PCM) | 1 |
| Ball drop | **12 / 13** (`DROP_SYNTH` impact / `DROP_SUB_SYNTH` jackpot) | `CONFIG_SEQ_DROP_DEFAULT_PATCH` / `CONFIG_SEQ_DROP_SUB_DEFAULT_PATCH` | 6 (DEV menu, up to 8) / 2 |
| Melodic layers | **14..`SEQ_LAST_SYNTH`**, contiguous blocks of 5 from `SEQ_MEL_SYNTH_BASE` (14) | `CONFIG_SEQ_MELODIC_PATCH` at creation; one patch for every row in LAYER scope, one per row in TRACK scope (`seq_patch_scope_t`) | `CONFIG_SEQ_MEL_VOICES` per row (default 1) |
| Shared LFO synths | **68..99** at the defaults (`LFO_SYNTH_BASE`, `LFO_SYNTH_COUNT` wide; none without `CONFIG_SEQ_LFO_SHARED`) | one per distinct LFO source, refcounted by the LFO bank (`lfo_bank.h`); no consumer's slot | 1 |

`main.c` sets `amy_cfg.max_synths` to `AMY_SYNTH_COUNT`: the app slot map,
`SYNTH_SLOT_COUNT` (68 with the default `CONFIG_SEQ_MEL_SLOT_COUNT` of 52),
plus the `LFO_SYNTH_COUNT` shared LFO synths above it. The melodic ceiling is
`SYNTH_SLOT_COUNT - 1`: no app slot sits above the melodic range, so growing
melodic capacity is a single-constant change (`CONFIG_SEQ_MEL_SLOT_COUNT`; the
real limit is AMY's 250-osc pool). A melodic layer added past the ceiling
reuses the last block of 5.

The drum layer is a **per-track patch layer**: each of its 4 or 5 tracks owns a
dedicated synth slot in the fixed block 4-8 and loads its own patch (row 5 is
the AUX row). In
**Synth** mode that patch comes from a curated DX7/Juno drum list
(`seq_core_synth.c`); in **PCM** mode each track plays an AMY PCM preset
(808-style kick/snare/hat/clap by default). Note-offs are honored (flags = 0)
so each patch's own release shapes the tail; the drum gate (above) controls
choke vs. ring.

Default melodic base notes: **C4 / E4 / G4 / B4** (Cmaj7 voicing), D5 on a
fifth row. Default
drum pitches: **39 / 45 / 53 / 82** (role-tuned per track). Both editable via
hold MY_BUTTON_2 + encoder. Drum **patch** selection is the patch-hold gesture
(MY_BUTTON_1 + encoder), cycling the selected drum track through the curated
list.

---

## Public API

`sequencer_core.h` is the engine's public surface. Representative slices (the
header is the source of truth - it has grown well beyond this list):

```c
/* Lifecycle / transport */
void sequencer_core_init(void);
void sequencer_core_set_playing(bool playing);
void sequencer_core_set_bpm(uint16_t bpm);
uint8_t sequencer_core_get_current_step(uint8_t layer_idx);

/* Layer management */
uint8_t          sequencer_core_add_layer(seq_layer_type_t type, uint8_t num_steps);
uint8_t          sequencer_core_get_num_layers(void);
seq_layer_type_t sequencer_core_get_layer_type(uint8_t layer_idx);

/* Per-layer step / note control */
void    sequencer_core_set_step(uint8_t layer_idx, uint8_t track,
                                uint8_t step, bool state);
void    sequencer_core_set_track_midi_note(uint8_t layer_idx, uint8_t track,
                                           uint8_t midi_note);

/* Per-track performance state */
void sequencer_core_set_track_mute(uint8_t layer_idx, uint8_t track, bool mute);
void sequencer_core_set_track_solo(uint8_t layer_idx, uint8_t track, bool solo);
void sequencer_core_set_track_loops_per_play(uint8_t layer_idx, uint8_t track,
                                          seq_loops_per_play_t rate);

/* Per-step decorations */
void sequencer_core_set_step_prob(uint8_t layer_idx, uint8_t track,
                                  uint8_t step, uint8_t prob_pct);
/* ...ratchet, step_every_n_loops, step_needs_prev_passed accessors follow the same shape */
```

Mute/solo gating happens in one place - `seq_track_audible()`
(`seq_core_engine.c`): while anything is soloed (any track of any layer, the
arp or a ball drop voice; `sequencer_core_any_solo()`), only soloed tracks
sound; otherwise un-muted tracks sound. Both the plain emit path and the
decorated-step trig path consult it.

`sequencer_core_set_playing()` is the plain transport start and stop. How Stop
ends the sequenced sources (ring out, cut, cut on the next quarter, fade) is
the transport stop machine's, `transport_stop.h`, which calls it.

---

## Button Mapping

Per-button behavior: [CONTROLS.md](CONTROLS.md). GPIOs: `s_button_gpios[]` in
`components/my_buttons/my_buttons.c`. Buttons are dispatched by
`input_dispatch_button()` in `main/input_dispatch.c`.

Dispatch model: `iot_button` delivers events on the system `esp_timer` task,
where the callback only enqueues them (depth-16 queue in `main.c`; a full queue
drops rather than reorders); `button_handler_task` runs the routing cascade, so
no UI logic executes in timer-callback context. Precedence, first match wins:

```mermaid
flowchart TD
    EV["button event (button_task)"] --> P0{"SHOULDER or SHIFT?"}
    P0 -->|yes| A0["per-view step/polarity action,<br/>or arm the SHIFT modifier"]
    P0 -->|no| P1{"SHIFT chord (0/1/2/3)?"}
    P1 -->|yes| A1["solo, editor open/close, Step Trig,<br/>voice-block flip, release to patch,<br/>Layer page - press latched"]
    P1 -->|no| P2{"editor- or screen-specific<br/>override for this button?"}
    P2 -->|yes| A2["per-editor / per-screen action<br/>(isolation guards keep play/pause live)"]
    P2 -->|no| P3["route by synth_ui_active_view()"]
    P3 --> A3["overlay or mode screen handler,<br/>else sequencer default"]
```

The same `synth_ui_active_view()` resolver routes the encoder, so button and
encoder input always agree with the draw code about which screen is active.

---

## OLED Display Layout

```
[0,0]──────────────────────────────[127,0]
BPM 108   L1 DRM        ▶         y=8
──────────────────────────────────  y=10
LOW  □■□□ □■□□ □■□□ □■□□           y=20
MID  □□□□ □■□□ □□□□ □■□□           y=30
TOP  □□□□ □□□□ □□□□ □□□□           y=40
PERC □□□□ □□□□ □□□□ □□□□           y=50
──────────────────────────────────  y=57
[hint strip: current button roles]  y=57..63
```

- Header: `BPM NNN` | `LN TYP` (layer number from 1 + DRM/MEL) | on a melodic layer its patch number (in TRACK scope the cursor row's) | ▶/▮▮ 
- Track labels: a static role label on the drum layer (LOW, MID, TOP, PERC, AUX), the note name on a melodic layer, e.g. "C4", "C#4", or "CHn" for a chord preset
- Label inverts (white-on-black) while MY_BUTTON_2 is held for the selected track
- Step cells: 5×5 px filled = active, outline = inactive, at a 6 px pitch; a 32-step layer shows all 32 steps at a 3 px pitch, inactive cells as a dash, so there is no paging. Five rows close up to an 8 px pitch from y=16
- Beat separators: vertical lines every 4 steps
- Playhead: XOR column over current step
- Cursor: rounded rectangle around selected cell
- Banners over the grid: the patch name while MY_BUTTON_1 (patch select) is held (with `CONFIG_SEQ_PATCH_SHOW_NAMES`), and a timed ALGO / SOLO banner
- Hint strip: bottom 7 rows, composited by the UI task after the screen fill

All renderers are **fill-only**; `synth_ui_task` issues one flush per redraw
after compositing the hint strip, and only when a view signature changed. The
flush is differential (`display_flush()`, `display_flush.h`): it sends only the
tiles that changed since the last one, since the blocking ~20 ms full-frame
I2C transfer is the scarce resource.

---

## FreeRTOS Task Summary

Configured at creation (stack = words passed to `xTaskCreatePinnedToCore`):

| Task | Priority | Core | Stack | Rate |
|---|---:|---:|---:|---|
| `amy_render` | 22 | 1 | 8192 | Deadline-driven (one 256-sample block per GPTimer wake, 5333 µs) |
| `seq_ui` | 5 | 0 | 8192 | 10 ms slices (`vTaskDelayUntil`), every fifth one the 50 ms frame; sized for AMY patch-string parses during deferred layer adds |
| `button_task` | 5 | 0 | 8192 | Blocks on the button event queue |
| `amy_ingest` | 5 | 0 | 8192 | AMY event pump (`amy_helpers.c`): drains queued `amy_event`s off the render path, urgent decorated-step trig jobs (`seq_trig_pump.c`) first |
| `encoder_task` | 5 | 0 | 8192 | 50 Hz poll |
| `status_led` | 2 | 0 | 3072 | 10 Hz tick (blink animation); one core-load sample per second |
| TinyUSB / UAC tasks | (component) | 0 | - | USB service, pinned to core 0 via sdkconfig |
| `esp_timer` | 22 | 0 | - | System timer callbacks (button events originate here, then queue out); the sequencer tick does not run here - it advances per block on the core-1 render task |

The `seq_ui` task owns one call path per frame: service the arp / drop /
drone / progression / LFO (stepper and bank) / bounce / mixer / FX engines and
the deferred requests (layer add and delete, project load, save and import),
resolve the active view, build its flat view struct, draw, composite the hint
strip, and flush once. The four slices between frames redraw only when the
playhead step moved; the transport stop machine (`transport_stop_service()`)
steps on every slice. No AMY state is touched outside the queued event API.

---

## Initialization Sequence

```
app_main
  ├── i2c_u8g2_init()
  ├── amy_start()              ← multicore=0, multithread=0, AMY_AUDIO_IS_NONE,
  │                              max_synths=AMY_SYNTH_COUNT (100),
  │                              max_sequencer_tags=SEQ_AMY_SEQUENCE_SLOTS (2893)
  ├── usb_audio_init()
  ├── synth_ui_init(u8g2)
  │     ├── amy_fx_init() / amy_helpers_init() / synth_level_init() / mixer_init()
  │     ├── sequencer_core_init()
  │     ├── arp_core_init() / drop_core_init() / drone_core_init()
  │     ├── sample_rec_init() / clip_player_init() / clip_bounce_init()
  │     ├── add drum layer        → synth slots 4..8, seeded groove
  │     ├── sequencer_core_set_playing(true)
  │     ├── add melodic layer     → synth slots 14..18
  │     └── xTaskCreate(seq_ui task)
  ├── xTaskCreatePinnedToCore(amy_usb_render_task, core 1)
  ├── button queue + button_handler_task
  ├── my_buttons_init() + register_cb()
  └── deferred_startup_task (deferred 1 s; starts the status LED)
```

The same order expressed as a sequence diagram:

```mermaid
sequenceDiagram
    participant app_main
    participant OLED as i2c_u8g2_init
    participant AMY as amy_start
    participant USB as usb_audio_init
    participant UI as synth_ui_init
    participant Core as sequencer_core
    participant SeqTask as seq_ui task
    participant Render as amy_usb_render_task (Core 1)
    participant Btn as button path
    participant Enc as deferred_startup_task

    app_main->>OLED: i2c_u8g2_init()
    app_main->>AMY: amy_start() [multicore=0, multithread=0, AMY_AUDIO_IS_NONE]
    app_main->>USB: usb_audio_init()
    app_main->>UI: synth_ui_init()
    UI->>Core: FX / helpers / level / mixer init, sequencer_core_init()
    UI->>Core: arp / drop / drone / sampler / clip init
    UI->>Core: add drum layer (slots 4..8, seeded groove)
    UI->>Core: sequencer_core_set_playing(true)
    UI->>Core: add melodic layer (slots 14..18)
    UI->>SeqTask: create seq_ui task
    app_main->>Render: xTaskCreatePinnedToCore(amy_usb_render_task, core 1)
    app_main->>Btn: button queue + button_handler_task + my_buttons_init()
    app_main->>Enc: deferred_startup_task (deferred 1 s, starts the status LED)
```

---

## Future Development Considerations

### More than 4 layers

Increase `SEQ_MAX_LAYERS` in `seq_model.h`. The tag formula scales automatically,
and so does `amy_cfg.max_sequencer_tags` (`SEQ_AMY_SEQUENCE_SLOTS` derives
from the whole tag map). Memory impact per layer is dominated by the per-step
decoration arrays; the OLED shows one layer at a time, so display code is
unaffected. Melodic slot pressure: each layer consumes a block of 5 slots
between 14 and 65, so the practical ceiling is ~10 melodic layers before the
slot map, not memory, is the limit.

### Whole-layer mute / play-stop per layer

Per-track mute and solo (solo silences every other layer too) are implemented
and editable from the menu's Layer page; the Mixer page adds a fader and a
soft mute per layer (`mixer.h`). Per-layer transport independent of the
global `sequencer_core_set_playing(bool)` remains open.

### Saving patterns

Projects (patterns, voice parameters, arp, ball drop, drone, progression,
chord presets, bounce clip settings, mixer, custom wavetable and FM voices,
FX, tempo, transport stop mode) are saved to LittleFS slots as a TLV snapshot;
see the project-store section of [README.md](README.md#project-storage).
A load or save from the Projects page, a built-in template load and a file
import are queued as requests and run on the UI task's next frame
(`synth_ui_projects_request_template()` and
`synth_ui_projects_request_import()`, `synth_ui.h`).

### AMY `write_samples_fn` / future upstream UAC support

The current audio path is `AMY_AUDIO_IS_NONE` with `amy_usb_render_task`
manually calling `amy_update()` → `usb_audio_write_from_render_task()`. If AMY upstream
adds a proper ESP UAC path, migration would involve setting
`amy_cfg.audio = AMY_AUDIO_IS_USB_GADGET` and pointing
`amy_cfg.write_samples_fn` to a thin wrapper, eliminating
`amy_usb_render_task`. The sequencer core is unaffected by this change.

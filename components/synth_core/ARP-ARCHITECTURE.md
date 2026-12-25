# Standalone Arpeggiator Architecture

> Build target: ESP32-S3-WROOM-1 (N16R8), ESP-IDF 6.1.
> Companion to `SEQUENCER-ARCHITECTURE.md`. Read that first — the arp reuses the
> sequencer's AMY event plumbing, mutex, and OLED task.

---

## Overview

The arpeggiator is a **second top-level screen** that runs **in parallel with**
the step sequencer, not inside it. It owns its own note inputs, its own
scale/root quantizer (used when its quant mode is OWN; GLOBAL snaps to the
global quantizer, CHORD to the playing progression chord), its own dedicated
AMY synth slot, and its own block of AMY sequencer tags. It locks to the same
global tempo as the sequencer by scheduling **repeating AMY SEQUENCE events**,
exactly like the sequencer's steps, and like them is slaved to the transport:
nothing is scheduled while it is stopped.

## Architecture

```mermaid
flowchart TD
    BTN["Buttons (queued to button_task)"] --> RT["Input router by active view"]
    ENC["Encoder task"] --> RT
    RT -->|menu open| MENU["menu overlay handlers"]
    RT -->|editor open| GRAPH["ADSR / filter / LFO editors"]
    RT -->|ui_mode ARP| ARPUI["arp ui handlers"]
    RT -->|ui_mode SEQUENCER| SEQUI["sequencer handlers"]
    MENU -->|set scale root enabled| QUANT["sequencer_core quantizer"]
    MENU -->|set ui_mode and arp on| STATE["ui_state ui_mode and arp"]
    ARPUI --> ARP["arp_core 8 chromatic slots"]
    ARP -->|sort then snap at playback| EMIT["repeating AMY SEQUENCE events"]
    EMIT --> AMY["AMY synth slot for arp"]
    SEQUI --> SEQCORE["sequencer_core emit_step"]
    SEQCORE --> AMY
    STATE --> RENDER["synth_ui_task 20Hz"]
    RENDER -->|menu| DRAWM["draw menu"]
    RENDER -->|arp| DRAWA["display_arp_draw_frame"]
    RENDER -->|seq| DRAWS["display_seq_draw_frame"]
```

```
encoder / buttons ─▶ synth_ui/ ─▶ arp_core.c ─▶ sequencer_core/ ─▶ AMY engine
   (main.c)          (arp screen +     (arp model +   (shared event
                      dirty/service)    scheduling)     buffer + mutex)
                           │
                     display_arp.c ─u8g2─▶ SSD1306 OLED
```

| Layer | File | Responsibility |
|---|---|---|
| Arp model | `components/synth_core/arp_core.c` | Owns arp state (enabled, mute, solo mute, dir, octaves, rate, gate, scale, root, quant mode, patch, glide, unison, repeat rate, 8 note slots + the shared voice params). Computes the note sequence and (re)emits it. |
| Voice layer | `components/synth_core/voice_config.c` | Shared with the melodic rows and drone: builds raw-wave voices and wires the LFO (a shared LFO synth under `CONFIG_SEQ_LFO_SHARED`, else the native AMY carrier). |
| AMY bridge | `components/synth_core/sequencer_core/` | `sequencer_core_arp_*` helpers: configure the arp synth, emit/clear arp tags through the shared event buffer + mutex. Owns the arp tag window. |
| UI / input | `components/synth_core/synth_ui/ui_screen_arp.c` | Arp screen cursor/edit state, builds the flat `arp_view_t`, dispatches encoder/button to `arp_*` setters, coalesces refreshes (`arp_core_service`). |
| Display | `components/display/screens/display_arp.c` | Pure render of `arp_view_t` → U8g2. No arp logic. |
| View type | `components/display/screens/display_arp.h` | `arp_view_t` flat struct + cursor index defines. |

**Design rule:** the arp is independent of the sequencer's layers. It never
reads or writes the layer array. The only things it shares are the global
tempo, the single AMY event buffer/mutex, the solo set (`arp_set_solo_muted()`),
and, by quant mode, the global quantizer or the playing progression chord
(`arp_set_quant_mode()`, `arp_core.h`). A change of the global quantizer marks
the arp dirty unless its quant mode is OWN
(`quantizer_changed_refresh_followers()`, `seq_core_tempo.c`); a change of the
applied progression chord always does (`prog_notify_chord_followers()`,
`seq_core_progression.c`).

### Emit path

From rate/tick input through `arp_reschedule` to the AMY synth slot:

```mermaid
flowchart TD
    RATE["note_div_t rate\n(note_div.h: straight, triplet, dotted)"] --> TICKS["rate_ticks = note_div_ticks(rate)\nat AMY_SEQUENCER_PPQ=48"]
    SLOTS["slots[] raw chromatic notes"] --> SORT["arp_cycle_sorted_notes_until_first_gap\nsorted, n <= 8\n(SLOT mode keeps written order)"]
    OCT["octaves"] --> STEPS
    SORT --> STEPS["steps = count x octaves\nperiod = steps x rate_ticks"]
    GATEPCT["gate_pct"] --> GATE["gate = rate_ticks x gate_pct / 100"]
    TICKS --> STEPS
    TICKS --> GATE
    STEPS --> PICK["per step i: note_idx, octave\npick by direction (UP / DOWN / SLOT)"]
    PICK --> SNAP["chromatic = pick + octave*12\narp_snap() snaps per quant mode,\nclamps to melodic range"]
    SNAP --> EMIT["sequencer_core_arp_emit_note\ntick_on = 1 + i*rate_ticks"]
    GATE --> EMIT
    EMIT --> TAGWIN["arp tag window\nSEQ_ARP_TAG_BASE 1320 .. SEQ_ARP_TAG_MAX 1415"]
    TAGWIN --> SYNTH["AMY synth slot SEQ_ARP_SYNTH\n(sequencer_core_arp_synth)"]
```

---

## Data Model

### `arp_state_t`  (`arp_core.c`, file-static `s_arp`)

```c
typedef struct {
    bool       enabled;
    bool       solo_muted;            // silenced because something else is
                                      // soloed; leaves `enabled` alone
    bool       muted;                 // user mute; leaves `enabled` alone
    arp_dir_t  dir;                   // ARP_UP | ARP_DOWN | ARP_SLOT_ORDER
    uint8_t    octaves;               // 1..ARP_OCT_MAX (4)
    note_div_t rate;                  // note division (note_div.h)
    uint8_t    gate_pct;              // 10..100
    int16_t    slots[ARP_MAX_SLOTS];  // raw chromatic MIDI, -1 = empty,
                                      // ARP_SLOT_REST (-2) = rest (SLOT mode)
    uint8_t    scale_index;           // arp's OWN quantizer scale
    uint8_t    root_note;             // arp's OWN quantizer root
    arp_quant_mode_t quant_mode;      // what arp_snap() snaps to: OWN /
                                      // GLOBAL / CHORD (CHORD at init)
    uint16_t   patch;                 // arp's OWN patch, full melodic catalog
                                      // (0..SEQ_PATCH_MAX)
    voice_params_t vp;                // shared voice params: EG0/EG1 envelopes,
                                      // filter, LFO, amp trim — each
                                      // deferred-authority
    uint16_t   portamento_ms;         // glide between pitches, 0 = off
    voice_unison_t unison;            // detuned copies per voice, count 0 =
                                      // never set
    uint8_t    loops_per_play;        // 1/2/4/8; one loop is one bar: at N
                                      // the arp plays the first bar of every N
} arp_state_t;
```

**Key decision — slots store RAW chromatic notes, not snapped notes.** The arp
snaps per its quant mode only at *playback* (and for display via
`arp_get_slot_snapped`). The stored value never absorbs its own quantized
output, so repeated edits don't compound drift. In UP/DOWN the first `-1`
ends the active set; SLOT skips empty slots and reads all eight.

**Directions.** `ARP_UP` / `ARP_DOWN` play the sorted set ascending /
descending. `ARP_SLOT_ORDER` plays the slots in their written order and honours
`ARP_SLOT_REST` entries (a rest occupies a step of silence); UP/DOWN skip rests
entirely. On the UI, an empty slot turned down once becomes a REST, turned up
seeds a note at the arp root.

### `arp_view_t`  (`display_arp.h`)

Flat, render-only snapshot built fresh each frame. The renderer is pure — it
never calls back into `arp_core`. Cursor index space:
`0=ENABLE, 1=MODE, 2=OCT, 3=RATE, 4=GATE, 5=PORTA, 6=QUANT, 7..14 = slots 0..7`
(the patch changes via the hold+turn gesture, not a cursor).

### Compile-time limits

| Define | Value | File | Meaning |
|---|---|---|---|
| `ARP_MAX_SLOTS` | 8 | `arp_core.h` | Note input slots |
| `ARP_OCT_MAX` | 4 | `arp_core.h` | Max octave span |
| `ARP_BAR_MAX_STEPS` | `SEQ_TICKS_PER_BAR / 4` = 48 | `seq_core_config.h` | Steps in one unrolled bar at the shortest division (1/32T, 4 ticks) |
| `ARP_MAX_SCHEDULED_STEPS` | `SEQ_ARP_TAG_COUNT / 2` = 48 | `arp_core.c` | Max distinct scheduled arp notes |
| `ARP_SLOT_EMPTY` | −1 | `arp_core.h` | Unused entry in `slots[]` |
| `ARP_SLOT_REST` | −2 | `arp_core.h` | Rest sentinel in `slots[]` |
| `ARP_PORTAMENTO_MAX_MS` | 100 | `arp_core.h` | Glide ceiling |

---

## AMY Scheduling

The arp builds a repeating pattern out of AMY SEQUENCE events, one note-on +
note-off pair per arp step, all sharing one **period** (the full arp cycle
length). AMY replays them every period forever until cleared.

### Tag window

The arp's tags sit **immediately above** the sequencer's tag space so the two
never collide. Defined in `sequencer_core/seq_core_config.h`:

```
sequencer step on/off : 0 .. SEQ_MAX_LAYERS*SEQ_MAX_TRACKS*SEQ_MAX_STEPS*2 - 1   (0..1279)
sequencer previews    : 1280 .. 1280 + SEQ_MAX_LAYERS*SEQ_MAX_TRACKS*2 - 1       (..1319)
─────────────────────────────────────────────────────────────────────────────────
SEQ_ARP_TAG_BASE  = 1320
SEQ_ARP_TAG_COUNT = 2 * max(ARP_MAX_SLOTS * ARP_OCT_MAX, ARP_BAR_MAX_STEPS)
                  = 2 * max(32, 48) = 96
SEQ_ARP_TAG_MAX   = 1320 + 96 - 1 = 1415
─────────────────────────────────────────────────────────────────────────────────
ball drop loops       : 1416 .. 1419
ratchet one-shots     : 1420 .. 1459  (decorated sequencer steps)
```

Each arp step `i` uses tag `SEQ_ARP_TAG_BASE + i*2` (note-on) and `+1`
(note-off). With `ARP_MAX_SCHEDULED_STEPS = 48`, that's tags 1320..1415: a full cycle
needs at most 32 steps, an unrolled bar (repeat rate above 1) at most 48.

> **AMY tag bound.** AMY's `sequencer_add_wire()` (v1.2.121+) rejects
> `tag >= max_sequences`, fixing the historical off-by-one where a write at
> index `max_sequences` overran `sequences[]`. To stay clear, `main.c` sets
> `amy_cfg.max_sequencer_tags = SEQ_AMY_SEQUENCE_SLOTS` (2893: two above the
> highest window - the clip start tags - at 1783, plus the drop's and the
> decorated steps' events beyond their tags).
> `sequencer_core_arp_emit_note()` also defensively drops any tag
> `> SEQ_ARP_TAG_MAX`. Keep `max_sequencer_tags`, `SEQ_ARP_TAG_BASE/COUNT`,
> the ratchet window, and the sequencer tag formula in sync.

The arp's slice of the global AMY tag ID space:

```mermaid
flowchart LR
    A["Sequencer steps\n0 .. 1279"] --> B["Sequencer previews\n1280 .. 1319"] --> C["Arp tags\n1320 .. 1415"] --> E["Ball drop\n1416 .. 1419"] --> D["Ratchet one-shots\n1420 .. 1459"]
```

### Rate → ticks

The rate is a `note_div_t`; its ticks per note come from `note_div_ticks()`
(`include/note_div.h`, the division table every tempo-synced picker shares).
`AMY_SEQUENCER_PPQ = 48`, so a 1/16 note = 12 ticks (matches the sequencer's
`SEQ_TICKS_PER_STEP`).

### Sequence computation (`arp_reschedule`)

0. Clear every arp tag (`arp_core_cancel_schedule()`) and send the arp synth an
   all-notes-off (the clear removed the scheduled note-offs of anything still
   sounding). Stop there while the arp is disabled, muted or solo-muted.
1. Collect non-empty slots — sorted ascending for UP/DOWN
   (`arp_cycle_sorted_notes_until_first_gap`, bubble sort, n ≤ 8), written order
   (rests included) for SLOT (`arp_cycle_notes_and_rests_skipping_gaps`).
2. `steps = count × octaves`; `period = steps × rate_ticks`;
   `gate = rate_ticks × gate_pct / 100` (min 1).
3. For each step `i`:
   - `note_idx = i % count`, `octave = i / count`.
   - pick by direction; a rest emits nothing for its step.
   - `chromatic = pick + octave*12`, then `arp_snap()` → snap per quant mode,
     clamp to melodic range.
   - `on_pos = 1 + i*rate_ticks`; emit on/off pair at `tag_base + i*2`.
   At repeat rate N > 1 the bar is unrolled instead: steps `j` while
   `j*rate_ticks < SEQ_TICKS_PER_BAR`, each the note of cycle step
   `j % steps`, with `period = SEQ_TICKS_PER_BAR * N`, so the arp plays the
   first bar of every N bars and each window restarts the pattern at its top.
4. Any previously-used arp tag not rewritten this pass was already cleared by
   `arp_core_cancel_schedule()` at the top of `refresh`.

`tick 0` is reserved for "clear", so on/off ticks are forced ≥ 1.
`sequencer_core_arp_emit_note()` sends nothing while the transport is stopped;
`sequencer_core_set_playing()` marks the arp dirty on resume
(`arp_core_request_reschedule()`), so the schedule is rebuilt on the next service.

---

## Sound selection

One flat patch number walks the full melodic catalog
(`sequencer_core_arp_configure()` runs the same kind dispatch as the melodic
rows): Juno/DX7/piano string patches, raw waves (`SEQ_PATCH_WAVE_BASE`), bass
presets, wavetable banks, FM and additive voices. The LFO follows the melodic
rows: with `CONFIG_SEQ_LFO_SHARED` (the default) a shared LFO synth on any
patch with a target map, the 20 Hz software stepper when none can be had;
without it, wave-topology patches (raw waves, wavetables, bass presets)
reserve a native LFO carrier pair and every other patch runs the stepper (see
[ENGINE-SEMANTICS.md](ENGINE-SEMANTICS.md#lfo-native-carrier-vs-software-stepper)).

**Portamento** is AMY-native: `arp_set_portamento_ms()` sends one
`portamento_ms` event to the arp synth (0-`ARP_PORTAMENTO_MAX_MS`, 100 ms). It is re-pushed on every
rebuild because patch changes reset AMY's internal glide state.

---

## AMY Synth Slot

The full slot map is `synth_slots.h`. Arp default patch is
`CONFIG_SEQ_ARP_DEFAULT_PATCH` (138); it uses `SEQ_ARP_VOICES` (4) voices.

The arp owns slot **1** in the static pool at the bottom of the slot map, so it never
collides with a melodic layer's per-row block. The arp
synth uses 4 voices to allow note overlap at fast rates.

**Unison.** The slot can carry unison like a melodic track (Layer menu ARP
entry, Unison sub-page; semantics in [UNISON.md](UNISON.md)): raw-wave and wavetable patches only, KS excluded. The effective copy
count goes through the rows' clamp, `sequencer_core_unison_copies_for()`, so
the arp's voices x oscs per voice stay within `SEQ_TRACK_OSC_BUDGET`. A change
of effective count, or of the stereo flag while the slot carries copies,
rebuilds the slot through `sequencer_core_arp_configure()`;
detune, stack, shift, spread and blend push live. The LFO map, the SCAN push and the
distortion pushes address the unison oscs through
`sequencer_core_voice_layout()`, as a row's do.

---

## Refresh Coalescing (performance)

Every arp setter changes scheduling, and a naive setter calls `arp_reschedule()`
inline, which clears + re-emits up to 48 events — each through the shared AMY
event mutex on Core 0. A fast encoder spin through octaves/rate/gate would fire
one full re-emit per detent, flooding the mutex.

**Fix:** setters call `arp_core_request_reschedule()` (store value, set a flag) instead of
re-emitting. `arp_core_service()` performs at most one re-emit per call and is
invoked once per UI frame (20 Hz) from `synth_ui_task`. Fast edits collapse
into a single re-emit per 50 ms.

```c
// setter (arp_core.c)
void arp_set_octaves(uint8_t o) { ...; s_arp.octaves = o; arp_core_request_reschedule(); }

// once per frame (synth_ui_task)
arp_core_service();   // if dirty: arp_reschedule(); else cheap no-op
```

`arp_set_patch()` rebuilds the synth through `arp_rebuild_synth()`, which clears the
schedule and kills the sounding voices first and marks dirty at its end, so the
arp is quiet for at most one UI frame around a patch change. The direct
exceptions: `arp_set_portamento_ms()` pushes the glide to the synth and does
not mark dirty; `arp_set_solo_muted()` and `arp_set_muted(true)` call
`arp_reschedule()` synchronously, so no further notes play after the tap.
`arp_core_init()` marks dirty once so a boot-enabled arp emits on its first
service tick. `arp_core_service()` also steps the arp's software LFO every
frame, dirty or not.

> Companion behavior in `components/amy/src/sequencer.c` (upstream since AMY
> v1.2.121): the per-tick scan walks a threaded ascending list of occupied
> slots instead of `0..highest_tag`, so the arp pinning a high tag does not make
> every tick scan mostly-empty slots. The tick itself runs once per rendered
> block on the core-1 render task.

---

## Public API

### `arp_core.h`

```c
/* Lifecycle */
void arp_core_init(void);
void arp_core_service(void);   // coalesced re-emit if dirty (call per frame)
void arp_core_cancel_schedule(void); // cancel the schedule, no re-emit (pause)
void arp_core_request_reschedule(void); // request a coalesced re-emit (resume, quantizer
                                        // or progression change)

/* Setters — each marks the arp dirty (set_patch through arp_rebuild_synth) */
void arp_set_enabled(bool);
void arp_set_muted(bool);                // user mute; refreshes at once when muting
void arp_set_solo_muted(bool);           // solo hook; refreshes at once
void arp_set_quant_mode(arp_quant_mode_t); // OWN / GLOBAL / CHORD
void arp_set_direction(arp_dir_t);       // UP / DOWN / SLOT
void arp_set_octaves(uint8_t);           // 1..ARP_OCT_MAX
void arp_set_loops_per_play(uint8_t);    // 1/2/4/8 bars, one bar = one loop
void arp_set_rate(note_div_t);           // any note_div.h division
void arp_set_gate_pct(uint8_t);          // 10..100
void arp_set_scale(uint8_t);
void arp_set_root_note(uint8_t);
void arp_set_patch(uint16_t);            // rebuilds the synth slot
void arp_set_slot(uint8_t idx, int16_t chromatic_note);  // -1 clears, ARP_SLOT_REST rests

/* Getters (for UI display) mirror the setters; plus: */
int16_t  arp_get_slot(uint8_t idx);          // raw chromatic, -1 = empty
int16_t  arp_get_slot_snapped(uint8_t idx);  // pitch actually played

/* Portamento — pushed straight to the synth, does not mark dirty */
void     arp_set_portamento_ms(uint16_t ms); // 0..ARP_PORTAMENTO_MAX_MS (100)
```

> This list is illustrative, not exhaustive — `arp_core.h` also exposes
> ADSR (EG0/EG1), filter, distortion, LFO/LFO2, unison, editor-preview and
> amp-trim setters/getters.
> Treat `arp_core.h` as the source of truth.

### `sequencer_core.h` (AMY bridge)

```c
uint8_t  sequencer_core_arp_synth(void);   // 1 (SEQ_ARP_SYNTH)
uint8_t  sequencer_core_arp_voices(void);  // 4
uint32_t sequencer_core_arp_tag_base(void);// 1320
uint8_t  sequencer_core_clamp_melodic_note(int32_t);

void sequencer_core_arp_configure(uint16_t patch_number, uint8_t num_voices,
                                  bool ks_feedback_authored, float ks_feedback,
                                  float ks_pluck_duty_offset, const voice_unison_t *uni);
void sequencer_core_arp_emit_note(uint32_t tag_base, uint8_t midi_note,
                                  float velocity, uint32_t on_pos,
                                  uint32_t gate_ticks, uint32_t period);
void sequencer_core_arp_clear_note(uint32_t tag_base);  // clears base & base+1
```

---

## Screen, Input, and Isolation

### Screen selection

`ui_mode` is switched from the **menu overlay** ("Sequencer" / "Arpeggiator"
action items). The active view is resolved once per frame by
`ui_view_resolve.c`; the overlay precedence is in
[CONTROLS.md](../../CONTROLS.md#screen-and-overlay-precedence).
The arp screen's input handlers only see events when the resolver says the arp
view is on top.

### Arp screen input

See [CONTROLS.md](../../CONTROLS.md#arp-screen).

### Layer page ARP entry, mute and solo

SHIFT + Button 3 on the arp screen opens the menu's Layer page on its ARP
entry (`ui_screen_layermenu.c`), which shows the arp's per-voice rows: Level
(the amp trim, `arp_set_amp_trim()`), Key (filter key tracking), Mute, Solo,
ClrSolo (only while something is soloed), the Unison dive, Gate and Glide.
Every row reads and writes through `ui_voice_target.h` (`VT_ARP`).

- **Mute** is `arp_set_muted()`: separate from `enabled`, persisted, and shown
  as the arp strip's hard mute on the mixer.
- **Solo** puts the arp in the sequencer's solo set
  (`sequencer_core_set_arp_solo()`). On every solo change `ui_solo_change()`
  (`synth_ui_task.c`) calls `arp_set_solo_muted(any_solo && !arp_solo)`, so
  the arp falls silent while something else is soloed and keeps playing while
  it is itself soloed. `solo_muted` is never persisted; the solo flag is.

### Seq/Arp isolation (`main/input_dispatch.c`)

While the arp screen is active, all **sequencer-editing** gestures are blocked
so hidden sequencer state can't be mutated behind the arp view:

- `MY_BUTTON_2` drum-select is suppressed and its latch force-cleared (prevents
  a stuck "held" state if the screen switched mid-hold).
- `MY_BUTTON_0` single-click (layer cycle) is suppressed; long-press play/pause
  stays live.
- Step-toggle / track-note-nudge never reach the sequencer because the encoder
  path routes to the arp handlers while the arp view is active.

The arp's own controls and the `MY_BUTTON_1` arp-patch gesture remain live.

---

## OLED Display Layout (`display_arp.c`)

```
[0,0]──────────────────────────────────[127,0]
ARP:ON    UP   OCT:2           R:1/16    y=8   (macro row 1, rate right-aligned)
GT:75%  P138   Q:CHRD          GL:off    y=25  (macro row 2, glide right-aligned)
────────────────────────────────────────  y=28
[C3]  E3    G3    B3                      y=40  (slot row 0)
 --   --    --    --                      y=56  (slot row 1)
```

- **Macro row 1:** ARP enable, direction, octave span, rate (right-aligned).
- **Macro row 2:** gate %, the **patch number** ("P138", not a cursor stop;
  framed while patch-select is held), the quant mode (OWN / GLOB / CHRD,
  right-aligned against the glide field) and the glide readout, right-aligned
  ("GL:off" at 0, else ms).
- **Patch name banner:** while patch-select is held, the patch's human name is
  drawn in a centered, cleared+framed box over the slot grid — mirroring
  the sequencer view. Only when `CONFIG_SEQ_PATCH_SHOW_NAMES` compiles the name
  table in; otherwise the block costs nothing.
- **Slots:** two rows of 4 cells; snapped note name, "--" for empty, or the
  rest marker. Selected cell framed; double-framed while editing.
- **Timed banner:** the SHIFT+0 solo feedback ("SOLO", "SOLO OFF", "SOLO CLR")
  in the same box and spot, drawn over the patch-name banner.

The frame is only redrawn when a 32-bit FNV-1a signature of `arp_view_t`
changes; the draw itself is fill-only (the single `display_flush()`,
`display_flush.h`, lives in `synth_ui_task`).

---

## Boot Defaults (`Kconfig`, `arp_core_init`)

| Field | Kconfig | Default |
|---|---|---|
| enabled | `SEQ_ARP_DEFAULT_ENABLED` | n (off) |
| scale | `SEQ_ARP_DEFAULT_SCALE` | 0 (Chromatic) |
| root | `SEQ_ARP_DEFAULT_ROOT_NOTE` | 40 (E2) |
| gate % | `SEQ_ARP_DEFAULT_GATE_PCT` | 75 |
| octaves | `SEQ_ARP_DEFAULT_OCTAVES` | 1 |
| patch | `SEQ_ARP_DEFAULT_PATCH` | 138 (DX7 E.Piano 1) |

`arp_core_init()` is called from `synth_ui_init()`, after
`sequencer_core_init()`. All slots start empty (`-1`); the arp produces no sound
until enabled and at least one slot is filled.

---

## Persistence

The arp is saved with the project (`TAG_ARP` section, `write_arp()` /
`read_arp()` in `project/project_snapshot.c`): enable, patch, direction,
octaves, rate, gate, scale, root, portamento, level, the slots, its EG0, EG1,
filter, LFO and LFO2 blocks, quant mode, the distortion block, mute, solo,
unison, repeat rate and the authored flag of each block. Storage format and slots:
[Project storage](../../README.md#project-storage).

---

## Future Development Considerations

- **More slots / octaves.** Raising `ARP_MAX_SLOTS` or `ARP_OCT_MAX` grows
  `ARP_MAX_SCHEDULED_STEPS` and therefore `SEQ_ARP_TAG_COUNT`. The drop, ratchet, chord
  and clip windows are defined from the one below them and
  `SEQ_AMY_SEQUENCE_SLOTS` from the top one, so they move with it, and so does
  `amy_cfg.max_sequencer_tags`; each added tag is one more entry in AMY's
  internal-RAM sequence table.
- **More arp directions** (up-down ping-pong, random). Add to `arp_dir_t` and
  extend the pick logic in `arp_reschedule`; no scheduling/tag changes
  needed. (SLOT order and rests are already in.)
- **Per-slot velocity / accents.** `sequencer_core_arp_emit_note` already takes a
  velocity; add a `slot_vel[]` and plumb it through `arp_reschedule`.
- **Tempo-change refresh.** Period is in ticks, so a BPM change retimes the arp
  automatically (AMY scales ticks). No re-emit needed unless `rate`/`octaves`/
  `slots` change. If a future feature needs a re-time, call `arp_core_request_reschedule()`.

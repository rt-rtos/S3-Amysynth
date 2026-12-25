# S3-Amysynth

A pocket-sized groovebox built on the ESP32-S3. Drums, melodic step
sequences, an arpeggiator and a tempo-locked drone all play at once,
synthesized on the chip in real time by the
[AMY](https://github.com/shorepine/amy) engine (which this project feeds
back into: [upstream contributions](https://rt-rtos.github.io/#oss)). The
mix arrives in your DAW as a plain USB audio device, or leaves the on-board
I2S DAC - the two paths differ only in what consumes the output buffer.
Play it live over **BLE MIDI** from a DAW, phone or controller, and save the
whole session - patterns, voices, effects, progression - to one of 32
project slots on flash.

The entire control surface is one rotary encoder, six buttons (four plus a
SHIFT chord layer and a shoulder button) and a 128x64 OLED, and everything
is edited live: patterns, patches, envelopes, filters, LFOs and FM operator
graphs change while the music keeps running.

Everything is synthesized on the chip: nothing is precomputed and nothing streams down from the host - the USB carries the finished mix out by reading the output buffer.

> USB audio is the active output today: most S3 dev boards have a second
> USB port, so audio and the serial diagnostics run side by side during
> development. The I2S DAC is wired and is the intended standalone output.

## Try it in the browser

**[rt-rtos.github.io/amysynth-web](https://rt-rtos.github.io/amysynth-web/)**
runs this firmware's application code and the AMY engine compiled to
WebAssembly from the same sources: the sequencer, the screens, the editors
and the built-in templates, with keyboard, mouse, touch or a gamepad as the
buttons and encoder. Nothing is sent anywhere; it runs in the page. It is
not an emulation of the chip, so render timing, USB and Bluetooth are not
part of it.

## Prototype Video

<video src="https://rt-rtos.github.io/assets/Amysynth/genre-templates.mp4" poster="assets/1.jpg" controls loop playsinline width="640"></video>



https://github.com/user-attachments/assets/ee0d3287-f8ea-4eec-929a-b3e58825dc14



> Video not playing? [Watch the prototype demo](https://rt-rtos.github.io/assets/Amysynth/genre-templates.mp4)

## What it does

At boot you get a playing groove: a four-track drum layer playing the
built-in TR-808 PCM bank (seeded with a four-on-the-floor pattern) and a
melodic layer, running at 108 BPM. From there:

- **Step sequencer** - up to 4 layers of 4 or 5 tracks x 16 or 32 steps,
  edited live on the grid. Every step carries its own pitch offset (+-24 semitones),
  probability, 1-4 ratchet sub-hits, a fire-every-N-loops count and an
  only-after-previous condition (the two conditions combine), set from a
  per-step popup. Tracks have mute/solo and per-track repeat rates (play the
  first of every 1/2/4/8 loops).
- **Per-row voices** - every melodic row owns its own AMY synth slot, so
  stacked same-pitch notes on different rows don't collapse into one voice.
- **Arpeggiator** - a standalone instrument on its own screen: 8 note slots
  (with rests), UP/DOWN/SLOT-order directions, 1-4 octaves, eighteen
  tempo-locked rates including triplets and dotted, gate length, portamento
  glide, a repeat rate, and its own scale/root quantizer (or the global one,
  or the progression chord). See
  [ARP-ARCHITECTURE.md](components/synth_core/ARP-ARCHITECTURE.md).
- **Drone** - a chord on an entry of the patch list, either sustained or
  chopped by a tempo-locked gate with swing, gate length and rhythmic step
  patterns, a slowly sweeping filter with per-step "blip" zaps, and a sine
  sub up to three octaves below. It can follow the chord progression and
  has the full envelope / filter / LFO / distortion editor set and unison.
  See
  [DRONE.md](components/synth_core/custompatches/DRONE.md).
- **Ball drop (very early prototype)** - a 15 x 8 field where balls fall from
  a spawner, bounce off segments you place and play a note on each hit, with
  jackpot cells that play a second synth. Work in progress; see
  [Ball drop](#ball-drop-early-prototype).
- **Mixer** - a full-screen page with a fader, a soft mute and quick cells
  per sound source, bar-locked fades of a set length, link groups that fade
  together, and a bar clock. See [Mixer](#mixer).
- **BLE MIDI live play** - the device advertises as a BLE-MIDI peripheral
  (`Amysynth`); note on/off from any BLE-MIDI host (DAW, phone app, hardware
  controller) plays a dedicated live voice with its own patch, glide and
  voice editors.
- **Chord progression and chord presets** - up to 8 chords (root, type,
  duration in bars) that auto-advance with playback, re-voicing the melodic
  rows (each row by its Follow setting), the arp when its quantizer follows
  the chord, and the drone when set to follow; plus an 8-slot chord preset bank
  with live audition. Fifteen chord types.
- **Voice editors** - graphical on-OLED editors for ADSR envelopes (two per
  voice, each with a choice of four curve types and per-target routing
  depths), a biquad filter (LPF24 / LPF / phaser / notch / HPF / BPF) whose
  response plot follows the *actual* modulated cutoff live while envelopes
  and LFOs move it, two LFOs per voice with filter/amp/pitch/pan/wavetable-scan
  and distortion targets plus a second-order "wobble" modulator, and a
  per-voice distortion stage (clip, fold and bitcrush in any combination) -
  bound to whichever instrument opened them. See
  [Voice editors](#voice-editors).
- **Unison** - stacked detuned copies per note on wave and wavetable voices,
  dealt over a Stack of notes (octaves, sub, fifths, chord tones or
  harmonics), with detune, shift, blend, stereo spread and fixed or random
  start phases. See [UNISON.md](components/synth_core/UNISON.md).
- **Voice builders** - two patches authored on the device: a DX7-chart
  editor for a live 6-operator FM voice (custom operator topologies,
  per-operator 4-level envelopes, ratio or fixed frequency, level, mute and
  feedback, with the 32 DX7 algorithms as starting points), and a wavetable
  builder that makes a 64-frame morphing table from nine parameters (sync
  ratio, saw-to-square shape, brightness and a formant peak for two
  keyframes, plus a harmonic range cap); both are saved with the project. Any
  wavetable row can also set its frame per track or lock it per step. See
  [VOICE-BUILDERS.md](VOICE-BUILDERS.md).
- **Patches** - AMY's Juno (128) and DX7 (128) banks, piano, seven raw
  oscillator waves (including noise and Karplus-Strong), three designed
  bass presets, five wavetable banks plus the app's own wavetables (QuadSaw,
  QuadSawComb, SyncSweep, Drawbars) and the custom wavetable, four fixed FM
  presets plus the custom FM voice, and additive organ/bell voices.
- **Drum banks** - the built-in TR-808 bank, plus the Gamma9001 banks (909,
  Linn, MR12, SynFX, Power, Perc, Misc: 136 samples streamed from the
  `drums` flash partition) selectable per layer from the menu, with
  per-track preset cycling across all of them. A bank switch is a full kit
  change - samples, pitches and the per-track envelope and filter defaults.
  A DX7/Juno synth drum engine is available as a build option.
- **Resampler** - arm the menu's Sample item and the firmware records 1.5 s
  of its own final mix into a PCM preset, playable from any drum track(due to PCM playback limitations, playback will end up somewhere else when finalized).
- **FX buses** - four AMY buses (main, drums, drones, clips), each with
  three-band EQ plus echo, chorus and reverb with extended parameters
  (feedback, time, tone, rate, depth, delay, damping, crossover), a
  distortion stage and a level trim; the drums and the drones get their own
  bus when split off the main one.
- **Scale quantizer** - snaps melodic input to one of twelve scales, from
  the church modes to harmonic minor and whole tone; the arp can carry its
  own independent quantizer.
- **Projects** - full session snapshots in 32 named slots on an 8 MB
  LittleFS partition, with atomic saves and a two-phase loader that refuses
  a corrupt file without touching the running session, plus built-in
  read-only templates.
- **Transport settings** - stop modes (ring out, cut, cut on the next
  quarter, or fade over 1/4 to 4 bars) and a silent or tails start.

Audio leaves the device over **USB Audio Class 2.0** (48 kHz stereo,
16-bit) via TinyUSB - the device enumerates as a USB microphone, so any DAW
or recorder can capture it without drivers.

## Hardware

- **MCU:** ESP32-S3-N16R8 (dual-core Xtensa LX7, 16 MB flash, 8 MB PSRAM)
- **DAC:** PCM5102 (I2S) - wired on the board as the intended standalone
  output path; not yet driven by the firmware (USB is the active egress)
- **Display:** SSD1306 128x64 OLED (I2C, U8g2). Optional: the firmware boots
  and plays headless without it and re-probes the bus every 5 s, so a panel
  can be plugged in later
- **Input:** rotary encoder with push, six buttons (`MY_BUTTON_0`-`3`,
  `MY_BUTTON_SHOULDER`, `MY_BUTTON_SHIFT`)
- **Status LED:** onboard addressable RGB LED (WS2812, GPIO48) - render-load
  indicator
- **Radio:** the S3's BLE controller with the NimBLE host, for BLE MIDI in
  (build option)
- **Audio out (active):** USB Audio Class 2.0 to host

## Software

- **SDK:** ESP-IDF 6.1; IDF FreeRTOS on both cores with every task pinned
  to a core
- **Synthesis:** AMY engine, vendored - every local edit and its upstream
  status is in [AMY-EDITS.md](AMY-EDITS.md), several of them merged upstream
- **USB:** TinyUSB 0.19 with Espressif's `usb_device_uac` 1.3.1, vendored
  and patched ([UAC-EDITS.md](UAC-EDITS.md))
- **BLE MIDI:** NimBLE (`CONFIG_SYNTH_WIRELESS`)
- **Storage:** LittleFS (`joltwallet/littlefs`) for projects; a raw flash
  partition for the drum samples
- **Graphics:** U8g2
- Application code in C, organized as ESP-IDF components

## Architecture notes

The audio DSP and everything else run on separate cores, connected only by a
ring buffer:

```mermaid
flowchart TD
    subgraph Core1["Core 1 (audio)"]
        Timer["GPTimer ISR<br/>(render clock)"]
        Render["amy_usb_render_task"]
        Update["amy_update()<br/>(all DSP + per-block<br/>sequencer tick)"]
        Timer --> Render --> Update
    end

    subgraph Core0["Core 0 (everything else)"]
        UITask["synth_ui_task<br/>(arp / drone / LFO /<br/>progression + OLED)"]
        BLE["NimBLE host<br/>(BLE MIDI in)"]
        Encoder["encoder_task"]
        Buttons["button_handler_task"]
        Consumer["ring buffer consumer"]
        UAC["TinyUSB UAC"]
        Host["USB host"]
        Consumer --> UAC --> Host
    end

    Update -- "SPSC ring buffer (PSRAM)" --> Consumer
```

A few design decisions worth calling out:

- **Manual render loop.** AMY runs in `AMY_AUDIO_IS_NONE` mode; the project owns
  the render task, which calls `amy_update()` and pushes blocks to the USB ring
  buffer. This avoids AMY spawning its own audio tasks (which deadlocks in this
  configuration).
- **Core split.** The audio DSP task is pinned to core 1; USB, UI, and input
  live on core 0, so heavy synthesis doesn't starve the USB/timer path. The
  sequencer tick runs once per rendered block on the audio core, slaved to the
  sample clock, so tempo cannot drift against the audio.
- **Per-row / per-instrument synths.** Each drum track, each melodic row, the
  arp, the drone and the ball drop own their own AMY synth slots. Fixed
  consumers pack the bottom of the slot space (arp 1, drone 2-3, drums 4-8,
  live play 9, clip players 10-11, ball drop 12-13) and the melodic rows are
  an open-ended arena on top (from 14,
  `CONFIG_SEQ_MEL_SLOT_COUNT` slots); the shared LFO synths sit above the
  slot map. The whole map lives in one header, `synth_slots.h`, and growing
  melodic polyphony is a single-constant change.
  Because AMY routes note-on
  by `(synth, pitch)`, a shared synth would collapse two same-pitch notes into
  one voice; separate slots keep them independent.
- **Tempo-locked from the audio clock.** The arp schedule and the drone's stutter
  gate + filter sweep derive their timing from AMY's sequencer tick counter (the
  same clock the grid rides). The AMY music clock is the master clock for all
  audio-path logic, so everything stays beat-locked across tempo changes.
- **Deferred envelope authority.** A patch's own envelope, filter, LFO and
  distortion play until the user commits that tab in its editor; see
  [ENGINE-SEMANTICS.md](components/synth_core/ENGINE-SEMANTICS.md#voice-blocks-and-deferred-authority).
- **Two voice blocks per melodic row.** Each row stores its own voice
  settings and the layer stores one shared set; a per-row selector says which
  one the row reads and the editors write (same section of ENGINE-SEMANTICS.md).
- **A shared voice-parameter layer.** The melodic rows, the arp, the drone,
  both ball drop synths and the BLE live voice all embed one `voice_params_t`
  block and share the code that builds WAVE voices and wires their LFOs, so a
  fix in one instrument's voice model lands in every instrument.
- **Shared LFO synths.** Each distinct LFO (wave, rate, wobble) runs once, as
  a small AMY synth of its own that every voice using it names through a mod
  slot (LFO1 on slot 1, LFO2 on slot 0). It runs free and, while the
  transport plays, is re-aligned to the bar grid at each bar line; where the
  pool is full or the patch has no target map, LFO1 falls back to a 20 Hz
  software stepper. See
  [ENGINE-SEMANTICS.md](components/synth_core/ENGINE-SEMANTICS.md#lfo-native-carrier-vs-software-stepper).

### Project storage

Full session snapshots (patterns and per-row voice params, arp, ball drop,
the drone, the live MIDI voice, chord progression and its generator settings, chord presets,
mixer, per-bus FX, tempo and transport settings, the custom wavetable and FM
voice, the bounce and clip settings) can be saved to 32 named slots on an 8 MB LittleFS
`storage` partition occupying the flash above the app and the 4 MB `drums`
sample partition, managed from a Projects menu page that also reports
per-project size and free space:

```mermaid
flowchart TD
    subgraph UI["synth_ui task"]
        MENU["Projects menu page<br/>slots + storage insight"]
    end
    subgraph SC["components/synth_core"]
        SNAP["project_snapshot<br/>TLV serializer + two-phase loader"]
        ENGINE["engine apply APIs<br/>configure_synth / layer import /<br/>arp + drone + progression + FX"]
    end
    subgraph PS["components/project_store"]
        STORE["project_store<br/>slot files, atomic tmp+rename saves"]
        TLV["project_tlv<br/>bounded TLV reader/writer + CRC32"]
        FS["project_fs<br/>LittleFS mount at /proj + stats"]
    end
    PART[("storage partition<br/>8 MB LittleFS")]
    AMY["AMY engine"]

    MENU --> SNAP
    SNAP --> STORE
    STORE --> TLV
    STORE --> FS --> PART
    SNAP -- "load: replay via" --> ENGINE --> AMY
```

Design points: the file format is our own parameter model written field by
field into versioned TLV sections of length-prefixed records (never AMY
patch strings or raw struct dumps), so saves survive both struct growth and
AMY updates: a new field is appended at the end of its record, a file
without it loads the field at its default, and a newer file's unknown
trailing fields are ignored. An optional section whose layout changed is
skipped on load (the Projects row reports it); AMY state is
regenerated on load by replaying the same apply paths a live edit uses. Loads
are two-phase - everything is parsed, bounds-checked, and staged before any
live state is touched, so a corrupt file is refused with the session intact.
Saves write a temp file and rename it (atomic on LittleFS), so power loss
never corrupts an existing project. Menu clicks only queue the request (one
at a time; a click while one is queued is ignored): the
load/save itself executes on the `synth_ui` task, the one task allowed to
rebuild sequencer layer topology (single-applier contract), keeping flash
I/O off the input path. `components/project_store` is
synth-agnostic (files, TLV container, mount); the serializer that knows the
instrument model lives in `synth_core/project/`. The user-facing side is the
Projects page described under [Usage Guide](#projects-menu--projects).

The built-in templates are written at build time by a second copy of the format
in Python, `components/synth_core/project/templates/amp_codec.py`. Give a new
field the same place in both: the build compares section versions and some
constants, not fields.

`components/project_xfer/amp_xfer.py` copies project files to and from the slots
over the UART0 serial port (`put`, `get`, `ls`). There is no flow control: any
other client has to wait for the `P<` reply to each line before it sends the
next, or it can overrun the 1 KB receive buffer.

The `drums` partition feeds AMY's Gamma9001 drum banks: 136 PCM samples
(TR-909, Linn 9000, MR-12, synthetic and acoustic percussion) as presets
256-391, on top of the 19-sample TR-808 bank baked into the app. The blob
is raw int16 PCM generated from the AMY sample library (`amy.headers.generate_gamma9001_headers()` upstream) and
is mmapped read-only at boot; if the partition is absent or blank the boot
log says so and those presets simply stay disabled.

## Optimization & performance

Two separate problems, one per core. Core 1 renders: an idle patch costs a
few percent of the 5333 µs block budget, but polyphony scales it linearly, and
dense layers with long-tail patches and the full effect chain can push the
render core to nearly 100 % load. That saturation has to degrade gracefully:
an over-budget block is counted, never caught up (strict one block per tick,
so the sample clock cannot drift), and the USB ring's headroom absorbs the
lateness before the host notices. The same holds for memory: voice churn under
polyphony grows AMY's per-osc arena and event pool, and on a part with ~100 KB
of internal RAM free that used to be a hard crash - the engine now survives
allocation failure on every voice and event path, logs it once and counts the
rest, and places the arena under its own memory caps, all contributed upstream
to AMY (#961, #993, #744, #1106, #1107). The measurement work below (block-time
histograms, worst-block snapshots, per-stage profiling) exists to know exactly
where each cycle goes.

Core 0 owns everything else, and there the goal is stable output rather than
throughput: close to every click, crackle and pop that reached the USB stream
has been traced to its source and removed - RTOS scheduling jitter, kernel
critical sections on periodic grids, TinyUSB endpoint handling, and bugs in the
Espressif UAC driver (fixes submitted upstream). The result is audio that stays
clean at full load.

**Render pacing - hardware clock, not tick delays.** The render task is paced by a
GPTimer firing one alarm per audio block (5333 µs at 48 kHz / 256), whose ISR (in
IRAM, registered on core 1) wakes the task via a direct task notification. The loop
is strict 1:1 (exactly one block rendered per wake, never a catch-up backlog), so
AMY's sample clock stays locked to real time and the sequencer tempo cannot drift.
See `main/render_clock.{c,h}`. An alternative pacing backend
(`CONFIG_RENDER_CLOCK_I2S_ENABLE`, default off) derives the block cadence from a
pin-less I2S channel's DMA backpressure instead of the GPTimer ISR.

**Core affinity.** AMY is built with multicore/multithread disabled (required to
avoid a FABT deadlock), so all DSP runs synchronously inside the render task. That
task is pinned to **core 1**, and the sequencer tick runs inside it, once per
block; USB (TinyUSB UAC), UI, input and the BLE host are pinned to **core 0**.
Heavy synthesis and the USB/timer path no longer compete for the same core.

**Hot DSP in IRAM.** AMY's per-block hot kernels - `amy_render`, the biquad,
phaser, EQ and distortion filter stages, the LUT oscillator renderers, the
envelope and partial interpolators and the log2/exp2 tables, about thirty
functions - are annotated `AMY_IRAM_ATTR` so they execute from internal
instruction RAM instead of
flash/PSRAM-cached XIP, removing cache-miss stalls from the audio inner loop. The
per-function attribute is used (rather than `.lf` "noflash" linker fragments) because
it is honoured under GCC LTO, which renames `.text.*` sections. LTO is on across
`main`, `synth_core`, `display`, `u8g2`, and `amy` for cross-module inlining of the
DSP loop.

**Memory placement.** Internal DRAM is the scarce resource on this part
(flash `.text`/`.rodata` is already served via the PSRAM XIP cache), so allocations
are placed by access pattern. The 64 KB USB ring buffer lives in PSRAM - it is touched
only at block/frame granularity, so the latency is irrelevant there - while the
per-output-sample clipping lookup table sits in internal DRAM where it is hot. The
build uses 32 KB I-cache and QIO flash.

**Lock-free USB audio path.** The render task (producer, core 1) and the USB mic
task (consumer, core 0) share the ring buffer through a **single-producer/single-consumer
lock-free ring**: atomic writer-owned and reader-owned indices with release/acquire
ordering and no mutex, so the high-priority render task never blocks on a lock held by
the lower-priority consumer. Writes are all-or-nothing (a full buffer drops a whole
block cleanly rather than splicing a half-block), and the real-time path drops instead
of stalling, with a `usb_drops` diagnostic counter. See
`components/usb_audio/usb_audio.c`.

**O(active events) sequencer tick.** The sequencer tick runs once per rendered
block on the audio core, gated by the sample clock. Scheduled events sit in a
linked index of occupied slots (AMY 1.2.121), so each tick scans only what is
actually scheduled rather than the full tag space. Arp re-emits are coalesced to
at most one per UI frame instead of one per parameter change.

**One display flush per frame.** All screen renderers are fill-only; the UI task
composites the bottom hint strip and issues a single `u8g2_SendBuffer` per redraw
(the blocking ~20 ms I2C transfer), and only when a view signature actually changed.

**Branch hinting.** The render loop and USB write path mark their rare/diagnostic
branches `unlikely()` (overrun count, USB-full drop, underrun) so the compiler lays
out the steady-state success path straight-line.

Profiling and instrumentation are covered in [Diagnostics](#diagnostics) below.

The component layout:

| Component | Role |
| --- | --- |
| `main/` | app entry, task creation, AMY + USB init, render clock, input routing |
| `components/synth_core/` | sequencer core, screens/UI, quantizer, arp, drone, FM voice, sampler, FX cache |
| `components/display/` | display HAL + screen renderers + reusable graph-popup widget |
| `components/usb_audio/` | USB audio ring buffer / UAC glue |
| `components/usb_device_uac/` | vendored Espressif UAC driver with local patches (see [UAC-EDITS.md](UAC-EDITS.md)) |
| `components/wireless/` | NimBLE BLE-MIDI peripheral + MIDI parser feeding the live voice |
| `components/harness/` | opt-in serial test harness (`CONFIG_DEV_SERIAL_HARNESS`) for scripted on-device testing |
| `components/rotary_encoder/`, `components/my_buttons/` | input drivers |
| `components/seq_clamp/` | header-only clamping helpers shared across the UI/engine code |
| `components/project_store/` | project persistence: LittleFS mount, TLV container, slot files with atomic saves |
| `components/status_led/` | onboard RGB LED driven as a render-load indicator |
| `components/diagnostics/` | opt-in profiling hooks + the core-load sampler shared with the status LED |
| `components/amy/` | vendored AMY engine (see [AMY-EDITS.md](AMY-EDITS.md) for local patches) |
| `components/u8g2/` | vendored U8g2 graphics library |

## Diagnostics

All diagnostics print over the normal serial log (`idf.py monitor`) at the default
115200 baud. There is one always-on line plus opt-in hooks gated behind Kconfig
so release builds carry no overhead. Beyond the four described below:
`CONFIG_AMYSYNTH_RENDER_STATS` (per-block render time: min / mean / p99 / max, a
16-bucket histogram and a worst-block snapshot), `CONFIG_AMY_PROFILE_MODE`
(AMY's own per-stage profiling, COARSE or FULL), `CONFIG_AMYSYNTH_DROPOUT_TS`
(a timestamp ring for dropout events), `CONFIG_DEV_SERIAL_HARNESS` (a line-command
harness on the console UART - `sys.build`, `st.heap`, `st.drop`, `in.btn`,
`tr.bpm` and friends - so a script or an agent can drive the device headless),
and the on-device DEV screen (`CONFIG_SYNTH_DEV_MENU`).

### Always on - render heartbeat

The `app_main` idle loop prints one line every 5 s with no build flags required:

```
Main loop idle... seq_tick=N tick_hook_calls=N render_blocks=N render_overruns=N usb_drops=N render_sysclock_ms=N
```

- **`render_blocks` vs `render_sysclock_ms`** - the realtime sanity check. `render_blocks`
  counts blocks rendered; `render_sysclock_ms` is AMY's own sample clock in ms. Over any
  interval `render_blocks × (256 / 48000)` should equal the `render_sysclock_ms` delta. If
  blocks fall behind wall time, render is not keeping up.
- **`render_overruns`** - number of GPTimer ticks that fired while the previous block was
  still rendering (i.e. a block took longer than its 5333 µs budget). A climbing value means
  the per-block DSP cost is at the edge; it is diagnostic only (the strict 1:1 loop never
  renders a backlog, so tempo can't drift).
- **`usb_drops`** - whole blocks dropped because the USB ring buffer was full (host not
  draining). Occasional drops under host stalls are expected on the real-time path; a steadily
  climbing count means the consumer can't keep up.
- **`seq_tick` / `tick_hook_calls`** - the sequencer's tick counter and how many times the
  tick hook has fired, for confirming the musical clock is advancing.

These are **free-running totals, not rates** - read the *delta between two lines*, not the
absolute value.

### Always on - status LED

The board's onboard RGB LED (`CONFIG_AMYSYNTH_STATUS_LED`, default on) reports
core 1's busy share as a color band: green below 50 %, yellow from 50 %, orange
from 75 %, red from 90 %, with hysteresis so the color holds steady when the
load sits on a boundary. A failed heap allocation interrupts the load color
with a short magenta blink burst.

The number behind the color comes from idle-hook counters in
`components/diagnostics/core_load.c`, sampled once per second by a low-priority
core-0 task - no task-table walks, no critical sections, and the render path
itself carries no instrumentation, so watching the load cannot perturb it. The
displayed value is a mean over the sample window; short spikes average out. See
[components/status_led/README.md](components/status_led/README.md).

### `CONFIG_USB_AUDIO_DIAGNOSTICS` - ring-buffer detail

Adds an `audio diag:` line to the same idle loop:

```
audio diag: init=1 fill=U peak_fill=U writes=N drops=N peak_abs=N
```

- **`fill`** is the *instantaneous* sample count in the ring at the moment of the dump (a
  spot reading, not an average); **`peak_fill`** is the high-water mark since boot.
- **`drops`** counts producer-side full-buffer drops. Healthy steady state: a `drops`
  delta of ~0 with `fill` sitting comfortably between empty and the 32768-sample capacity.
- **`peak_abs`** is the largest absolute sample written - useful for spotting clipping
  headroom. The counters are written by single-owner tasks and read lock-free, so a snapshot
  can be off by one update; treat them as advisory.

### `CONFIG_AMYSYNTH_RTOS_STATS` - task & core profiling

Enables a periodic dump (interval `CONFIG_AMYSYNTH_RTOS_STATS_PERIOD_MS`, default 5000):
a per-task table (core, priority, stack high-water mark, cumulative CPU%), a per-core
busy/idle %, and a heap snapshot (internal vs PSRAM free + largest block).

Peculiarities when reading it:

- **Per-task `cpu%` is cumulative since boot**, computed from each task's lifetime run-time
  counter over the total. It is *not* the load over the last interval - a task that was busy
  early then idled still shows a high number. For "what's hot right now," use the **per-core
  busy%**, which *is* interval-based (it diffs the IDLE-task counters against `esp_timer` wall
  time between dumps). The first dump only prints "baseline captured" since it has no prior
  sample to diff.
- **`core` for unpinned tasks** shows as a large number (`tskNO_AFFINITY`), not 0/1.
- **`stack_hwm`** is the minimum free stack words ever seen for that task - a small value
  (approaching 0) means that task is close to overflowing.
- Relies on `FREERTOS_USE_TRACE_FACILITY`, `GENERATE_RUN_TIME_STATS`,
  `VTASKLIST_INCLUDE_COREID`, and `RUN_TIME_STATS_USING_ESP_TIMER` (all set in `sdkconfig`),
  which is why the counters are in microseconds on the `esp_timer` base.

### `CONFIG_AMYSYNTH_HEAP_CHECK` - heap-corruption bisection

Compiles in the `DIAG_HEAP_CHECK()` checkpoints (`components/diagnostics/include/diag_heap.h`)
that run `heap_caps_check_integrity_all()` at key init steps and log `HEAP OK` / `HEAP CORRUPT`
with a label under the `heapchk` tag, to pin corruption to its source. Disabled, every
checkpoint compiles to nothing.

> **Watchdog caveat:** with `CONFIG_HEAP_POISONING_COMPREHENSIVE` the integrity scan is very
> slow; running many checkpoints back-to-back inside `app_main` can starve the idle task and
> trip the task watchdog. Use only while actively chasing a corruption bug.

### Performance implications of leaving diagnostics on

- **Always-on heartbeat:** negligible. A handful of counter reads plus one log line every 5 s.
- **Status LED:** negligible - one core-0 task wake per 100 ms, two counter
  increments per idle-hook call, and an LED write only when the color band changes.
  It pulls in no FreeRTOS stats facility.
- **`USB_AUDIO_DIAGNOSTICS`:** low but non-zero. The producer/consumer track a few extra
  counters and a peak-sample scan on the audio path; fine for tuning, but it is gated off by
  default so the steady-state hot loop carries nothing in release builds.
- **`AMYSYNTH_RTOS_STATS`:** the dump itself `malloc`s a `TaskStatus_t[]` and walks every task,
  which is a brief spike on the **core 0** idle loop (where it runs), not on the core 1 audio
  path - so it does not directly cost render budget, but a short period (e.g. 1000 ms) adds
  steady core-0 churn. More importantly, the underlying run-time-stats facility imposes a small
  always-on scheduler cost whenever it is compiled in. Leave it **off for release**; turn it on
  to profile.
- **`AMYSYNTH_HEAP_CHECK`:** potentially large and bursty (see the watchdog caveat). Debug only.

General rule: the default (release) configuration has every opt-in hook disabled and only the
cheap heartbeat and the status LED active, so shipping firmware pays effectively nothing.

## Usage Guide

### Controls

Buttons are named by their firmware enum (`my_button_id_t`): `MY_BUTTON_0`
to `MY_BUTTON_3`, the encoder push `MY_BUTTON_ENCODER`, `MY_BUTTON_SHOULDER` and
the hold-modifier `MY_BUTTON_SHIFT`. Pin assignments are in
`s_button_gpios[]` in `components/my_buttons/my_buttons.c`.

The full control scheme (global gestures, the SHIFT chords, and the encoder
and button behavior of every screen, overlay and editor) is in
[CONTROLS.md](CONTROLS.md). The commonly used ones:

| Control | Description |
|---|---|
| Encoder turn / `MY_BUTTON_ENCODER` | Navigate; click to toggle a step or enter and leave editing |
| `MY_BUTTON_0` | Tap: cycle active layer. Hold: play / stop. In an editor: tap commits, hold cancels |
| `MY_BUTTON_1` / `MY_BUTTON_2` (hold + encoder) | Cycle patch / transpose the selected track |
| `MY_BUTTON_3` | Open / close the menu. In an editor: next editor page |
| `MY_BUTTON_SHIFT` + `MY_BUTTON_0` | Toggle the selected track's solo (on the arp screen, the arp's); held, clear every solo |
| `MY_BUTTON_SHIFT` + `MY_BUTTON_1` / `_2` / `_3` | Open the voice editors / Step Trig popup / the menu's Layer page (in an editor: flip the voice-block source) |

A one-line **hint strip** along the bottom of the screen shows what the
buttons do in the current context. `LB` in it is `MY_BUTTON_SHOULDER`, the
left shoulder button (the right one, RB, is `MY_BUTTON_SHIFT`).

---

### Screens and navigation

All screen changes go through the **menu overlay** (`MY_BUTTON_3`): the
encoder scrolls items, the encoder click activates them. While any editor
is open, `MY_BUTTON_3` cycles editor pages instead of toggling the menu.

| Menu action | Destination |
|---|---|
| Sequencer | Step sequencer grid (default at boot) |
| Mixer | A fader and a mute per sound source (see [Mixer](#mixer)) |
| Arpeggiator | Arpeggiator |
| Ball Drop | Ball drop screen, an early prototype (see [Ball drop](#ball-drop-early-prototype)) |
| Drones | Drone screen (see [Drones](#drones)) |
| Progression | Chord progression editor |
| FM | 6-op FM operator editor for patch 276 (with `CONFIG_SYNTH_CUSTOM_FM`) - see [VOICE-BUILDERS.md](VOICE-BUILDERS.md#fm-custom-patch-276) |
| Wavetable | Wavetable builder for patch 288 (with `CONFIG_SYNTH_CUSTOM_WT`, default on) - see [VOICE-BUILDERS.md](VOICE-BUILDERS.md#custom-wavetable-patch-288) |
| Layer / Chords / Bounce / Prog Gen / FX / Settings / Projects / Wireless | Dive pages inside the menu (see below) |
| DEV | Developer screen (with `CONFIG_SYNTH_DEV_MENU`, default on): heap, per-core load, OOM count, status/drop bars, KS and ball drop tuning pages, a sequencer dump |

The first row of the menu, **Play** / **Stop**, is the transport toggle (the
same as `MY_BUTTON_0` hold); the menu stays open.

Overlay and screen precedence: [CONTROLS.md](CONTROLS.md#screen-and-overlay-precedence).

---

### Sequencer

The device boots to the sequencer with one drum layer (seeded with a
four-on-the-floor groove) and one melodic layer already running at 108 BPM.

Controls: [CONTROLS.md](CONTROLS.md#sequencer-screen-seq).

**Layers:**

- Up to 4 layers; layer 0 is always the drum layer (cannot be deleted).
- Add / remove melodic layers via menu items **Add Layer** / **Del Layer**.
- Each layer is 4 or 5 tracks x 16 or 32 steps. The Layer page's **Steps**
  row switches between the two; going to 32 copies the 16 steps into the
  second half. A 16-step and a 32-step layer stay in phase.
- A melodic layer plays one patch on all its tracks, or one per track with
  the Layer page's **Patch** scope set to TRACK; drum tracks each carry their
  own patch.

**Per-step popup** (`MY_BUTTON_SHIFT` + `MY_BUTTON_2` on a step): pitch
offset, probability, ratchet, every-Nth-loop and previous-step conditions,
velocity, nudge, ratchet taper and, on wavetable rows, a frame lock (FRM).
Fields, ranges and inputs:
[CONTROLS.md](CONTROLS.md#step-trig-popup).

**Per-track options (menu -> Layer):**

The Layer page carries the track selector, **Mute**, **Solo** (solo
overrides mute; a **ClrSolo** row appears while anything is soloed and
clears all solos), and for melodic
layers **Follow** (how the row follows the chord progression, see
[Chord progression](#chord-progression-prog-screen)), **Chord / Root / Type**
(the layer's manual chord, read-only while the global progression is
enabled) and, on a wavetable track, **Frame** (the frame its notes start on;
see [VOICE-BUILDERS.md](VOICE-BUILDERS.md#frame-position-frame-and-frm)).
On the drum layer with the PCM engine a **PCM** dive sets the track's sample
playback mode (one-shot or a loop mode).
`MY_BUTTON_SHIFT` + `MY_BUTTON_3` also opens the page on an **ARP** entry from
the arp screen (Level, Key, Mute, Solo, Unison, Gate, Glide; a soloed arp
plays alongside soloed rows), on a **DROP** or **SUB** entry from the ball
drop screen (the same rows, for the focused drop synth), on a **LIVE** entry
from the Wireless page (Level, Key, Unison, Glide for the BLE live-play
voice), and on a **DRONE** entry from the drone screen (the
Unison dive alone). Their Unison page
stacks detuned copies on that voice the way a melodic track's
does: Count copies dealt over the notes of a **Stack** (octave, sub, fifth,
power chord, chord tones or harmonics), each note spread by **Detune**,
with **Stereo**, **Spread**, **Shift**, **Blend** and a **Phase** row
(Fixed or Random start phases); rows and ranges in
[CONTROLS.md](CONTROLS.md). A track's repeat rate (play the first of every 1/2/4/8 loops; a
32-step layer's loop is two bars) is on the mixer's track rows, as the
RPT quick cell.

**Patch selection:**

`MY_BUTTON_1` hold + encoder cycles the patch list. This repo's
`sdkconfig.defaults` sets `CONFIG_SEQ_PATCH_BROWSE_FULL_RANGE=y`, which
walks the full numeric range below. With it off (the Kconfig default) the
list is a curated catalog: four DX7 voices (E.Piano 1, Piano 1, Syn-Lead 1, Flute 1), two
Junos (A18 Piano, B61 E.Piano with tremolo), the built-in piano, the seven
raw waves, the three bass presets, the five wavetables, the five FM voices,
the three additive voices, the app's wavetables and the custom wavetable.
Either way, entries for build options that are off are skipped:

| Range | Patches |
|---|---|
| 0-127 | Juno-106 bank |
| 128-255 | DX7 bank |
| 256 | Built-in piano |
| 257-263 | Raw waves: sine, saw down, saw up, pulse, triangle, noise, Karplus-Strong |
| 264-266 | Bass presets: sub-heavy detune, sine-reinforced acid/pluck, DX7-style |
| 267-271 | Wavetable banks (with `CONFIG_AMY_WAVETABLE`, default on) |
| 272-276 | FM Bass, FM E.Piano, FM Bell, FM Lead, FM Custom (with `CONFIG_SYNTH_CUSTOM_FM`) |
| 277-279 | Add Organ (8 harmonics), Add Bell (6 inharmonic partials), Add Custom (with `CONFIG_SYNTH_ADDITIVE`) |
| 280-287 | App wavetables: QuadSaw, QuadSawComb, SyncSweep, Drawbars; the remaining slots are empty and skipped |
| 288 | Custom wavetable, built on the device (with `CONFIG_SYNTH_CUSTOM_WT`) |

Add Custom currently plays the organ default; it has no editor screen yet.

**Scale quantizer:**

Enabled via menu item **Quant**. Changing **Scale** or **Root** re-snaps all
active melodic steps immediately - there is no undo. The arp picks its own
scale source with the **Q** field on the Arp screen (also the **Arp Q** row on
Prog Gen): **OWN** uses the arp's private scale (chromatic by default),
**GLOB** follows this quantizer, **CHRD** follows the playing progression
chord.

---

### Mixer

The first row is the transport row (**PLAY** while stopped, **STOP**
while playing; a click is the transport toggle), and the page opens on the
row below it. Then one row per sound source: master, the drum layer, each
melodic layer, the
arp, the drone, and the live voice and the clip slots while they exist,
then a **FADE** row that sets the fade length (1, 2, 4, 8, 16 or 32 bars,
default 4) and a **LINK** row that picks the active link group (A, B or
C). A layer row dives into its track rows. The ball drop synths have no
row. The bar is the fader position, 0-100;
the gain is the position squared (50 = -12 dB), and a track's gain is its
layer's times its own. MAST is the menu's **Volume** seen as a fader (100 =
unity; a volume above unity shows as 100).

The mixer's **M** is a soft mute: the source keeps playing at zero gain, so
notes and tails run on and an unmute comes back mid-note. The Layer page's
and the arp's own mutes stay separate and show as a lowercase `m`. The mixer
scales a synth's output after its voices and leaves every Level, envelope and
LFO setting as it is; an LFO tremolo keeps its depth under a lowered fader.
Faders and mutes are saved with the project.

The page has two modes. In LIST mode the encoder moves the cursor and its
click opens a layer row's track rows; Button 3 leaves them again. Button 2
switches the cursor row to PARAM mode (on a row with quick cells): the turn
then selects one of that row's cells, the click starts or stops editing it,
and the turn steps it while editing. PARAM mode stays inside the row until
Button 2 returns to LIST mode. In either mode SHIFT + turn sets the cursor
row's fader in 5 % steps (on the FADE row, the fade length; on the LINK
row, the active group), Button 1 toggles the mute, SHIFT + Button 1 puts
the row in the active link group or takes it out, and SHIFT + Button 2
fades the row. SHOULDER opens the menu's main list from anywhere on the
page.

Each source row also carries up to three **quick cells**, fixed settings
of the source per row kind, edited in PARAM mode; the title shows the
selected cell's name and the cell its value (outlined while selected,
filled while editing). Two cells show at a time: in PARAM mode they follow
the selection, so the ARP row scrolls to its third cell. They edit the same settings as the source's own page,
so a project saves them where that page's settings go.

| Row | Q1 | Q2 | Q3 |
|---|---|---|---|
| Melodic layer | CUT: every row's filter cutoff, one semitone per detent (rows at different cutoffs move by the same interval; 65-16000 Hz) | GAT: the layer gate, the Layer page's steps | - |
| Drum layer | SWG: layer swing, 2 % per detent | - | - |
| Track (in a layer's track rows) | RPT: repeat rate 1, 2, 4 or 8 loops: the row plays its first loop and is silent for the rest | - | - |
| ARP | OCT: octaves, 1-4 | GLD: glide, 0-100 ms in 5 ms steps | RPT: repeat rate 1, 2, 4 or 8; one loop is one bar, so at N the arp plays the first bar of every N |
| DRON | RT: root note | CUT: filter cutoff, one semitone per detent | PAT: gate pattern |
| LIVE | GLD: glide, 0-100 ms in 5 ms steps | CUT: filter cutoff, one semitone per detent | - |

MAST, the clips and FADE have none. CUT changes the stored
cutoff also while that filter is off.

SHIFT + `MY_BUTTON_2` fades the cursor row to silence over the FADE row's bar count,
starting on the next bar line (at once while the transport is stopped); a
second press fades it back to where it was. A second press before the fade has moved (while it waits for the
bar line) cuts the row to silence at once and fades it in from 0 to where
it was, so an intro needs no fade-out first; a third press puts it back. A press mid-fade turns the fade
around from where it is. The ramp follows the sequencer clock, so a tempo
change mid-fade keeps the bar count. A tick on the bar marks the target, and
turning the fader cancels the fade. On MAST it fades everything, clips and
effect tails included. The FADE length is saved with the project; a fade in
progress is not (the position is saved as it stands, with the level the row
fades back to).

A fade on a row in a link group fades every member of the group the same
way from the same bar line, each from its own level; a member already at
that end, or already heading there, is left alone. The group letter shows
at the right end of a member's bar. Mute, solo and the fader stay per row.
Links are saved with the project; a click on the LINK row clears them all.

While the transport plays, the header shows a `bar.16th` clock (`1.1` is
the first bar line after Play, the count-in before it reads `0.x`); with
the Settings page's **Phrase** set, it reads `phrase:bar.16th`.

Hint strip: `1:Mute 2:Param 3:Menu LB:Main`; `2:List` in PARAM mode and
`3:Back` in a layer's track rows. Controls: [CONTROLS.md](CONTROLS.md#mixer-screen).

---

### Menu - runtime parameters

| Item | Range |
|---|---|
| Play / Stop | the transport toggle, as `MY_BUTTON_0` hold; `Stop..` while a stop waits or fades (a click cancels it) |
| DEV | Developer screen (with `CONFIG_SYNTH_DEV_MENU`) |
| Layer | opens the active layer's page: first **Track**, the grid's selected track (turning it moves the cursor's row too), and the per-track level/key/follow/mute/solo it drives, then the layer-wide steps, swing, patch scope, gate/glide/groove and chord. **Level** is the row's volume, 0-100 % in 5 % steps (50 % = -6 dB); the arp, the ball drop synths and the live voice have a Level row on their own entry of the page, the drone sets its own with the envelope editor's AMP stop. **Key** (filter key tracking, 0-100 %, pivot = main menu Root in octave 4) moves the row's cutoff with the played note, 100 % one octave per octave; the filter's cutoff is then the cutoff at the pivot note. Melodic layers only. **Gate** from 10 to 100 % is a share of one step (drum layers start at 50 %, melodic at 92 %). Above that it is whole steps, `2 st` to `8 st`. `Hold` keeps the note until the row's next trig. At any setting a note ends at least one tick before the next active step on its row fires, even when that step's conditions keep it silent this loop. **Glide** (ms, AMY-native portamento) and **Groove** (0-100 % accent / humanize) are melodic only |
| Sequencer / Mixer / Arpeggiator / Ball Drop / Drones / Progression / FM / Wavetable | Switch mode screen |
| BPM | 40-300 |
| Quant | ON / OFF |
| Scale | Chromatic, Major (Ionian), Natural Minor, Dorian, Phrygian, Lydian, Mixolydian, Minor Pentatonic, Major Pentatonic, Harmonic Minor, Locrian, Whole Tone |
| Root | C ... B |
| Arp | ON / OFF |
| Drone | ON / OFF |
| Drum Bank | 808 (built-in, default) / 909 / Linn / MR12 / SynFX / Power / Perc / Misc - the Gamma9001 banks are listed while the `drums` partition is mounted; Synth (DX7/Juno patches) appears first when built with `CONFIG_SYNTH_DRUM_SYNTH_MODE` |
| Add Layer / Del Layer | add or remove a melodic layer |
| Chords | opens the chord preset bank (see below) |
| Bounce | opens the loop-bounce recorder, the clip players and the resampler |
| Prog Gen | opens the chord-progression generator |
| FX | opens the effects hub, one page per bus (see below) |
| Settings | opens the instrument-wide settings: Preset FX and the transport's stop and start behaviour (see below) |
| Projects | opens the project slots (see below) |
| Wireless | opens the BLE MIDI page (with `CONFIG_SYNTH_WIRELESS`) |
| Volume | 0-200 % (unity = 100 %) |

---

### Effects page (menu → FX)

The FX page is a hub with one row per AMY bus: **Bus 1 Main** (the melodic
rows, the arp, the live voice and the ball drop), **Bus 2 Drums**, **Bus 3
Drones** and **Bus 4 Clips** (the bounce clip players). The drums and the
drones render on bus 1 until their bus's **Split** row is ON; the clips
always have their own bus, so a bounce, which records every bus below it,
never records a clip. The hub shows ON or OFF for whether anything renders
on buses 2-4. A bus row opens that bus's page, with the rows in the order
of its effect chain. Levels step in 5 % increments; extended parameters
keep AMY's factory defaults until first edited.

| Item | Range |
|---|---|
| Split | ON / OFF on Bus 2 and Bus 3; read-only `home` on Bus 1 and `clips` on Bus 4 |
| Dist | stage set: OFF / CLIP / FOLD / C+F / CRSH / C+H / F+H / ALL (clip, fold, bitcrush and their combinations) |
| Dst Drive / Bits / Rate / Mix | pre-gain 1-16, bit depth 1-24, sample-rate divisor 1-64, wet/dry 0-100 % |
| EQ Low / Mid / High | -15 to +15 dB (1 dB steps) |
| Chorus | 0-100 % level, plus Rate 0.05-10 Hz, Depth 0-100 %, Delay 16-512 samples |
| Echo | 0-100 % level, plus Fbk 0-99 %, Mode Sync/Free, Note 4BAR to 1/32 incl. triplets (T) and dotted (D) in Sync (a note longer than 1365 ms shows `*` and plays at 1365 ms), Time 0-1365 ms in Free, Tone -99 to +99 |
| Reverb | 0-100 % level, plus Live 0-100 %, Damp 0-100 %, Xover 500-8000 Hz |
| Level | the bus's trim, 0-200 % |

The Preset FX guard is one setting for every bus, on the Settings page.

---

### Settings (menu → Settings)

| Item | Range |
|---|---|
| Preset FX | ON / OFF - see [Quirks](#non-obvious-quirks) |
| Stop | RING / CUT / CUT 1/4 / FADE - what Stop does (below) |
| Fade | 1/4, 1 BAR, 2 BAR, 4 BAR - the FADE stop's length |
| Start | TAILS / SILENT - what plays between Play and the first bar line |
| Phrase | OFF, 2, 4, 8, 16, 32 BAR - bars per phrase of the Mixer's header clock, display only |

**RING** is the plain stop: note-offs, and the tails ring out. **CUT**
stops at once, **CUT 1/4** on the next quarter note, and **FADE** fades the
sequenced sources out over the Fade length from the next quarter note. A
cut or a fade ends with every note on the sequenced synths silenced without
a release and the echo and reverb of their buses drained; the live voice is
left alone. Pressing Play/Stop again while a stop is waiting or fading
cancels it. While a loop bounce is armed or recording, Stop behaves as
RING.

Play starts the loops counted from the next bar line. With **TAILS** the
pre-roll before that bar line plays the end of every loop; with **SILENT**
nothing periodic sounds before it. All five settings are saved with the
project.

---

### Chord presets (menu → Chords)

An 8-slot bank of authored chords (root + type), separate from the Prog
screen's progression list. Clicking a slot loads it into an edit view with
**Root**, **Type** and **Clear** rows and auditions it live; changes commit
immediately and re-voice every melodic track that references that slot.

---

### Projects (menu → Projects)

One row per slot (32 by default, `CONFIG_SYNTH_PROJECT_MAX_SLOTS`) under a
storage-usage line. Each slot offers **Load**, **Save**, **Ren**, **Del** and
**Exit**; Save on a used slot needs a second click, so a stray click never
overwrites. Inputs: [CONTROLS.md](CONTROLS.md#projects-page). Results are
written into the row itself; a load that skipped a section saved in a
layout this build does not read reports `RESET <section>` (or
`RESET <n> SECT`), and that section comes back at its defaults. Load and
save run on the UI task, never on the input path; a click while one is
queued is ignored. A **Templates..** row above the slots lists the built-in
templates; loading one replaces the current project, and saving it into a
slot keeps your edits. The snapshot covers the whole session - see
[Project storage](#project-storage).

---

### Wireless - BLE MIDI in (menu → Wireless)

With `CONFIG_SYNTH_WIRELESS` the device runs a NimBLE peripheral exposing the
standard BLE-MIDI service under the name **Amysynth**, so any BLE-MIDI host
(a DAW's Bluetooth MIDI, a phone app, a hardware controller) can pair and
play it. Incoming note on/off (with velocity) drive a dedicated **live
voice** on its own synth slot, independent of the sequencer rows.
Control changes and program changes are routed by channel: 1 the live voice, 2
the arp, 3 the drone, 4-7 the layers in order, 10 the first drum layer, 16 the
row under the mixer cursor. CC 74 sets the cutoff, 71 the resonance, 73 / 75 / 72
the attack, decay and release, 5 the glide and 7 the mixer level (the only one a
drum layer takes); a program change loads patch CC 32 x 128 + program. Pitch bend
and aftertouch are received and ignored.

| Row | Meaning |
|---|---|
| BLE MIDI | ON / OFF - starts or stops the radio on demand (the BLE stack is only allocated while on; `NO RAM` if it cannot be) |
| Status | connected / advertising / off |
| Source | WAVE (raw waves, bass presets, wavetables) or PATCH (any catalog patch) |
| Patch | the live voice's patch |
| Glide | OFF or 1-100 ms portamento |

While the page is open, `MY_BUTTON_SHIFT` + `MY_BUTTON_1` opens the voice
editors bound to the live voice, so its envelopes, filter, LFO and
distortion are edited the same way as any track's.

---

### Loop bounce and clips (menu → Bounce)

The Bounce page records every bus but the clip bus, after its effects, into
one of two clip slots, which then loops in sync on its own synth so the
sources can be muted and their voices reused. The first rows set the next
bounce's shape: **Slot** (1 or 2, `used` or `empty`), **Max** (1, 2, 4, 8
or 16 bars), **Fmt** (Mono / Stereo), **Tail** (Off / Beat / Bar: the
ring-out folded into the loop head), **After** (Mute the source tracks, or
Clear their patterns for the next part) and a read-only **Mem** row with
the bounce's size and whether it fits.

A click on **Rec** arms the bounce while the transport plays and the slot is
empty (otherwise the row says `play first` or `slot used`): it reads
`Waiting` until the next boundary of the pattern period (the progression's
length while it is on, else the longest track loop, counted from the bar
line Play started on), so the clip begins on the pattern's first step; a
click while waiting cancels it. Recording shows `Rec <bars>/<max>`; a
click stops it at the next pattern-period boundary (`End`), so a clip is
always a whole number of periods. Then `Tail` while the ring-out is folded
in, and `Done`. The commit turns the arp, the drone and the ball drop off
and mutes or clears the tracks per After. **Cancel** aborts a bounce in
progress, and **Undo bounce** takes back the last commit and drops its clip
(one level, gone after a project load, no effect while a bounce runs). After
a Mute it unmutes the tracks and turns the arp, the drone and the ball drop
back on; edits made since stay. After a Clear it brings back the whole part as
it was bounced - layers, arp, drone, ball drop, progression, their FX and
faders - and replaces what was written since.

Each clip slot has four rows: **Clip n** (Play / Mute), **Clip n Lvl**
(0-100 %, the slot's, kept across a clear), **Clip n Tempo** (Stretch keeps
the pitch at another tempo, Vari lets it follow the rate) and **Clip n Clr**.
A loaded clip also gets a row on the Mixer. The shape and the slot settings
are saved with the project; the clip audio is not, so a power cycle leaves
the slots empty. A project load keeps the loaded clips.

---

### Resampler (menu → Bounce → Sample)

Select a drum track on the grid, then click **Sample** on the Bounce page
once per stage: the state machine steps IDLE → ARMED → RECORDING → READY,
and the row shows the stage and the recording progress. While recording, the
firmware captures **1.5 s of its own final mix** (everything currently
playing, folded to mono) into a PCM preset, which is then assigned to the
selected drum track - instant resampling for building evolving loops.
**Smp Cancel** aborts at any stage. There is one recording slot: a new
capture replaces the previous one on every track that used it, and it lives
in RAM only (it does not survive a power cycle).

---

### Arpeggiator

The arp runs on its own dedicated synth slot, independent of the sequencer's
layers. It schedules repeating AMY events that are always in sync with the
sequencer's BPM and quantizes to its own scale / root, the global one, or
the playing progression chord, per the Arp screen's **Q** field.

Controls: [CONTROLS.md](CONTROLS.md#arp-screen).

**Fields (cursor order):** Enable → Mode (UP / DOWN / SLOT) → Oct (1-4) →
Rate (4BAR · 2BAR · 1/1 · 1/2 · 1/4 · 1/8 · 1/16 · 1/32, triplets 1/2T to
1/32T, dotted 1/2D to 1/32D, all tempo-locked) → Gate % (10-100 %) → Porta (0-100 ms
glide) → Q (OWN / GLOB / CHRD scale source) → Note slots 0-7.

Note slots store raw chromatic MIDI pitches; turning below the range clears
the slot. In **SLOT** direction the pattern plays the slots in their written
order, and an empty slot can be turned down once more into a **REST**, which
holds silence for its step (UP/DOWN skip rests entirely). All quantization to
the arp's scale/root happens at playback, so editing a slot never
permanently absorbs a quantized pitch.

The arp is a normal patch voice like a sequencer row (any catalog patch,
`MY_BUTTON_1` hold to cycle); the voice editors apply on top of it. Its
Level, Key, Mute, Solo, Unison, Gate and Glide are on the Layer page's ARP
entry (`MY_BUTTON_SHIFT` + `MY_BUTTON_3`), `MY_BUTTON_SHIFT` + `MY_BUTTON_0`
toggles its solo, and its repeat rate (the first bar of every 1, 2, 4 or 8)
is the RPT quick cell on the Mixer's ARP row.

**Quantization source (Arp screen -> Q, also Prog Gen -> Arp Q).** The
field sits between Porta and the note slots, shows `Q:OWN`, `Q:GLOB` or
`Q:CHRD`, and cycles in that order. **OWN** uses the arp's private scale,
whatever the global quantizer or the chord progression does. At the Kconfig
default it is Chromatic, which makes OWN the "no snapping" setting: slots
play exactly the pitches you wrote. The private scale has no editor on the
device (`CONFIG_SEQ_ARP_DEFAULT_SCALE` sets it; a loaded project restores
its own).
**GLOB** snaps the arp to the menu's Quant / Scale / Root like the grid; with
Quant off the slots play unsnapped. **CHRD** snaps to the progression chord
the melodic rows are playing (its root, with the chord type mapped to a
scale), and behaves as GLOB while no progression chord is applied. CHRD is
the boot default.

Kconfig defaults at boot: disabled, chromatic, root E2, gate 75 %, 1 octave,
patch 138 (DX7 E.Piano 1); this repo's `sdkconfig.defaults` overrides them to
gate 50 %, 2 octaves, patch 1 and private scale 5 (Lydian). The scale source
starts on CHRD, which is fixed in code and has no Kconfig option. The arp produces no sound until enabled **and**
at least one slot is filled.

---

### Drones

A drone instrument on its own pair of synth slots (chord carrier + sine
sub), with its own ON/OFF row in the menu (**Drone**). It is independent of
the sequencer grid; it follows the chord progression only as its FOLLOW row
says, and timing derives from the same AMY musical clock. `Drones` in the
menu opens its screen. Controls: [CONTROLS.md](CONTROLS.md#drone-screen);
`MY_BUTTON_SHIFT` + `MY_BUTTON_1` opens its envelope, filter, LFO and
distortion editors, and `MY_BUTTON_SHIFT` + `MY_BUTTON_3` the Layer page's
entry for it, whose Unison dive stacks copies on the chord (the sub stays a
single sine).

| Parameter | Range / notes |
|---|---|
| DRONE | ON / OFF |
| STUTTER | ON / OFF - the gate; off holds LEVEL and the gate rows wait |
| PATCH | patch-list entry by name (raw waves, wavetables, Juno, DX7, bass, FM, additive; no piano, noise or KS); the chord keeps as many tones as the patch's voices fit |
| ROOT | C1-C5 (chromatic; shifts the entire voicing) |
| CHORD | one of the fifteen chord types, or OFF (the root alone, the default); carrier capped at 5 voices |
| FOLLOW | OFF / ROOT / CHORD - chord progression follow |
| LEVEL | 0.0-1.0 - gate on level |
| DUCK | 0.0-1.0 - gate off level, 0 to 40 dB below LEVEL |
| RATE | the arp's Rate divisions, tempo-locked |
| GATE | 0.05-0.95 - open time per step |
| SWING | 0-66 % |
| PATTERN | FULL (all 8), FOUR (4-on-the-floor), OFFBT (upbeats), GALOP (short-short-long), DUB (dub push); 8-step masks against stutter subdivisions, drawn as step cells |
| BLIP | 0.0-1.0 cutoff-zap intensity at each open step |
| SUB | ON / OFF - sine voice below the root, gated with the chord |
| SUB INT | -1 to -36 semitones below chord root |

The gate and the filter act on the patch's head osc (osc 0 of a raw wave, the
Juno VCA, the DX7 and FM ALGO osc, the additive parent; both oscs of a bass
preset, keeping its balance), so they work the same on every entry; the
gate's LEVEL replaces the patch's own head level. The filter sweep is the LFO's
FILTER target: a fresh drone starts on an LPF24 at 1100 Hz swept +/-1 octave
by a 4-bar sine, and the LFO editor shows the swept range in Hz.

### Ball drop (early prototype)

> **Work in progress.** Ball drop is a very early prototype. Controls,
> defaults and the saved data can change between builds, and parts of it are
> unfinished (list at the end of this section). A project saved with ball
> drop may load without its field in a later build.

Menu → Ball Drop opens a field of 15 x 8 cells. A spawner at the top of
column 7, the center, releases a ball once per rate step. Balls fall, bounce off the
segments you place (up to 16) and play the DROP synth on each hit, at a
pitch set by the segment's row and a velocity set by the impact speed. A
ball that crosses a jackpot cell plays the SUB synth at its own root. The
loop is simulated from a seed and repeats until an edit or a reroll changes
it; a frozen seed ignores rerolls.

Segments are plain, split (a share of the balls leaves left, the rest
right) or damp (the ball ends there). Each segment can carry a pitch offset
and a velocity adjustment, set in a popup on SHIFT + Button 2. The header
sets on/off, the focused synth with its patch and root, the scale (the
global one, the progression chord's, or one of the drop's own), loop
length, seed, rate, step (scale degrees per row) and bounce (how much speed
a ball keeps per bounce). Each synth has its own patch, voice editors and
Layer page entry (Level, Key, Mute, Solo, Unison, Gate, Glide). The
gestures are in [CONTROLS.md](CONTROLS.md#ball-drop-screen).

Unfinished:

- Per-segment parameters stop at pitch offset and velocity.
- The impact voice count (DEV → Ball drop → Voices) is a tuning row with an
  undecided default. With pitch offsets, more distinct pitches than voices
  cut each other.
- A field busier than the loop's note budget loses its softest hits.

---

### Chord progression (Prog screen)

The Prog screen (menu → Progression) holds a list of up to 8 chord entries.
When the progression is enabled it auto-advances through them as the
sequencer plays and puts every melodic layer in chord mode; each melodic row
then follows it by its Layer page **Follow** setting: CHORD (the default)
voices the row onto the live chord, ROOT keeps the row's scale line and
moves it by the nearest interval to each chord's root, OFF ignores the
progression. The arp follows
it while its Q field is on CHRD, and each drone as its FOLLOW row says. The
row after the entries, **INST** / **BAR**, sets whether a chord change from
an edit applies at once or waits for the next bar line while playing.

Each entry has three fields, cycled by the encoder click while editing:

| Field | Options |
|---|---|
| Root | C, C#, D, D#, E, F, F#, G, G#, A, A#, B |
| Chord type | Maj, Min, Maj7, Min7, 7, Sus2, Sus4, Dim, Aug, Min9, Maj9, 6, Min6, 9, m7b5 |
| Duration | 1, 2, 3, 4, 8, or 16 bars |

Controls: [CONTROLS.md](CONTROLS.md#prog-screen).

**Manual chord.** With the progression off, a melodic layer's **Chord /
Root / Type** rows on the Layer page (menu -> Layer) put that layer in chord
mode on a chord set by hand. While the progression is enabled those rows are
locked out and read `(prog)`. The progression is part of the project
snapshot.

---

### Non-obvious quirks

**Preset FX overwrites your EQ and Chorus on every patch load.** AMY's built-in
Juno patch strings encode global `eq` and `chorus` commands that fire every time
a patch is loaded. With **Preset FX = OFF** (default), the firmware immediately
reasserts your cached FX settings after each load, so patches are "timbre only."
With **Preset FX = ON**, each patch load re-applies whatever FX settings that
preset embeds - across all layers and instruments simultaneously. The
setting is on the Settings page.

**Scale changes are live and non-destructive only on the grid.** Changing the
global scale or root in the menu re-snaps all active melodic step pitches on the
next sequencer tick. The stored pitches are updated in place - there is no undo.

**The arp and drone can ignore the global quantizer.** With the Arp
screen's Q field on OWN the arp snaps its slots to its private scale
(Chromatic at the Kconfig default) whatever the menu's Quant / Scale / Root or the chord
progression say; on CHRD it follows the progression chord in place of the
global scale. The drone plays its own ROOT and CHORD unless its FOLLOW
row (OFF by default) takes the progression's.

**`MY_BUTTON_1` and `MY_BUTTON_2` change role per context.** Outside editors
they are hold-gesture triggers (patch / pitch). In the envelope editor they
become curve-type cycle (`MY_BUTTON_1`) and sub-mode cycle (`MY_BUTTON_2`); in
the filter editor `MY_BUTTON_1` is the enable toggle; in the LFO editor they
turn the shown LFO on or off and open or collapse LFO2; on the Prog screen they
are entry delete / entry append; on the Mixer they are mute and LIST / PARAM
mode; on the ball drop screen their taps switch the focused synth and place a
jackpot cell; on the FM screen they are link and operator mute; on the WT
screen keyframe copy and reset; in a project rename they are save / discard.

**All oscillators share a fixed pool of 250.** Melodic layers, the arp, drum
tracks, the drone, the ball drop and the live voice all draw from a single pool. Heavy
polyphonic patches across many layers can exhaust it and cause voice-stealing.

**Layer cycling resets the grid cursor.** `MY_BUTTON_0` single-click cycles
layers but always resets the cursor to track 0, step 0, and closes an open
Step Trig popup.

---

## Voice editors

Four modal editors - envelope, filter, LFO, distortion - reachable from any
instrument screen with `MY_BUTTON_SHIFT` + `MY_BUTTON_1` and cycled with
`MY_BUTTON_3` (EG0, EG1, Filter, LFO1, LFO2 while open, DIST). They bind to whichever
instrument opened them (a melodic row, the arp, the drone, either ball
drop synth, or the BLE live voice) and audition every change live. Inputs:
[CONTROLS.md](CONTROLS.md#adsr-graph-editor).

On a melodic row the editors read and write either the row's own voice
settings or the layer's shared set, whichever the row is following
(`MY_BUTTON_SHIFT` + `MY_BUTTON_3` flips the row between the two;
`MY_BUTTON_SHIFT` + `MY_BUTTON_2` hands the open tab back to the patch). The
header badge shows which is sounding for that tab: `>T` / `>L` when the
committed track / layer copy sounds, `PT` / `PL` when the patch still owns
it. A tab only takes over from the patch once you change something in it;
cycling through untouched tabs commits nothing. Semantics:
[ENGINE-SEMANTICS.md](components/synth_core/ENGINE-SEMANTICS.md#voice-blocks-and-deferred-authority).

### Envelope (ADSR) editor

Press `MY_BUTTON_SHIFT` + `MY_BUTTON_1` from the sequencer, arp, ball drop,
drone or wireless screen to open the graphical envelope editor, bound to
whichever instrument opened it.

Controls: [CONTROLS.md](CONTROLS.md#adsr-graph-editor).

Each voice carries **two envelopes**: EG0 shapes amplitude; EG1 is free for
modulation and is what the custom bass presets use to sweep their filter.
Both are edited on the same graph; the first `MY_BUTTON_3` from EG0 opens
the EG1 page. `MY_BUTTON_2` steps through the page's sub-modes: the
amplitude trim (live voice and drone), the layer swing (a melodic row's EG0
page, while the row reads the layer block), then one routing depth per
target - **PIT**, **CUT**, **DRV**, **MIX**, and **SCN** on a wavetable
patch - for how far the shown envelope moves pitch, cutoff, distortion drive
and mix, or the wavetable position. The EG1 page starts on the targets, and
`MY_BUTTON_SHOULDER` flips the sign of the depth on screen.

**Curve types.** Every envelope has one of four shapes, cycled with
`MY_BUTTON_1` and previewed live: **NORMAL** (AMY's default), **LINEAR**,
**DX7** (the DX7's attack curve - what makes FM modulator envelopes sound
right) and **TRUE EXP**. Switching rescales the points so the perceived
duration stays the same; the name flashes on screen for a second.

**Points:** Attack peak → Sustain level → Release end. Decay time is
auto-derived from attack time and sustain level - it is not a separately
draggable point.

A committed envelope persists across patch changes; an unedited row always
follows the patch's own envelope (see
[deferred authority](components/synth_core/ENGINE-SEMANTICS.md#voice-blocks-and-deferred-authority)).

Time range auto-switches between SHORT (0-2 s) and LONG (0-15 s,
log-squashed) based on total envelope length. The transition has hysteresis
(>= 2000 ms switches to LONG; <= 1700 ms switches back).

---

### Filter editor

`MY_BUTTON_3` from the EG1 page.

**Parameters:** cutoff (20 Hz-16 kHz, log-scaled, one semitone per detent),
resonance (Q 0.51-8.0), type (LPF24 / LPF / PHASR / NOTCH / HPF / BPF, in
encoder order), enable (`MY_BUTTON_1` is an instant enable toggle). On a
Karplus-Strong patch two fields appear between Q and type: **FB**, the
string's feedback (decay), 0-100 %, independent of the biquad, and **DT**,
the pluck's duty, 0-1.

**The response plot is live.** The screen plots the frequency response of
the current settings, and while the editor is open the render task taps
AMY's actual per-block modulated cutoff for the bound voices, so the curve
and cursor move as EG1 sweeps and filter LFOs act on it - you see what the
filter is doing, not just what was typed. The band holds its last value for
about two seconds through silences (slow sweeps advance mostly between
notes) and freezes while a value is being typed. This is
`CONFIG_FILTER_SCOPE` (default on) and costs the render loop one load and
one branch per block when the editor is closed.

---

### LFO editor

`MY_BUTTON_3` from the filter editor. The LFO runs on a shared AMY LFO
synth (see [Architecture notes](#architecture-notes)), so it is evaluated
per audio block on every patch family with a target map; where none can be
had (the pool is full, or the piano and additive voices, which have no map)
LFO1 is re-sent as a 20 Hz staircase - same numbers and law, coarser
stepping
([ENGINE-SEMANTICS.md](components/synth_core/ENGINE-SEMANTICS.md#lfo-native-carrier-vs-software-stepper)).

**Two LFOs.** Every voice has a second LFO. It starts collapsed:
`MY_BUTTON_2` on the LFO1 page opens it as an LFO2 page after LFO1, with the
same rows, and collapses it again; `MY_BUTTON_1` turns the shown LFO on or
off. Each target belongs to one of the two LFOs, and checking a target the
other one drives moves it. On a Juno or DX7 patch an open LFO2 takes the
slot the patch's own LFO uses, also while it is off; collapsing it gives
the patch LFO back. LFO2 has no staircase fallback, and both LFOs are saved
with the project. Inputs: [CONTROLS.md](CONTROLS.md#lfo-editor).

**Fields:** target checklist, wave (Sine / Triangle / Saw up / Saw down /
Square / Random sample-and-hold), rate, depth (0-100 %), filter octave
range, the three WOBBLE rows, enable.

**Rates**, all tempo-locked: 16BAR and 8BAR (LFO rate only), then the arp's
Rate divisions (4BAR to 1/32, triplets, dotted).

**Targets** are one checklist that scrolls five rows at a time:
**Filter / Amp / Pitch / Pan / Scan / Drive / Mix** (Drive and Mix are the
distortion pre-gain and wet/dry, active only when the voice has a distortion
stage set). **Scan** sweeps the wavetable cycle position on wavetable patches
(and pulse width on PULSE).

**How depth maps to each target.** Depth is one 0-100 % knob, but what 100 %
*means* is per-target, and splits two ways by the parameter's natural unit:

- **Interval targets (multiplicative) - Pitch, Drive.** Depth swings a fixed
  musical interval *around the current value*, so the audible size scales with
  the value you set. Pitch is anchored at one semitone per 100 %. Drive is
  denominated in octaves of pre-gain: full depth swings +-2 octaves (x4 / /4)
  around the committed drive - subtle on a low drive, dramatic on a high one.
- **Amp dips only.** Depth sets how far the tremolo falls below the note's
  own level: 100 % is a 30 dB dip, 25 % about 7.5 dB. The loud half of the
  cycle sits at the unmodulated level, so an Amp LFO never makes a row louder
  than it is without one. On the staircase the dip is linear, from the
  note's level down to 1 - depth of it, applied as a factor on the synth's
  level so each osc keeps its own authored level.
- **Offset targets (additive) - Pan, Scan, Mix.** Depth swings a fixed
  *absolute* amount that does not scale with the current value, then clamps to
  the legal range. Mix at full depth swings +-0.5 of the 0-1 wet/dry range; set
  near 0 % or 100 % it clips against the end, so one half of the LFO cycle
  flattens.
- **Filter is the exception.** Its sweep *width* is the **Flt** octave-range
  field (0.25-4 octaves in quarter-octave steps), not the depth knob - turning
  depth up does nothing to a filter sweep once a range is set.

**WOBBLE** is a second LFO on the first one's own depth or rate - the
"wobble" of a dubstep bass, or a slow drift on a pad. **WRt** picks its
rate from the same tempo-locked list, **WDp** its depth (OFF, 1-9 dB; shown
in octaves of rate swing in RATE mode), **WMd** what it reaches: Dep+Rt,
Dep or Rate. The rows are struck through on voices whose LFO is the 20 Hz
staircase, which has no wobble.

---

### Distortion editor

`MY_BUTTON_3` from the LFO editor. A per-voice distortion stage in front of
the filter, with the same parameter set as the bus stage on each FX bus
page: stage set (OFF / CLIP / FOLD / C+F / CRSH / C+H / F+H / ALL), drive
1-16, bits 1-24, rate 1-64, mix 0-100 %. The screen sketches the shaping
curve for the current stage set and drive as a visual hint - at 128x64 it
shows the character of the setting (soft clip, fold-back, step size), not an
accurate transfer function, and extreme settings turn it into noise; trust
your ears here. Every change auditions live on the bound instrument. Commit, cancel and the
voice-block source flip work as in the other editors.

## Voice builders

Two patches are authored on the device rather than picked from a bank: the
6-operator FM Custom voice (patch 276, **Menu -> FM**) and the
custom wavetable (patch 288, **Menu -> Wavetable**). Each is one voice
shared by every row and the arp that plays it, and edits are heard live.
Both are saved with the project (the FM operator mutes excepted). User guide
and implementation: [VOICE-BUILDERS.md](VOICE-BUILDERS.md). Controls:
[CONTROLS.md](CONTROLS.md#fm-screen) and [CONTROLS.md](CONTROLS.md#wt-screen).

---

## Documentation

- [RUNTIME-ARCHITECTURE.md](RUNTIME-ARCHITECTURE.md) - tasks, cores, clocks: the render loop, per-block sequencer tick, USB ring
- [CONTROLS.md](CONTROLS.md) - the control scheme of every screen, overlay and editor
- [ENGINE-SEMANTICS.md](components/synth_core/ENGINE-SEMANTICS.md) - app conventions over AMY: native vs software LFO, voice blocks, editor preview
- [UNISON.md](components/synth_core/UNISON.md) - unison: the Stack modes, detune, phase and stereo on top of the engine's per-osc cluster
- [SEQUENCER-ARCHITECTURE.md](SEQUENCER-ARCHITECTURE.md) - sequencer core, layers, tags, timing
- [ARP-ARCHITECTURE.md](components/synth_core/ARP-ARCHITECTURE.md) - the standalone arpeggiator
- [DRONE.md](components/synth_core/custompatches/DRONE.md) - the drone (voice model, chords, tempo sync)
- [VOICE-BUILDERS.md](VOICE-BUILDERS.md) - the FM and wavetable builders: user guide and implementation
- [AMY-EDITS.md](AMY-EDITS.md) - local patches to the vendored AMY engine
- [UAC-EDITS.md](UAC-EDITS.md) - local patches to the vendored USB audio class driver
- Per-component READMEs under `components/`

## Building

ESP-IDF 6.1 with the `esp32s3` target. Source the IDF environment, then:

```sh
idf.py set-target esp32s3
idf.py build
idf.py flash monitor
```

`sdkconfig.defaults` carries the project configuration (48 kHz UAC, PSRAM
XIP, LTO, the custom partition table). The Gamma9001 drum blob
(`components/amy/drums.bin`, built from the AMY sample library and shipped in
the repo) goes to the `drums` partition with `idf.py drums-flash`, once and
again only after it changes; the normal `flash` target leaves it alone. With a
blank partition the firmware boots with the 808 bank only. Flashing over USB from a Windows host uses USBIPD passthrough.

## Project context

This is a self-directed learning project for getting deeper into embedded audio
and real-time firmware. The interesting problems it has run into so far:

- coordinating timing-sensitive work (audio rendering, the sequencer tick, and
  UI refresh) across two cores without glitches
- making a constrained USB/audio pipeline behave (buffering, drop-vs-block
  trade-offs, sample-rate correctness), down to fixes in the vendored UAC
  driver and TinyUSB's endpoint handling
- surviving allocation failure on a part with ~100 KB of internal RAM free,
  and getting that resilience merged into the engine upstream
- learning AMY's voice/patch/envelope model well enough to extend it - the arp,
  drone, voice builders, live BLE voice and resampler are built entirely
  on its public event API
- fitting a usable UI on a 128x64 display with one encoder and a few buttons,
  including editors that show what the engine is actually doing (the live
  filter scope) rather than only what was typed
- keeping a clean line between project code and vendored dependencies, patching
  upstream only for confirmed bugs and tracking those edits in `AMY-EDITS.md`
  and `UAC-EDITS.md`


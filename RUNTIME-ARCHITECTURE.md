# Runtime Architecture - Tasks, Cores, Clocks

How the firmware is scheduled: which tasks exist, where they are pinned, what
clocks pace them, and how a rendered audio block travels from the DSP core to
the USB host. Feature-level design lives in the companion docs
([SEQUENCER-ARCHITECTURE.md](SEQUENCER-ARCHITECTURE.md),
[ARP-ARCHITECTURE.md](components/synth_core/ARP-ARCHITECTURE.md),
[DRONE.md](components/synth_core/custompatches/DRONE.md)); this one covers the
runtime skeleton they all sit on.

Kernel context: ESP-IDF FreeRTOS (the IDF dual-core kernel, not the Amazon SMP
kernel), 1000 Hz tick, and every task in the firmware is pinned to a core -
bound multiprocessing, no migration.

## System overview

```mermaid
flowchart TD
    subgraph Core1["Core 1 (audio, isolated)"]
        A["GPTimer ISR<br/>render_clock_on_alarm<br/>every 5333.325 us"] -->|task notify| B["amy_usb_render_task (prio 22)"]
        B --> C["amy_update()"]
        C --> S1["amy_execute_deltas()"]
        S1 --> S2["sequencer tick service<br/>0..n ticks per block"]
        S1 --> S3["due deltas play"]
        S3 --> N["amy_render() + amy_fill_buffer()<br/>all DSP, synchronous"]
        N --> PB["post-block render ticks<br/>sampler, loop bounce, drum cache"]
        PB --> D["usb_audio_write_from_render_task()"]
    end
    subgraph Core0["Core 0 (everything else)"]
        F["synth_ui_task (prio 5, 10 ms wake, 50 ms frame)<br/>arp/drop/drone/LFO/progression + OLED"]
        G["encoder_task (prio 5, 50 Hz)"]
        H["button_handler_task (prio 5)"]
        P["amy_ingest_task (prio 5)<br/>AMY event pump"]
        I["usb_mic_task (prio 9)<br/>UAC ring consumer"]
        J["TinyUSB device task (prio 9)<br/>UAC device stack"]
        X["uart0_rx (prio 3)<br/>project transfer + harness lines"]
        K["status_led (prio 2)<br/>Core-1 load indicator"]
        M["app_main (prio 1, 5 s)<br/>heartbeat + diag reports"]
    end
    D --> R["64 KB SPSC ring (PSRAM)"]
    R -->|producer C1, consumer C0| I
    I --> J
    F -->|amy_event| P
    G --> P
    H --> P
    P -->|"applied by amy_add_event()"| C
```

Core 1 does exactly one thing: render one 256-sample block per timer tick and
push it into the ring - and "render one block" includes the sequencer, whose
tick service is the first thing `amy_update()` runs, on this task, before any
DSP. Core 0 owns UI, input, AMY event ingest, and USB egress; it has no part in
the audio or sequencer clock. Events reach AMY through the `amy_ingest_task`
FIFO (`amy_helpers.h`), so a send from a Core-0 task is applied later, not
inline.

## Tasks

| Task | Name | Stack | Prio | Core | Role |
|---|---|---:|---:|---:|---|
| `amy_usb_render_task` (`main/main.c`) | `amy_render` | 8192 | **22** | **1** | Master render loop: wait for the GPTimer notify, `amy_update()` (sequencer tick + all DSP), write to the USB ring. |
| `synth_ui_task` (`components/synth_core/synth_ui/`) | `seq_ui` | 8192 | 5 | 0 | OLED UI: wakes every 10 ms (`SYNTH_UI_SLICE_MS`); every fifth wake is the 50 ms frame that runs the engine services and the render gate, the other wakes render only when the playhead step moved; at most one display flush per render. Services listed under Periodic services below. |
| `encoder_task` (`main/main.c`) | `encoder_task` | 8192 | 5 | 0 | Rotary-encoder poll at 50 Hz; routes detents by active view. |
| `button_handler_task` (`main/main.c`) | `button_task` | 8192 | 5 | 0 | Blocks on the button event queue; runs the full button dispatch (see SEQUENCER-ARCHITECTURE.md, Button Mapping). |
| `amy_ingest_task` (`components/synth_core/amy_helpers.c`) | `amy_ingest` | 8192 | 5 | 0 | AMY event pump: drains queued `amy_event`s into `amy_add_event()` off the render path, urgent decorated-step trig jobs first. |
| `deferred_startup_task` (`main/main.c`) | `encoder_init_task` | 2048 | 5 | 0 | One-shot bring-up: encoder hardware, status LED, post-init heap report; self-deletes. |
| `usb_mic_task` (`components/usb_device_uac/`, vendored) | `usb_mic_task` | 4096 | **9** | 0 | Ring consumer; feeds the USB mic endpoint. |
| `tusb_device_task` (`components/usb_device_uac/`, vendored) | `TinyUSB` | 4096 | **9** | 0 | TinyUSB device stack: enumeration, control transfers, endpoint servicing. |
| `reader_task` (`components/project_xfer/project_xfer_uart.c`) | `uart0_rx` | 6144 | 3 | 0 | UART0 line reader: `P>` lines go to the project-transfer protocol (`project_xfer.c`), every other line to the serial harness (`CONFIG_DEV_SERIAL_HARNESS`; dropped when it is off). A received project file is handed to `synth_ui_task` for the flash write. |
| `status_led` (`components/status_led/`) | `status_led` | 3072 | **2** | 0 | Onboard WS2812 showing Core-1 render load (see the component README). |
| `app_main` (IDF main task, `main/main.c`) | `main` | 8192 | 1 | 0 | Boot glue, then the idle loop: a heartbeat log line and `diag_report_all()` every `diag_report_interval_ms()` (5 s unless a profiling option sets its own period). Never returns. |

Priorities in one picture. The two cores schedule independently, and the render
task is the only task on Core 1 - no Core-0 priority, however high, can preempt
it. Core 0 then runs its own ladder: the system `esp_timer` task at 22 (it
delivers the button callbacks), the two USB tasks at 9, the application pool
at 5, the UART0 reader at 3, the status LED at 2, and the IDF main task at 1.
USB egress therefore outranks everything interactive, which is what keeps the
mic endpoint fed while the UI is busy. The serial harness has no task of its
own; its command lines run on the UART0 reader.

```mermaid
flowchart TD
    subgraph C1["Core 1 - one task, priority 22"]
        R["amy_usb_render_task<br/>never preempted by Core 0"]
    end
    subgraph C0["Core 0 - priority ladder, highest first"]
        T["esp_timer (22)<br/>button callback delivery"]
        U["TinyUSB + usb_mic_task (9)<br/>USB device stack and ring consumer"]
        P["application pool (5)<br/>synth_ui_task, encoder_task,<br/>button_handler_task, amy_ingest_task,<br/>deferred_startup_task (one-shot)"]
        X["uart0_rx (3)<br/>project transfer + harness lines"]
        LED["status_led (2)"]
        M["IDF main task (1)"]
        T ~~~ U
        U ~~~ P
        P ~~~ X
        X ~~~ LED
        LED ~~~ M
    end
```

Button callbacks never run UI logic in callback context: the
`iot_button` component delivers events on the system `esp_timer` task, where a
thin shim only enqueues them; `button_handler_task` does the actual dispatch.

## Render clock - GPTimer

`main/render_clock.c` owns a single GPTimer configured for a 40 MHz resolution
(1 tick = 25 ns) with an auto-reload alarm of 213,333 ticks = 5333.325 us -
one 256-sample block at 48 kHz. The ISR is `IRAM_ATTR` and does nothing but
`vTaskNotifyGiveFromISR` to the render task; the timer is started from inside
the render task so the ISR registers on Core 1.

Two properties are deliberate and worth knowing before touching this code:

- **The granted resolution is read back, never assumed.** The GPTimer prescaler
  is a truncating integer divider of the 80 MHz APB clock, so only exact
  divisors are granted as requested. An earlier revision requested 3 MHz, which
  silently truncates to a prescale of 26 (3,076,923 Hz) - the render clock and
  therefore the sequencer tempo ran 2.56 % fast. The code now derives the alarm
  period from `gptimer_get_resolution()`'s answer, so a non-exact request
  becomes a visible error instead of a silent detune.
- **Strict 1:1 pacing.** If `render_clock_wait_elapsed_periods()` reports more than one elapsed
  tick (the previous block overran), the loop still renders exactly one block
  and only counts the overrun. There is no catch-up backlog, so AMY's block
  counter - and everything slaved to it, including sequencer tempo - stays
  locked to real time; the USB ring absorbs the jitter.

```mermaid
sequenceDiagram
    participant ISR as GPTimer ISR
    participant Task as amy_usb_render_task (Core 1)
    participant AMY as amy_update()
    participant Ring as 64 KB SPSC ring (PSRAM)

    ISR->>Task: vTaskNotifyGiveFromISR
    Task->>Task: render_clock_wait_elapsed_periods() returns
    Task->>AMY: amy_update()
    AMY-->>Task: one 256-sample block
    Task->>Ring: usb_audio_write_from_render_task()
```

An opt-in alternative backend (`CONFIG_RENDER_CLOCK_I2S_ENABLE`) paces the same
seam with I2S DMA backpressure instead of a GPTimer; the GPTimer path is the
proven default.

## Sequencer clock - per block, on the render task

There is no sequencer timer. AMY's sequencer (vendored; version in `AMY-EDITS.md`) advances
inside `amy_execute_deltas()`, which `amy_update()` runs at the top of every
block - on the render task, Core 1. Each call compares the sample-derived
clock against a 64-bit next-tick accumulator and issues however many 48-PPQ
ticks have come due (usually 0 or 1; the block period is finer than one tick
up to roughly 234 BPM):

```mermaid
sequenceDiagram
    participant Task as amy_usb_render_task (Core 1)
    participant Ex as amy_execute_deltas()
    participant Seq as sequencer tick service
    participant App as app tick hook

    Note over Task: one GPTimer notify = one block
    Task->>Ex: amy_update()
    Ex->>Seq: sequencer_check_and_fill()
    loop while sample clock >= next tick time
        Seq->>Seq: fire due sequence entries<br/>(parse stored wire messages)
        Seq->>App: external sequencer hook
        Note over App: sequencer_core_on_render_tick()<br/>ratchets, probability, cond-trig
    end
    Ex->>Ex: play this block's due deltas
    Ex-->>Task: amy_render() -> block out
```

Consequences of this shape:

- **Tempo cannot drift against the audio.** The tick gate reads a clock derived
  from the count of rendered blocks, so sequencer time is sample time. A render
  stall delays ticks but never loses or compresses them.
- **Everything the tick does is on the render budget.** Scheduled events are
  stored as raw wire-message strings and parsed only when they fire; the fire
  path copies the message out under AMY's lock and parses outside it. Firing
  cost lands inside the 5333 us block budget, which is why the app-side tick
  hook (`sequencer_core_on_render_tick()` - the per-step ratchet/probability
  engine) confines itself to cheap decisions and enqueues real work elsewhere.
- **The scan is proportional to what is scheduled.** Occupied entries are
  threaded through the table as a linked list sorted by tag, so a tick walks
  only live entries rather than the full tag space.

The arp, drones, and sequencer UI all slave to the resulting tick counter; see
SEQUENCER-ARCHITECTURE.md for how steps, tags, and layers map onto it.

## Periodic services

Work that has no task of its own and rides one of the tasks above:

| Runs on | Cadence | Work |
|---|---|---|
| render task, inside `amy_fill_buffer()` (after each bus's FX, before the mixdown), under `amy_render_lock` (`amy_queue_lock` released) | per block, once per active bus | `bus_dyn_bus_hook()` (installed as AMY's `amy_external_bus_postprocess_hook`, `bus_dyn.h`): keeps each bus block and dispatches at the block's last bus (below). The bounce capture `clip_bounce_bus_hook()` runs from it: while a loop bounce runs, it adds every source bus into the capture accumulator (`custompatches/clip_bounce.h`). |
| render task, sequencer tick service | per due tick | Sequencer steps, the arp, the ball drop, ratchet trigs, chord one-shots and clip starts all reach AMY as tagged sequencer events (tag ranges in `seq_core_config.h`) and fire here; then `sequencer_core_on_render_tick()`. |
| render task, after `amy_update()` returns (lock released), before the ring write | per block | `sample_rec_after_amy_update()` (PCM sampler, no-op unless a recording is armed), `clip_bounce_after_amy_update()` (moves the accumulator into the clip buffer, runs the clip player's deferred unloads and drift guard; no-op while idle), `drum_cache_count_down_unloads_after_amy_update()`, and with `CONFIG_FILTER_SCOPE` `filter_scope_measure_after_amy_update()`. |
| `synth_ui_task`, every wake | 10 ms | `transport_stop_service()` (stop fade, cut ramp); with `CONFIG_SYNTH_CUSTOM_WT`, one slice of the custom wavetable rebuild (`wt_builder_service()`). |
| `synth_ui_task`, frame (`service_every_frame()`, then `ui_render()`) | 50 ms | Absent-OLED re-probe; coalesced arp re-emit; ball drop re-simulation and re-emit (`drop_core_service()`); drone rebuilds; the software LFO steppers; `lfo_bank_service()` (bar-line phase warps for the shared LFO synths, which sit above the app slot map at `LFO_SYNTH_BASE` in `synth_slots.h`, and freeing released ones once their hold has passed); progression rows; loop bounce commit; clip player; drum cache; mixer level sends; FX drain (`amy_fx_end_due_tail_drains()`); the Drums split state for the duck (`bus_dyn_publish_drums_split()`); deferred layer add/delete/row edits; the Projects queues; the bounce page; the radio service (`CONFIG_SYNTH_WIRELESS`); the output-level watchdog. |

Bus dynamics (`bus_dyn.h`) run in that hook. AMY renders every bus block
first and then walks the buses from 0 up, each through its FX and then the
hook, and mixes only after the walk, so at the last bus every block is final
and none is mixed yet. The dispatcher runs there, in this order: the
detectors (each stage reads its key from the post-FX blocks before any
dynamics gain), the per-bus stages in place (the note-keyed duck, then the
compressor), the bounce capture of every bus (a bounce records the buses as
heard after their per-bus dynamics), then the master stage (the limiter,
which with its lookahead on delays every bus block by 32 frames, so the
output trails the bounce capture by 0.67 ms).
The duck's trigger is AMY's note output on the source drum synth:
`bus_dyn_hit_velocity_cv_hook()` (AMY's `amy_external_cv_output_hook`) stores the hit in
one atomic word on whichever task adds the note event - the render task for
a sequencer step, `amy_ingest` for a one-shot played late - and the
dispatcher takes it with an atomic exchange. Parameters cross from the UI
task as one relaxed atomic word per field; each compressor's gain reduction
goes back to the bus page the same way, one word per bus written once per
block.

The Projects page's load and save requests and a project file received by
`uart0_rx` travel as single requests in two depth-1 queues
(`ui_screen_projects.c`); a full queue is the busy signal.
`projects_menu_service()` and `projects_import_service()` drain them on the
frame, after the deferred layer edits, because `synth_ui_task` is the single
applier of structural layer edits (`sequencer_core_set_layer_edit_task()`,
`sequencer_core.h`). Project flash I/O therefore runs on the UI task.

## USB egress - lock-free SPSC ring

`components/usb_audio/` owns a 64 KB single-producer/single-consumer ring in
PSRAM: the render task (Core 1) produces one block per tick, the vendored UAC
mic task (Core 0) consumes it for the USB host. No mutex crosses the cores -
each side publishes its own index with release ordering and reads the other's
with acquire ordering. Writes are all-or-nothing: when the ring fills while a
host is consuming, the whole block is dropped (and counted) rather than
spliced, so AMY's clock phase never bends to USB health. With no host pulling
(no consumer read for 200 ms), the producer skips the write and leaves the
ring empty, so a host that opens the stream gets fresh audio. A Kconfig option
(`CONFIG_USB_AUDIO_BLOCKING_WRITE`) flips this to a blocking retry that slaves
the synth to the host's consumption rate instead. Details in
`components/usb_audio/README.md`.

## Why the affinity matters

- Audio runs alone on Core 1 so blocking I2C (OLED), USB churn, and input
  polling on Core 0 can never stall the 5333 us render budget.
- Nothing in the render loop or the GPTimer ISR may block, allocate, or log
  (the opt-in `CONFIG_USB_AUDIO_BLOCKING_WRITE` retry is the one deliberate
  exception).
- When moving work between cores, measure the full per-core load (drivers, USB,
  timers, ISRs), not just the task being moved - `CONFIG_AMYSYNTH_RTOS_STATS`
  prints per-task and per-core figures, and the status LED gives an always-on
  coarse read of Core-1 load (see `components/status_led/README.md`).

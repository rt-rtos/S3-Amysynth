# display — display layer

The project's **display layer**: the ESP-IDF↔U8g2 hardware glue plus every
on-screen renderer. It started as a drop-in I2C/U8g2 glue component and grew
into the home for all the OLED rendering as the UI expanded.

> Naming note: the renderer files use the `display_*` prefix. The reusable HAL
> file keeps the `priv_i2c_u8g2.{c,h}` filename and its `i2c_u8g2_*` symbols, so
> existing `CONFIG_I2C_U8G2_*` menuconfig options are unchanged.

## What it provides

**Display HAL** (the original, still-reusable part)

- ESP-IDF I2C master bus/device setup, U8g2 byte + gpio/delay callbacks
- Display init + power control; hands the app a `u8g2_t*` to draw with
- Absent-panel recovery: a panel that does not answer the init probe, or
  fails 8 transfers in a row, is marked absent; transfers then become silent
  no-ops (U8g2 keeps drawing into its buffer) and `i2c_u8g2_reattach_if_back()`
  re-probes every 5 s, re-running the panel init when it answers
- Configurable via menuconfig (`Kconfig`); default panel is SSD1306 128×64

**Differential flush** (`display_flush.{c,h}`): a PSRAM shadow of the panel
RAM, so each flush sends only the tile runs that changed; a failed transfer
or a forced redraw invalidates the shadow and the next flush sends the full
frame

**Renderers** (project-specific; the UI logic lives in `synth_core`, this layer
only draws the flat view structs it is handed)

- Every screen: sequencer grid, arp, drone lists, ball drop field, mixer,
  menu overlay, chord progression, FM and wavetable builders, DEV page,
  step-trig and drop-segment popups, the bottom hint strip and the top-row
  BLE/REC badge
- A reusable ADSR/curve **graph-popup** widget used by the envelope editor,
  plus the filter-response, LFO and DIST editor renderers
- Patch-name tables for the on-screen patch browser

## Files

### `screens/`

One renderer per view, chosen by `ui_view_resolve.c`.

| File | Role |
| --- | --- |
| `display_seq.{c,h}` | sequencer grid renderer + the shared UI state struct |
| `display_arp.{c,h}` | arp screen renderer + its flat view struct |
| `display_drone.{c,h}` | drone parameter-list renderer for both drone screens (a row can carry an 8-step pattern glyph) |
| `display_drop.{c,h}` | ball drop screen renderer: two header rows and the 15 x 8 cell field with segments, jackpot cells, balls and the spawner |
| `display_fm.{c,h}` | FM Custom screen: the operator chart and panel, the frequency/envelope page and its envelope plot |
| `display_wt.{c,h}` | custom wavetable screen: keyframe tabs, parameter cells, waveform, scan ruler and harmonic bars |
| `display_dev.{c,h}` | DEV screen renderer (`CONFIG_SYNTH_DEV_MENU`): a generic label:value list |
| `display_menu.{c,h}` | menu overlay renderer (scrollable label:value list for every menu page, the FX pages included) |
| `display_prog.{c,h}` | chord-progression screen renderer |
| `display_mixer.{c,h}` | mixer screen renderer: rows of name, level bar, mute cell and two 4-char quick cells from a flat view struct, each row underlined out to its last cell; the selected quick cell outlined, or filled while editing |
| `display_stepedit.{c,h}` | per-step probability / ratchet / conditional-trig popup |
| `display_ratchet.{c,h}` | ratchet grid over the Step Trig popup: title band and a tick lane of the step's hits |
| `display_dropseg.{c,h}` | ball drop segment popup (pitch offset, velocity) |

### `overlays/`

Drawn on top of whichever screen is showing: the editors and the badge and hint strip.

| File | Role |
| --- | --- |
| `display_env.{c,h}` | envelope editor context bar and curve-type code around the `graph_popup` plot |
| `display_badge.{c,h}` | top-row badge (BLE glyph or a short text plate such as REC), placed on blank top-row pixels |
| `display_hint.{c,h}` | bottom hint-strip compositor (rows 57–63) |
| `display_lfo.{c,h}` | LFO editor overlay renderer |
| `display_dist.{c,h}` | DIST editor overlay renderer |
| `graph_popup.{c,h}` | reusable graph/curve editor widget (ADSR) |
| `filter_graph.{c,h}` | per-synth filter frequency-response renderer |

### `common/`

Pieces the renderers share.

| File | Role |
| --- | --- |
| `display_text.{c,h}` | shared value-to-text formatters (`display_hz_label`: a frequency in four characters) |
| `display_draw.{c,h}` | shared drawing primitives (`display_draw_frame_dotted`: the dotted "unavailable" outline) |
| `priv_display_widgets.h` | panel layout constants, centred banner, inverted text and row marker |
| `priv_param_popup.h` | title and label:value rows of the step and segment popups |
| `display_ticklane.{c,h}` | tick-lane widget: columns by signed rows with marks, dimmed marks and a column cursor, from its own view struct |
| `patch_names.{c,h}` | AMY patch number → name tables for the browser |

### `panel/`

The I2C transport and the frame flush; the only code here that touches hardware.

| File | Role |
| --- | --- |
| `priv_i2c_u8g2.{c,h}` | I2C + U8g2 HAL: bus/device setup, init, power, `u8g2_t*` accessor, absent-panel recovery (`i2c_u8g2_*` symbols) |
| `display_flush.{c,h}` | differential panel flush: shadow buffer, `display_flush()` / `display_flush_invalidate()` |
| `display_flush_runs.c`, `priv_display_flush.h` | changed-tile run finder behind `display_flush()`; pure C, no ESP-IDF or U8g2 dependency |

At the top level: `Kconfig`, the display menuconfig options.

## Design

The renderers are intentionally **dumb**: each takes a flat "view" struct
(plain values + cursor/edit flags) and draws it. The state those views describe,
and all the input handling, live in `synth_core` (sequencer core, arp, drone,
menu). This keeps the display layer decoupled from synth/sequencer logic — the
same reason the menu and arp/drone screens each have a small `*_view_t` instead
of reaching into engine state directly.

Two conventions matter for anyone adding a screen:

- **Fill-only renderers, single flush.** No renderer calls `u8g2_SendBuffer`.
  Every `*_draw_frame` only fills the buffer; the UI task composites the hint
  strip and the badges on top and issues the one `display_flush()` per redraw.
  A renderer that
  flushes on its own reintroduces visible flicker on the hint strip.
- **The shared sequencer UI state struct** (`display_seq.h`) is the one
  exception to the flat-view rule: it is large enough that it doubles as the
  canonical UI state, included by both this layer and `synth_core`.

## Filter editor (`filter_graph`)

### UI overview

The filter editor is a full-screen overlay, one tab of the editor cycle (see
[CONTROLS.md](../../CONTROLS.md)).

The screen is split into two zones:

```
┌──────────────────────────────────────────┐  row 0
│  L1 T2        LPF          1.2kHz        │  top bar (rows 0-15)
├──────────────────────────────────────────┤  row 15
│                                          │
│  ▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓    │  frequency
│  ▒▒▒▒▒▒▒▒▒▒▒▒▒▒▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓    │  response
│  ▒▒▒▒▒▒▒▒▒▒▒▒▒▒▒▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓    │  plot
│  ▒▒▒▒▒▒▒▒▒▒▒▒▒▒▒▒▒▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓    │  (rows 16-63)
│  ▒▒▒▒▒▒▒▒▒▒▒▒▒▒▒▒▒▒▒▒▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓    │
└──────────────────────────────────────────┘  row 63
   20 Hz                             16 kHz
```

**Top bar** — three fields:
- **Left** (`font_6x10_tf`): target label — `"L<layer> T<track>"` for melodic
  tracks, `"ARP"` for the arpeggiator, `"DROP"` / `"SUB"` for the ball drop's
  focused synth, `"STUTR"` and `"DRONE"` for the two drones, `"LIVE"` for the
  live-play voice.
- **Centre** (`font_5x7_tr`): filter type name (`NONE` / `LPF` / `BPF` / `HPF`
  / `LPF24` / `NOTCH` / `PHASR`) followed by the enable checkbox (filled = on).
  Each is framed when the cursor is on it and inverted while it is edited.
- **Right** (`font_5x7_tr`): current parameter value — `NNNHz` / `N.Nk` when
  the cursor is on cutoff, `Q:N.N` when on resonance. Framed when selected,
  inverted while editing. On a KS target, `FB:` (string feedback) and `DT:`
  (pluck duty) readouts hang under it, below the divider.

**Plot** — X axis is log-frequency (20 Hz left → 16 kHz right). Y axis is
amplitude (top = louder). The filled area under the curve is drawn with vertical
lines to the baseline. An XOR cursor column marks the cutoff frequency.

### Cursor and controls

Cursor 0 is cutoff (one semitone per detent), 1 resonance (2 % of range per
detent); the rows after them (KS feedback and duty, filter type, enable) and
the key bindings are in [CONTROLS.md](../../CONTROLS.md).

Both drones take the full cursor map, like the arp and the sequencer rows; the
stutter drone's sweep is its LFO's FILTER target.

### `filter_graph_t` — data struct

```c
typedef struct {
    uint8_t filter_type;     /* SEQ_FILTER_{NONE,LPF,BPF,HPF,LPF24,NOTCH,PHASER} */
    float   cutoff_norm;     /* 0..1, log-mapped: 0 = 20 Hz, 1 = 16000 Hz */
    float   resonance_norm;  /* 0..1 linear: 0 = 0.51 (min Q), 1 = 8.0 */
    bool    show_ks_fields;  /* KS target: the FB and DT cursors and readouts */
    float   ks_feedback_norm; /* KS string feedback 0..1 */
    float   ks_duty;         /* KS pluck duty 0..1 */
    uint8_t cursor;          /* FGRAPH_FLD_*; the KS fields on KS targets only */
    bool    editing;         /* true while encoder is adjusting this field */
    bool    enabled;         /* false → draw flat line + "OFF" overlay */
    bool    show_toggles;    /* draw the type/enable cursors */
    char    label[16];       /* top-bar left field */
} filter_graph_t;
```

The header (`filter_graph.h`) is the full definition. Rows 57-63 are
overwritten by the hint strip after the editor draws.

`synth_core` owns the `filter_graph_t` scratch copy and populates it from the
live synth state on editor open. The display component has no AMY dependency;
all Hz ↔ norm conversions happen on the UI side.

### Response model

The curve is computed from the standard second-order biquad magnitude formula,
evaluated at `FG_CURVE_SAMPLES = 24` log-spaced frequency samples:

| Type | Formula | Notes |
|------|---------|-------|
| LPF (-12 dB/oct) | `1 / √((1-r²)² + (r/Q)²)` | r = f/fc |
| HPF (-12 dB/oct) | `r² / √((1-r²)² + (r/Q)²)` | |
| BPF | `(r/Q) / √((1-r²)² + (r/Q)²)` | |
| LPF24 (-24 dB/oct) | LPF magnitude squared | two cascaded biquads |
| NOTCH | `|1-r²| / √((1-r²)² + (r/Q)²)` | |
| PHASER | `|0.5 (1 + Hw)|`, Hw = six first-order allpasses with feedback | absolute frequency at 48 kHz; feedback linear in Q up to 0.85; three notches, the middle one at the cutoff |

Passband is normalised to 75 % of plot height (`FG_PASSBAND_HEIGHT = 0.75`),
leaving 25 % headroom for the resonance spike. Q values above ~1.33 push the
spike to the top of the plot; the exact Q is always shown numerically in the top
bar regardless.

The response is purely for display. The biquad curves do not derive from AMY's
actual biquad coefficients — they are a standard textbook approximation with
the same topology; the phaser curve repeats the engine's coefficient mapping
as constants (`phaser_gain()` in `filter_graph.c`). This keeps the renderer
free of any runtime AMY dependency.

### Constants

| Symbol | Value | Meaning |
|--------|-------|---------|
| `FGRAPH_CUTOFF_HZ_MIN` | 20 Hz | Left edge of X axis / minimum cutoff |
| `FGRAPH_CUTOFF_HZ_MAX` | 16000 Hz | Right edge of X axis / maximum cutoff |
| `FGRAPH_RES_MIN` | 0.51 | Minimum Q (AMY biquad hard floor) |
| `FGRAPH_RES_MAX` | 8.0 | Maximum Q (project cap) |
| `FG_PASSBAND_HEIGHT` | 0.75 | Passband fraction of plot height |
| `FG_CURVE_SAMPLES` | 24 | Frequency sample count for the curve |

## HAL quick usage

```c
#include "priv_i2c_u8g2.h"

i2c_u8g2_handle_t display;
i2c_u8g2_config_t cfg = i2c_u8g2_config_default();
ESP_ERROR_CHECK(i2c_u8g2_init(&display, &cfg));

u8g2_t *u8g2 = i2c_u8g2_get_u8g2(&display);
u8g2_ClearBuffer(u8g2);
u8g2_SetFont(u8g2, u8g2_font_6x10_tf);
u8g2_DrawStr(u8g2, 0, 12, "Hello");
u8g2_SendBuffer(u8g2);
```

## Notes

- Default panel setup is `u8g2_Setup_ssd1315_i2c_128x64_noname_f`; change
  `cfg.setup_fn` for a different controller.
- The OLED is full-buffer and a full `SendBuffer` is blocking I2C (~20 ms), so
  the UI task on core 0 renders on change only (signature-compared) and
  flushes once per redraw, not per renderer, through `display_flush()`, which
  sends only the changed tiles. The UI task calls `i2c_u8g2_reattach_if_back()` every
  frame and forces a full redraw after a panel (re)attaches.
- For multi-task access, guard U8g2 calls with your own mutex — the project does
  all drawing from the single `synth_ui` task.

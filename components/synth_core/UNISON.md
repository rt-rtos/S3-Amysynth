# Unison - detuned copies on one oscillator

Unison plays each note of a voice as several copies of its wave, detuned
around the note and optionally stacked on further notes (octaves, a fifth,
chord tones, harmonics). The copies render inside AMY: one oscillator per
voice, or an L/R pair with Stereo on, carries the whole cluster, so the
voice's envelope, filter and distortion run once per cluster osc whatever the
copy count. This file describes the app model on top of the engine feature.
The page's rows and ranges are the Unison row of the Menu table in
[CONTROLS.md](../../CONTROLS.md#menu).

## The engine cluster

The engine side is the vendored form of upstream PR shorepine/amy#1239,
described in the per-osc unison cluster entry of
[AMY-EDITS.md](../../AMY-EDITS.md) and in
[`components/amy/docs/synth.md`](../amy/docs/synth.md#unison), "Unison".
In short: an osc on a LUT wave (SINE, SAW_DOWN, SAW_UP, PULSE, TRIANGLE,
WAVETABLE) renders `unison_count` copies (1-8, `AMY_UNISON_MAX`) into its
own buffer. The copies are dealt into `unison_groups` (1-4) groups of
consecutive copies; copy j of a group plays at the osc's pitch +
`unison_offset` + j x `unison_spacing` octaves, and groups 1-3 are transposed
by `unison_interval1..3` octaves. `unison_blend` tapers each copy by its
distance from its group's pitch, and the weights are power-normalized, so the
cluster plays at about one copy's level. At note-on the copies take
deterministic start phases; `unison_random` = 1 draws copies 1 onward at
random instead. On the wire the nine values are the `C` command, in that
order; the app sets the `amy_event` fields directly. Every other wave ignores
the fields.

## The app model: `voice_unison_t`

One `voice_unison_t` (`sequencer_core/seq_model.h`) per unison owner. The
defaults every owner seeds with, and the project store falls back to, are
`voice_unison_defaults()` (`voice_config.c`).

| Field | Range | Default | Meaning |
|---|---|---|---|
| `bypass` | 0-1 | 1 | 1 = Unison Off; every other field is kept for when it is switched back on |
| `count` | 1-8 (`VOICE_UNISON_MAX_COPIES`) | 3 | audible copies per voice; 0 in storage = never set, the getter serves the defaults |
| `detune_cents` | 0-99 (`VOICE_UNISON_MAX_DETUNE`) | 0 | offset of each group's outermost copy from the group's note |
| `stack` | 0-11 (`voice_unison_stack_t`) | Oct+Sub | the notes the copies are dealt over |
| `shift` | 0-200 (`VOICE_UNISON_MAX_SHIFT`) | 100 | slides every group from all copies flat (0) through centred (100) to all sharp (200); the page shows -100..+100 % |
| `spread_pct` | 0-100 | 50 | stereo width of the L/R pair; kept, and unused, while `stereo` is 0 |
| `blend_pct` | 0-100 | 100 | weight of the copy farthest from its note; 100 = equal weights |
| `stereo` | 0-1 | 1 | 1 = L/R cluster pair, 0 = one centred cluster osc |
| `phase_random` | 0-1 | 0 | 1 = random start phases at each note-on (Phase Random), 0 = the engine's fixed rule (Phase Fixed) |
| `frame_spread_pct` | 0-100 (`VOICE_UNISON_MAX_FRAME_SPREAD`) | 0 | wavetable rows: the fraction of the table a note's copies fan over around the row's frame, per Stack note and per cluster osc (one copy on a side sits on the row's frame; Shift does not move the fan); 0 = all copies at the row's frame |
| `interval_unused` | stored 0 | 0 | retired semitone interval, kept in place in the record |

A fresh voice therefore reads Off with an Oct+Sub stack of three: one detent
On plays sub, note and octave, one copy each.

### Stack modes

The stack table is `UNISON_STACKS` in `voice_config.c`; the page labels are
`UNISON_STACK_NAMES` in `synth_ui/ui_screen_layer_sub.c`.

| Page label | `voice_unison_stack_t` | Groups | Group notes above the root |
|---|---|---|---|
| Off | `VOICE_UNISON_STACK_OFF` | 1 | - |
| Oct | `VOICE_UNISON_STACK_OCT` | 2 | +12 st |
| Sub | `VOICE_UNISON_STACK_SUB` | 2 | -12 st |
| Oct+Sub | `VOICE_UNISON_STACK_OCT_SUB` | 3 | -12, +12 st |
| 5th | `VOICE_UNISON_STACK_FIFTH` | 2 | +7 st |
| Power | `VOICE_UNISON_STACK_POWER` | 3 | +7, +12 st |
| 2xOct | `VOICE_UNISON_STACK_OCT2` | 3 | +12, +24 st |
| 4th | `VOICE_UNISON_STACK_FOURTH` | 2 | +5 st |
| Major | `VOICE_UNISON_STACK_MAJOR` | 4 | +4, +7, +12 st |
| Minor | `VOICE_UNISON_STACK_MINOR` | 4 | +3, +7, +12 st |
| Harm3 | `VOICE_UNISON_STACK_HARM3` | 3 | harmonics 2, 3 (octave, just twelfth) |
| Harm4 | `VOICE_UNISON_STACK_HARM4` | 4 | harmonics 2, 3, 4 |

The intervals are stored in octaves (semitones / 12; the harmonics as log2 2,
log2 3, log2 4). Count steps in multiples of the stack's group count G, from
G up to the voice's ceiling, and a Stack change snaps Count down to a
multiple of the new G (`layer_uni_menu_edit_value()`), so every note gets
m = count / G copies. A remainder is not rendered.

### Effective count

`sequencer_core_unison_copies_for()` (`sequencer_core/seq_core_synth.c`) is the one clamp every owner calls
before a build. It returns 1 under bypass or count 1. A Juno patch string
(`sequencer_core_is_juno_patch()`) gets the count capped at 6
(`VOICE_UNISON_JUNO_MAX_COPIES`) on every build, whatever its voices and
stereo flag. Otherwise it returns 1 for any patch that is not a raw
wave or wavetable (`sequencer_core_is_wave_patch()`), for KS, without
`CONFIG_SEQ_MELODIC_AMY_NATIVE_LFO`, and when the per-voice osc budget
(`SEQ_TRACK_OSC_BUDGET` / voices) has no room for the cluster oscs;
otherwise the count, capped at 8. `sequencer_core_unison_max_for()` is the
page's Count ceiling, 0 (Count reads n/a) when the patch cannot carry unison.
The build, the live push and the LFO layout all derive from this one clamp.

### Mapping to AMY fields

`voice_build_wave()` (`voice_config.c`) builds the audible oscs of a wave
voice. With an effective count n of 2 or more each audible osc gets its
unison fields from `unison_set_cluster_osc()`; the osc index map (which copy
sits in which osc, the pool shape, the osc masks) comes from the
`voice_unison_*` functions in `voice_config.c`. With D = `detune_cents` / 1200
octaves, s = (`shift` - 100) / 100 and m = n / G:

- Every cluster osc gets `unison_groups` = G (cut to n), the stack's
  intervals in `unison_interval1..3`, and `unison_random` = `phase_random`.
- Every cluster osc gets `unison_frame_spread` = `frame_spread_pct` / 100;
  each osc fans its own group's copies over that full width. A group fans
  only with two or more copies on the osc: one centred osc needs m >= 2, a
  stereo pair m >= 4 for both sides (m = 3 fans L's two copies and leaves
  R's one on the row's frame; m = 2 fans neither). So with Stereo on, Frame
  needs Count >= 4 x the Stack's note count to fan on both sides: Count 6 on
  a three-note Stack (Oct+Sub, Power, Oct2) is m = 2, one copy per note on
  each side, and Frame does nothing. Each side spreads its own copies over
  the whole fan, so a pair reads fewer distinct frames than one centred osc
  at the same m (m = 4: the fan's two ends on each side, against four frames
  across it).
- One centred osc (`stereo` 0, or `stereo` 1 with m = 1): osc 0 carries all
  G x m copies, `unison_spacing` = 2D / (m - 1), `unison_offset` = D (s - 1)
  (spacing 0 and offset sD at m = 1), `unison_blend` = `blend_pct` / 100, pan centred, `trigger_phase` 0. With
  `stereo` 1 and m = 1 the pool keeps its second osc, built silent.
- Stereo pair (`stereo` 1, m >= 2): osc 0 (L) takes the even positions of
  every group's m-copy grid and osc 1 (R) the odd ones, an odd m giving L the
  extra copy: `unison_spacing` = 4D / (m - 1), `unison_offset` =
  -D + sD + 2gD / (m - 1) for osc g, `trigger_phase` = g / n. Pan is
  0.5 -/+ 0.5 x `spread_pct` / 100, the louder side of an odd m moved toward
  the centre by the power ratio; amp CONST is the base level x
  `voice_unison_osc_level()`, so the pair sums to the centred cluster's
  level. Each osc's blend is rescaled so the app's Blend stays the weight at
  the farthest point a shifted group reaches.
- n = 1 (bypass, count 1, or a patch that cannot carry unison) is the
  single-osc build exactly, with no unison, pan or phase terms.

A Detune, Stack, Shift, Spread, Blend, Frame or Phase change on a voice that carries
copies goes out live through `voice_push_unison_in_place()`, which re-sends these
fields to the cluster oscs. A change of the effective count, or of Stereo
while the voice carries copies, moves the pool shape and rebuilds the slot;
sounding notes stop, as on a patch change.

A Juno patch string adds no osc: `apply_patch()`
(`seq_core_synth.c`) loads the string and then calls
`voice_push_unison_in_place()` with the effective spec, and the same call
carries the live changes. For a Juno patch the push writes only the unison
fields of the centred cluster above (`unison_count`, spacing, offset, blend,
frame spread, groups, intervals, random) to voice-relative oscs 2 and 3, the pulse and saw
DCOs; the spec's `stereo` flag is ignored, and no pan, amp or
`trigger_phase` is written, so the patch's own levels, pan and phase stay.

```mermaid
flowchart TD
    P["Unison page<br/>layer_uni_menu_edit_value()"] --> V["vt_set_unison()<br/>ui_voice_target.c"]
    V --> O["owner setter, clamps and stores voice_unison_t<br/>row / arp / live / drone / drop"]
    O --> C{"effective count or stereo moved?<br/>sequencer_core_unison_copies_for()"}
    C -->|"yes: pool shape moves"| B["owner rebuild<br/>voice_build_wave()"]
    C -->|"no, copies > 1"| L["voice_push_unison_in_place()"]
    B --> E["unison_set_cluster_osc()<br/>amy_event: unison_count, spacing, offset, blend,<br/>groups, interval1..3, random, pan, amp, trigger_phase"]
    L --> E
    E --> A["AMY synthinfo unison_* on osc 0, or the L/R pair 0 and 1"]
    A --> R["unison_prepare(): one osc renders its copies,<br/>dealt into the stack's groups"]
```

## Who owns a unison setting

Each owner keeps its own `voice_unison_t`, applies the same clamps and the
same rebuild-or-push rule, and builds through the sequencer's slot
configurators. The page is one: the Layer page's Unison dive
(`synth_ui/ui_screen_layer_sub.c`), whose target is the Layer page's entry
(`layermenu_menu_voice_target()`); `vt_get_unison()`, `vt_set_unison()` and
`vt_unison_max_copies()` (`synth_ui/ui_voice_target.c`) dispatch to the owner.

| Voice | Owner state | Get / set | Built by | Page entry | Saved in |
|---|---|---|---|---|---|
| Melodic row | `seq_layer_t.track_unison[]`, one per track | `sequencer_core_get_track_unison()`, `sequencer_core_set_track_unison()`, `sequencer_core_set_layer_unison()` (`seq_core_synth.c`) | `seq_configure_layer_synths_up_to()` | the layer's entry; LAYER patch scope writes every track, TRACK scope the Layer page's track | LAYR, per row |
| Arp | `s_arp.unison` (`arp_core.c`) | `arp_get_unison()`, `arp_set_unison()` | `arp_rebuild_synth()` -> `sequencer_core_arp_configure()` | ARP | ARP |
| Live BLE voice (`CONFIG_SYNTH_WIRELESS`) | `s_unison` (`live_play.c`) | `live_play_get_unison()`, `live_play_set_unison()` | `live_rebuild_synth()` -> `sequencer_core_configure_synth_slot()` | LIVE | LIVE |
| Drone, main synth | `s_drone.unison` (`custompatches/drone_core.c`) | `drone_get_unison()`, `drone_set_unison()` | `drone_rebuild_synths()` | DRONE | DRON |
| Ball drop impact and jackpot voices | `s_drop.voice[which].unison` (`drop_core.c`) | `drop_get_unison()`, `drop_set_unison()`, per `drop_voice_id_t` | `drop_rebuild_synth()` -> `sequencer_core_drop_configure()` | DROP or SUB, the focused synth | DROP, per voice |

The drone sub stays a single sine (built with no unison spec). On the drone
the rebuild happens at the next service frame (`drone_core_service()`).
Under unison the drone's gate, filter, blip, dist and LFO writes address each
cluster osc (`sequencer_core_voice_layout()`); the gate scales each osc's
level by `voice_unison_osc_level()`, so a stereo pair keeps its balance.

## Which patches carry it

Unison applies to the raw-wave patches and the wavetables: built-in banks,
app wavetables and the custom wavetable (`sequencer_core_is_wave_patch()`),
KS excepted. The engine renders the cluster on all of them but NOISE.
Frame acts on wavetable rows only (`vt_unison_frame_applies()`); the row
reads n/a elsewhere.

- KS is excluded by the clamp; Count reads n/a.
- NOISE is a raw-wave patch, so the clamp lets it carry copies, but the
  engine ignores the cluster on NOISE: stereo off plays one noise osc, and
  stereo on with two or more copies per note builds the pair as two noise
  oscs panned apart. The drone excludes NOISE as a patch.
- The Juno patch strings (ids 0..127) carry a mono cluster on their pulse
  and saw oscs (voice-relative oscs 2 and 3), Count up to 6; Stereo and
  Spread read n/a. The sub osc and the noise osc are left as the patch sets
  them, and no osc is added. The Juno patches whose names end in "(unison)"
  are factory names; their patch strings carry no `C` command.
- DX7 patch strings, the piano, the FM voices (ALGO), the additive voices
  (partials) and the bass presets get an effective count of 1; Count reads
  n/a and the voice plays as without unison.
- Drum layers have no Unison row; PCM is not a unison wave in the engine
  either.

Two behaviours follow from the engine's phase rule and are stated with the
page's rows in [CONTROLS.md](../../CONTROLS.md#menu): Detune 0 with more than
one copy per note puts the copies at one pitch, where they comb by their
start phases; Phase Random has no effect where an osc carries a single copy.

## LFO

No LFO target modulates a unison parameter (`lfo_target_t`,
`seq_model.h`). On a unison voice the wave layout is lifted over the cluster
oscs (`sequencer_core_voice_layout()`; `seq_track_voice_layout()` for a row),
so every LFO rail - pitch, filter, amp, pan, scan, dist - reaches each
cluster osc, and `lfo_targets.h` leaves raw waves and wavetables unmapped for
that reason. An LFO PAN target writes pan CONST 0.5 on the cluster oscs and
flattens the pair's spread until the next unison push (contract of
`voice_push_unison_in_place()`). On a melodic row, putting an LFO's targets back
to their resting values re-pushes the unison afterwards
(`overwrite_targets_with_track_values()`, `seq_core_lfo.c`), since the AMP and PAN
neutrals overwrite the cluster oscs' gain and pan.

## Persistence

Every saved owner writes the same record: `write_unison()` / `read_unison()`
(`project/project_snapshot.c`), one length-prefixed block of eleven u8 (count,
detune, spread, blend, stereo, bypass, shift, the retired interval written as
0, stack, phase_random, frame_spread_pct), mirrored by `UNISON_FIELDS` in `project/templates/amp_codec.py`.
It nests in the LAYR row records, the ARP section, each DROP voice, the
DRON section and the LIVE section. `read_unison()` clamps every field and keeps count 0
(never set) through the round trip. A field the file lacks keeps the seed
its owner's defaults left in place: `voice_unison_defaults()` for rows
(`seq_layer_file_defaults()`) and the drone, and count 0 with stereo 1 and shift 100
for the arp, the drop voices and the live voice, whose getters then serve
`voice_unison_defaults()`.

# Controls

User-facing control scheme: which physical input does what, on each screen,
overlay and editor. The gesture dispatcher is `input_dispatch_button()` and
`input_dispatch_encoder_steps()` in `main/input_dispatch.c`; per-screen input handlers are in
`components/synth_core/synth_ui/`. When code and this file disagree, the code
is right and this file is stale.

## Inputs

| Name | Enum (`my_button_id_t`) | Notes |
|---|---|---|
| Encoder turn | - | 2 raw quadrature ticks = 1 step. Polled at 50 Hz |
| Encoder click | `MY_BUTTON_ENCODER` | Acts on press. There is no encoder long-press gesture |
| Button 0 | `MY_BUTTON_0` | Tap = `SINGLE_CLICK`, hold = `LONG_PRESS_START` |
| Button 1 | `MY_BUTTON_1` | Hold modifier (acts on press, released on release), or a press action in some views |
| Button 2 | `MY_BUTTON_2` | Same as button 1 |
| Button 3 | `MY_BUTTON_3` | Acts on tap |
| SHOULDER (LB) | `MY_BUTTON_SHOULDER` | Left shoulder button. Acts on press, except the FM page flip, the WT keyframe cycle and the Mixer menu jump (tap); on the ball drop a hold modifier (the encoder steps the cursor by rows) |
| SHIFT (RB) | `MY_BUTTON_SHIFT` | Right shoulder button. Hold modifier; a bare tap does nothing |

Pin assignments: `components/my_buttons/my_buttons.c` (`s_button_gpios[]`).

## Screen and overlay precedence

Highest first. The first eight are overlays that capture the encoder and all
button input; the rest are mode screens. Resolved in one place,
`synth_ui_active_view()` (`components/synth_core/include/synth_ui.h`).

1. Filter editor
2. LFO editor
3. Distortion (DIST) editor
4. Step Trig popup
5. Ball drop segment popup
6. ADSR (graph) editor
7. Duck shape graph
8. Menu
9. Mode screen: Arp, Ball drop, Drone, Prog, FM, DEV, WT, Mixer, Seq (default at boot)

Screens are changed only through the Menu.

## Global gestures

| Gesture | Action |
|---|---|
| SHIFT + Button 0 (press) | Sequencer screen, no menu: toggle solo on the selected track. Arpeggiator screen, no menu: toggle the arp's solo. A SOLO / SOLO OFF banner shows the result. Ball drop screen: reroll the seed on the release, unless a turn set a splitter's ratio during the press. Elsewhere: nothing |
| SHIFT + Button 0 (hold) | Sequencer or Arpeggiator screen, no menu: clear every solo, the arp's included (SOLO CLR banner). Ball drop screen: freeze / unfreeze the seed on the release, unless a turn set a splitter's ratio during the hold. Elsewhere: nothing |
| SHIFT + Button 1 | Open the ADSR editor on the current instrument (Seq, Arp, Ball drop, Drone screen, or the Wireless menu page; on the Ball drop screen the focused synth, DROP or SUB). With an editor open: commit and close it. Mixer screen: link or unlink the cursor row to the active link group |
| SHIFT + Button 2 | Sequencer screen, no menu: open the Step Trig popup. Ball drop screen, cursor on a segment: open its segment popup. Popup open: close it. Filter/LFO/DIST/ADSR editor open: release the open tab to the patch. Mixer screen: fade the cursor row and its link group (see Mixer screen) |
| SHIFT + Button 3 | Sequencer screen, no menu: open the menu on the Layer page, on the row it was left on if the menu was closed on that page's layer entry, else on Gate. Arpeggiator screen, no menu: the same on the page's ARP entry, else on Level. Ball drop screen: the same on the entry of the focused synth (DROP or SUB). Drone screen: the same on the page's DRONE entry, else on Unison. Menu open on the Wireless page: switch to the Layer page's LIVE entry, on Level. Menu open on the Layer page: close it. Filter/LFO/DIST/ADSR editor open on a melodic row: flip the row between its own voice block and the layer's shared block |
| Button 3 (tap) | Toggle the menu; it reopens on the page and row it was closed on. With an editor open: next editor. With the Step Trig or segment popup open: close it. With the duck shape graph open: back to the Dynamics page |

A SHIFT chord is latched on its digit's press and swallows the rest of that
press, so the button's own tap/hold gesture never fires. A chord whose
preconditions are not met does nothing.

Release to patch and the source flip need SHIFT so that a stray press cannot
trigger them. Both commit the open editor first, so Button 0 (hold) does not undo
them.

## Hint strip

The bottom line shows `1:<b1> 2:<b2> 3:<b3>` and, in the menu on a sub-page,
` LB:Main`; on the FM screen ` LB:Pg2` or ` LB:Pg1` (the page SHOULDER flips
to); on the WT screen ` LB:Key`; on the Mixer screen ` LB:Main`. It is read from `ui_view_table[]` (`ui_view_resolve.c`) for the
active view. SHIFT chords are not shown. The strip is hidden on the Prog
and Ball drop screens, which draw into its rows (a menu or editor opened
from either shows it); a DEV status bar replaces it on every screen while on.

| View | 1 | 2 | 3 |
|---|---|---|---|
| Seq | Patch | Pitch | Menu |
| Arp, Drone | Patch | - | Menu |
| Ball drop | Focus | Jackpt | Menu (the strip is hidden; the field uses its rows) |
| FM | Link (page 1), - (page 2) | Mute | Menu (Done while linking) |
| WT | Copy (- on HRM and the S tab) | Reset (Blend on keyframe M, off HRM; - on the S tab) | Menu |
| Mixer | Mute | Param (List in PARAM mode) | Menu (Back in a layer's track rows) |
| Menu | - (Save while naming) | - (Disc while naming) | Menu |
| Prog | Del | +Add | Menu |
| DEV | - | - | Menu |
| ADSR editor | Type | Amp / Swg / Pit / Cut / Drv / Mix / Scn / Off (the next stop) | Next |
| Duck shape graph | - | - | Back |
| Filter editor | On/Off | - | Next |
| LFO editor | On/Off | +LFO2 while LFO2 is collapsed, -LFO2 while it is open (- where LFO2 is unavailable) | Next |
| DIST editor | - | - | Next |
| Step Trig popup | - | - | Close |
| Ball drop segment popup | - | - | Close |

## Sequencer screen (Seq)

| Input | Action |
|---|---|
| Encoder turn | Move the step cursor. Off either end wraps to the adjacent track |
| Encoder click | Toggle the step under the cursor |
| SHOULDER (press) | Toggle the step under the cursor (second hand for step entry) |
| Button 0 (tap) | Cycle the active layer (resets the cursor to track 0, step 0) |
| Button 0 (hold) | Play / stop |
| Button 1 hold + turn | Cycle the patch of the selected track (drum layer: that drum track's patch) |
| Button 2 hold + turn | Transpose the selected track. Melodic: step through C1..C7 then the defined chord presets. Drum: semitones, clamped 0..127 |
| SHIFT + turn | Step the active melodic layer's FM algorithm live; a non-FM patch shows a NOT FM banner; drum layers ignore it. Button 1 hold or Button 2 hold take precedence |
| SHIFT + Button 0 (press / hold) | Toggle solo on the selected track / clear every solo (Global gestures) |
| Button 3 (tap) | Menu |

## Step Trig popup

Addressed by the grid cursor (layer, track, step). Eight fields in a
four-row window that scrolls with the cursor; a ninth, FRM, is listed while
the track plays a wavetable patch.

| Input | Action |
|---|---|
| Encoder turn, navigating | Move to the next / previous field (wraps) |
| Encoder click | On Prev: toggle it. On Ratchet: open the Ratchet grid. On any other field: enter or leave adjust mode |
| Encoder turn, adjusting | Change the value |
| Button 0 (tap or hold), Button 3 (tap), SHIFT + Button 2 | Close (there is no discard) |

| Field | Step per detent | Range |
|---|---|---|
| Pitch | 1 semitone | +/- `SEQ_STEP_PITCH_OFS_MAX` |
| Prob | 5 % | 0..100 |
| Ratchet | - | shows the hit count; edited in the Ratchet grid |
| Every | 1 | 1..`SEQ_STEP_EVERY_N_LOOPS_MAX`; 1 = every loop |
| Prev | toggle | OFF / ON |
| Vel | 5 points | +/- `SEQ_STEP_VEL_ADJ_PCT_MAX` |
| Nudge | 1 tick | +/- `SEQ_STEP_NUDGE_TICKS_MAX` |
| Taper | 5 % | +/- `SEQ_STEP_TAPER_PCT_MAX`, per ratchet sub-hit |
| FRM | 1 frame | `--` (no lock), then 0..63: the wavetable frame this step plays, overriding the Layer page's Frame; ratchet sub-hits share it |

Every and Prev are independent conditions; both must hold for the step to
fire.

## Ratchet grid

Opened from Step Trig's Ratchet field, for the same step. Columns are the 12
sequencer ticks between this step and the next, rows a pitch offset of +/-3
semitones. Up to `SEQ_MAX_RATCHET` hits, at least `SEQ_RATCHET_HIT_MIN_GAP_TICKS` columns
apart. A saved ratchet count shows as that many evenly spaced hits. Each cell
shows its state: outline = free, filled = hit, dotted = a hit a chord step
drops to stay within its event budget, empty = blocked (an add there would be
refused). A refused edit flashes the cursor column.

| Input | Action |
|---|---|
| Encoder turn | Move the column cursor (stops at the ends) |
| SHIFT + turn | Pitch of the hit under the cursor, 1 semitone per detent |
| Encoder click, SHOULDER (press) | Add a hit at pitch 0, or remove the hit under the cursor; the last hit stays |
| Button 0 (tap or hold), Button 3 (tap) | Back to Step Trig |
| SHIFT + Button 2 | Close both |

Edits apply at once; there is no discard.

## Menu

Modal overlay. Every page shares one cursor.

| Input | Action |
|---|---|
| Encoder turn, browsing | Move the cursor (wraps) |
| Encoder turn, editing | Change the row's value |
| Encoder click | Value row: enter / leave editing. Action row: run it. Dive row: open the sub-page. `< Back` row: leave the sub-page |
| SHOULDER (press) | On a sub-page: back to the main list, on the row it was entered from |
| Button 0 (tap / hold) | Cycle the active layer / play-stop (same as on Seq) |
| Button 3 (tap) | Close the menu |

Main list rows:

| Kind | Rows |
|---|---|
| Transport (runs, the menu stays open) | Play / Stop, the first row: the transport toggle (as Button 0 hold). `Stop..` while a stop is armed or fading, when a click cancels it |
| Screen (runs and closes the menu) | Sequencer, Mixer, Arpeggiator, Ball Drop, Drones (the drone screen), Progression, FM (`CONFIG_SYNTH_CUSTOM_FM`), Wavetable (`CONFIG_SYNTH_CUSTOM_WT`), DEV (`CONFIG_SYNTH_DEV_MENU`) |
| Action (runs and closes the menu) | Add Layer, Del Layer |
| Value (click to edit) | BPM, Quant, Scale, Root, Arp, Drone, Drum Bank, Volume (5 % steps) |
| Dive (open a sub-page) | Layer, Chords, Bounce, Prog Gen, FX, Settings, Projects (`CONFIG_SYNTH_PROJECT_STORE`), Wireless (`CONFIG_SYNTH_WIRELESS`) |

Sub-pages use the same click model: value rows edit on click, action rows run
on click.

Layer page Frame row: present only while the Track row's track plays a
wavetable patch. The wavetable frame each note starts on: `Auto` (the resting
position the EG -> SCN routing implies: the first frame, the last, or the
middle when unrouted), then 0..63, one frame per detent with Auto below 0.
EG -> SCN and LFO SCAN modulate around it, and a step's FRM lock overrides
it. Like Unison it follows the patch scope: LAYER scope sets every track,
TRACK scope the Track row's track. With a Square LFO on the row, a Frame or
FRM between 1 and 62 also narrows the LFO square into a pulse of that width
(`amy_helpers_note_send_duty` in `amy_helpers.h`).

| Page | Rows |
|---|---|
| Layer | Title `LAYER L<layer>/<layers> T<track>`. Track (the grid's selected track: turning it moves the cursor's row, and the rows below it edit that row), Level (the Track row's volume, 0-100 % in 5 % steps), Key (filter key tracking, 0-100 %, pivot = main menu Root in octave 4; melodic layers), Follow, Mute, Solo, ClrSolo (action, present only while something is soloed), Frame (wavetable tracks, see above), Unison (dive, melodic), PCM (dive, drum layer on the PCM engine), then the layer-wide rows Steps, Swing, Patch scope, Gate, Glide, Groove, Chord, Root, Type. Drum layers show `--` for melodic-only rows. The page has more entries, reached with SHIFT + Button 3. ARP (from the arp screen): Level, Key, Mute, Solo, ClrSolo, Unison (dive), Gate (10-100 %, 5 % steps), Glide. Mute silences the arp without switching it off; Solo makes the arp a member of the solo set, so it plays alongside soloed rows and mutes everything unsoloed. DROP or SUB (from the Ball drop screen, the focused synth): the same rows, each that synth's own. LIVE (from the Wireless page): Level, Key, Unison (dive), Glide; `< Back` returns to the Wireless page. DRONE (from the drone screen): Unison (dive) alone; the sub drone stays a single sine. Their Unison page edits that voice's own unison, with the same rows and limits as a track's (the arp's, the drop's and the drone's are saved with the project, the live voice's lasts the session) |
| Unison (dive from the Layer page's Unison row; LAYER scope writes every track, TRACK scope one; the ARP, LIVE, DROP/SUB and drone entries open the same page on their own voice) | Unison (On/Off, one detent; Off keeps every other row), Count (copies per voice, up to the patch's ceiling, steps in multiples of the Stack's note count), Detune (0-99 cents, 1 per detent: the spread of each note's copies; at 0 with more than one copy per note the copies sit at one pitch and comb, so one copy per note is the clean setting there), Stack (the notes the copies are dealt over, one detent each: Off, Oct, Sub, Oct+Sub, 5th, Power (root, fifth, octave), 2xOct, 4th, Major, Minor, Harm3 (1:2:3), Harm4 (1:2:3:4); changing it snaps Count down to a multiple of its note count), Shift (-100..+100 %, 1 % per detent: each note's copies from all flat through centred to all sharp), Spread (0-100 %, stereo width; n/a while Stereo is Off), Blend (0-100 %: level of a note's outer copies, 100 = equal), Frame (0-100 %, 1 % per detent: the part of the wavetable a note's copies fan over, each copy reading its own frame around the row's; the copies of one Stack note on one side fan, so it needs two or more copies per note on that side, which Stereo halves; Shift does not move the fan; wavetable rows only, n/a elsewhere), Stereo (On: each note's copies alternate between a left and a right cluster osc; Off: one centred osc), Phase (Fixed: every note restarts the copies the same way; Random: new start phases for every copy but the first on each note-on, so a note's level and image vary note to note; no effect where an osc carries a single copy, Stack Off at Count 2 with Stereo On). A fresh row reads Off, Oct+Sub, Count 3, Detune 0, so one detent On gives sub, note and octave. On a Juno patch the copies are mono clusters on the patch's pulse and saw oscs, Count up to 6 (so a two- or three-note Stack can carry a detuned pair per note), and Stereo and Spread read n/a |
| PCM (dive from the Layer page's PCM row) | Mode: DFLT (the engine default, one-shot), PLAY, LOOP, LOOPST, FRVR, for the Track row's drum track |
| Chords | Slot list CH1..CH8; a slot opens Root, Type, Clear. Every edit commits at once and auditions |
| Bounce | Shape rows Slot, Max (1, 2, 4, 8, 16 bars), Fmt, Tail, After, then Mem (read-only: the bounce's size, `ok` or `full`). Rec: `Start`; a click arms it (`Waiting` until the next pattern-period boundary), a click while waiting cancels, a click while recording (`Rec <n>/<max>`) stops it at the next boundary (`End`), then `Tail` and `Done`; a refused arm names why (`play first`, `slot used`). Cancel, Undo bounce. Four rows per clip slot: Clip n (play/mute), Clip n Lvl (5 % per detent), Clip n Tempo (Stretch / Vari), Clip n Clr. Sample (`Arm T<track>`, `Rec!`, `Rec <pct>%`, `Assign?`, one click per stage) and Smp Cancel |
| Prog Gen | Root, Scale, Arp Q, Style, Len, Bars, Ext, Var, Seed, Generate, Undo |
| Dynamics (dive from the FX hub) | The note-keyed duck: every note-on of one drum track lowers the chosen buses, after their FX, so reverb and echo tails pump too. Duck (OFF / ON; turning it on turns the Drums bus's Split on; `Needs Split` while it is on and Split is off, when it does nothing), Mode (Duck / Gate: Gate turns the duck into a kick-keyed gate, below; the Duck, Duck Src and Duck <bus> rows are then named Gate, Gate Src and Gate <bus>), Duck Src (Trk 1..5, the drum track whose hits key it), Shape (>: opens the duck shape graph, below), Depth (0..30 dB), Attack (0.0..50.0 ms; 0.1 ms per detent below 2 ms, 0.5 below 10 ms, then 1), Hold (0..500 ms, 10 ms per detent), Rel Mode (Free / Sync), Rel Note (1/2..1/32D, in brackets and read-only in Free: the release lasts that note at the current tempo, at most 2000 ms; `*` marks a note the 2000 ms cap shortens), Release (10..2000 ms; 10 ms per detent below 200, 50 below 1000, then 100; read-only in Sync, where it shows the synced length in brackets). Attack and release are the time the gain takes to cover 90 % of its way: the duck reaches Depth in the attack time and is back within 10 % of the depth after the release time, on a curve in dB that moves fastest at the start. Hold keeps the depth for that long after the attack before the release starts. Each compressor's envelope works the same way. Duck Main, Duck Drones, Duck Clips (OFF / ON: which buses it lowers; the Drums bus is never ducked), Vel (ON: the depth scales with the hit's velocity). In Gate mode the same rows set a gate that opens on each hit: the chosen buses sit at -Depth between hits, a hit opens them to their normal level over Attack, Hold keeps them open, and Release closes them back to -Depth; with Vel ON a softer hit opens them less. The gate never raises a bus above its normal level, and while it is off or waits for Split every bus plays at its normal level. Then the master limiter, which keeps the summed output under a ceiling so it stays out of the output's soft clip at any master volume and trim: Limiter (OFF / ON; while it lowers the level, ON with the gain reduction of the last block, e.g. `ON -2.4 dB`; `No RAM` if it could not get its buffer at boot), Ceiling (-12.0..0.0 dB under the soft clip's knee, 0.5 dB per detent; the knee is 0.9 of full scale, so the default -0.5 dB is -1.4 dBFS at the output), Lim Release (10..1000 ms, 10 ms per detent: how fast the level returns), Lookahead (ON: every bus is delayed 0.67 ms so a peak is caught before it passes the ceiling; OFF: no delay, and a peak right at a block's start can pass the ceiling into the soft clip's knee). Saved with the project; a project from before them loads with the duck and the limiter off, and one from before Mode in Duck mode |
| FX | Hub: one dive row per AMY bus (Bus 1 Main, Bus 2 Drums, Bus 3 Drones, Bus 4 Clips; buses 2-4 show ON / OFF for whether anything renders there), then Dynamics. A bus row opens that bus's page, in effect-chain order: Split (a toggle on buses 2 and 3, read-only on 1 and 4), the distortion rows, EQ, chorus, echo, reverb, the compressor, Level (the bus trim, 0..200 %). Compressor rows: Comp (OFF / ON with the gain reduction it applies now, `ON -4.2` in dB), Comp Thr (-48..0 dB re the mix's full scale), Comp Ratio (1.0:1..20.0:1, 0.5 per detent below 4:1, 1.0 above, then inf:1), Comp Knee (0..12 dB), Comp Atk, Comp Hold, Comp Rel Mode, Comp Rel Note, Comp Rel (the compressor's envelope: ranges, steps and timing as the Dynamics page's Attack, Hold, Rel Mode, Rel Note and Release; Comp Hold keeps the gain reduction for that long after the level last asked for it before the release starts; defaults 5.0 ms, 0 ms, Free, 1/8, 120 ms), Comp Makeup (0..24 dB), Comp Mix (0..100 %, 5 % per detent: the compressed gain blended with the dry signal), Comp SC (Self, or Bus 1..4 by name: the bus whose signal, after its FX and before any dynamics, drives the compressor), Comp SCF (OFF, LP 1..100 from 20 kHz down to 60 Hz, HP 1..100 from 20 Hz up to 2 kHz: a filter on the key only; 1 per detent below 10, then 5). Saved with the project; a project from before it loads with every compressor off |
| Settings | Preset FX, Stop (RING / CUT / CUT 1/4 / FADE), Fade (1/4, 1 BAR, 2 BAR, 4 BAR), Start (TAILS / SILENT), Phrase (OFF, 2, 4, 8, 16, 32 BAR: the bars per phrase of the Mixer header clock, display only; saved with the project) |
| Projects | Storage line, Templates.., then one row per slot (see below) |
| Wireless | BLE MIDI on/off (click), Status (read-only), Source (click toggles WAVE / PATCH), Patch (click to edit, turn cycles), Glide (click to edit, 1 ms per detent) |

### Projects page

| Step | Input |
|---|---|
| Enter a slot | Click the slot row. The action defaults to Load |
| Choose an action | Turn: Load, Save, Ren, Del, Exit |
| Run it | Click. Save on a used slot arms on the first click and saves on the second |
| Rename | Turn cycles the alphabet (A-Z, 0-9, space, `-`, `#`), click advances to the next character, `#` commits early |
| While naming | Button 1 saves, Button 2 discards |
| Open the templates | Click Templates..: `< Back` (returns to the Templates.. row), then one row per built-in template |
| Load a template | Click the template row (the action reads Load), click again. It replaces the current project; save it into a slot to keep edits. Templates have no Save, Ren or Del |

Results show inline in the slot or template row's value until the cursor
leaves it. A reopened Projects page comes back disarmed, on the project list.

## ADSR (graph) editor

Opened with SHIFT + Button 1. Opens on the EG0 (amp) page. Points are
selected and adjusted with the encoder.

| Input | Action |
|---|---|
| Encoder turn, selecting | Move between the envelope points (clamped at the ends) |
| Encoder click | Enter / leave adjusting the selected point. The sustain point cycles level, then time (when explicit decay is on), then back to selecting. In a sub-mode (below): leave the sub-mode |
| Encoder turn, adjusting | Change the point's value. Time steps scale with the segment length. The axis switches between a 2 s and a 15 s range on its own |
| Button 1 (press) | Cycle the shown envelope's curve type: Normal, Linear, DX7, TrueExp |
| Button 2 (press) | Cycle the sub-mode: off, AMP (amplitude trim, 5 % steps; live voice and drone only - a sequencer row sets its level on the Layer page's Level row, the arp and the drop synths on their entry's Level row), SWG (layer swing; melodic rows reading the layer block, EG0 page only), then one stop per routing target PIT / CUT / DRV / MIX, plus SCN on a wavetable patch, on every target. The EG1 page starts straight on the target stops |
| SHOULDER (press) | Target stop up: flip the sign of that depth |
| Button 3 (tap) | Next editor: EG0, EG1, Filter, LFO1, LFO2 (while open), DIST, back to EG0 |
| Button 0 (tap) | Commit and close |
| Button 0 (hold) | Cancel (restores the stored state) and close |
| SHIFT + Button 1 | Commit and close |
| SHIFT + Button 2 | Release the open tab (EG0 or EG1) to the patch |
| SHIFT + Button 3 | Flip the voice-block source |

Routing depth steps per detent: on PIT 0.01 octave below 0.2, 0.05 from 0.2 to 1.0, 0.25 from 1.0 (turning back toward 0 takes the finer step at a boundary: 1.00 -> 0.95, 0.20 -> 0.19); 0.05 on MIX and SCN, 0.25 octave on CUT and DRV.
Live preview: edits sound at once; cancel restores.

## Duck shape graph

Opened by clicking the Dynamics page's Shape row. The duck drawn as the gain
it takes away: up from 0 dB at the bottom to Depth (the top is 30 dB) over
Attack, flat over Hold, down to 0 over Release. In Gate mode the picture is
the same and a rise is the gain let through: the bottom is the -Depth floor,
the top of the shape the bus at its normal level. The segments are straight
lines through the set times; the duck itself follows a curve that covers
90 % of each move in its time. Points A (attack end), H (hold end) and R
(release end). With Rel Mode on Sync, R sits at the synced release length
and does not move. The time axis
is linear and spans one beat at the current tempo, or the fewest whole beats
that hold Attack + Hold + Release; a dotted line marked K stands on every
beat, where the next kick of a four-on-the-floor lands. A tempo change while
the graph is open rescales it.

Top bar: `DUCK Trk<n>` (Duck Src; `GATE Trk<n>` in Gate mode), the selected point's values (`A5.0ms -9dB`,
`H20ms`, `R200ms`; on A while adjusting, `>` marks the value the encoder
moves), and under the label the shape's length in beats at the current tempo
(`0.48b`), or `OFF` / `SPLIT` while the duck is off or waits for the Drums
bus's Split (the graph still edits the values).

| Input | Action |
|---|---|
| Encoder turn, selecting | Move between A, H and R (clamped at the ends) |
| Encoder click | Enter / leave adjusting the selected point. On A: depth, then attack time, then back to selecting |
| Encoder turn, adjusting | A depth: 1 dB per detent (0..30 dB). A, H, R time: the segment grows or shrinks about 8 % per detent, by at least 0.1 ms (Attack, 0.0..50.0 ms) or 10 ms (Hold 0..500 ms, Release 10..2000 ms), and lands on that step. R does not move while Rel Mode is Sync |
| Button 3 (tap) | Back to the Dynamics page, on the Shape row, keeping the values |
| Button 0 (tap) | The same |
| Button 0 (hold) | Cancel: restore the four values the graph opened with, and go back |

Every step writes its row's value at once, so the change is heard while the
loop plays, and the Depth, Attack, Hold and Release rows show the same
numbers. Moving a point changes only its own segment: the later points move
with it.

## Filter editor

| Input | Action |
|---|---|
| Encoder turn, browsing | Move the cursor (wraps): cutoff, resonance, then on KS patches feedback and pluck duty, then type, enable |
| Encoder click | Enter / leave editing the cursor row |
| Encoder turn, editing | Cutoff: 1 semitone per detent. Resonance: 0.02 of range. Feedback: log detents. Duty: 0.01. Type: LPF24, LPF, PHASER, NOTCH, HPF, BPF. Enable: toggles |
| Button 1 (press) | Toggle the filter on / off |
| Button 3 (tap) | Next editor |
| Button 0 (tap / hold) | Commit / cancel and close |
| SHIFT + Button 1 / 2 / 3 | Commit and close / release to patch / flip source |

## LFO editor

Every voice has two LFOs. The editor opens on LFO1. LFO2 is collapsed by
default; Button 2 opens it, which adds an LFO2 page after LFO1 (Button 3
steps LFO1, LFO2, then DIST). Open and on are separate: Button 2 opens and
collapses LFO2, Button 1 or the EN chip turns the shown LFO on and off. A
collapsed LFO2 keeps its settings, and both LFOs are saved with the project.
LFO2 needs a patch with an LFO target map (not the piano); elsewhere Button 2
does nothing.

While FILTER is a checked target and the surface's filter is on, the header
shows the cutoff range the LFO sweeps, as low-high Hz (e.g. "550-2.2k").
While LFO2 is open, the LFO1 header shows a "2" chip left of EN: inverted
while LFO2 runs (on, with targets), outlined while it is off. The LFO2 page
has the same layout under the title LFO2. On a Juno or DX7 patch, whose own
LFO uses the slot LFO2 takes, the LFO2 page shows a struck "P" chip: LFO2
replaces the patch LFO while it is open, also while it is off. Collapsing
LFO2 gives the patch LFO back (a sequencer row reloads its layer for it).

Each target belongs to one LFO. A target the other LFO drives shows that
LFO's number ("1" or "2") instead of its checkbox; checking it moves the
target to this LFO.

| Input | Action |
|---|---|
| Encoder turn, browsing | Move the cursor (wraps) over the seven target checkboxes (Filter, Amp, Pitch, Pan, Scan, Drive, Mix; the list scrolls, five rows at a time), then Wave, Rate, Depth, Flt oct, Wobble rate, Wobble depth, Wobble mode, Enable |
| Encoder click | Checkbox, Enable, Wobble mode: toggle / cycle directly. Other rows: enter / leave editing |
| Encoder turn, editing | Wave and Rate: cycle. Depth: 1 % steps up to 10, then 5 %. Flt oct: quarter octaves. Wobble depth: whole dB |
| Button 1 (press) | Turn the shown LFO on / off |
| Button 2 (press) | LFO1 page: open LFO2 (it turns on; its settings are kept) or collapse it. LFO2 page: collapse LFO2 and return to LFO1 |
| Button 3 (tap) | Next page or editor: LFO1, LFO2 while open, then DIST |
| Button 0 (tap / hold) | Commit / cancel and close |
| SHIFT + Button 1 / 2 / 3 | Commit and close / release to patch (on the LFO2 page: collapse LFO2) / flip source |

SHOULDER does nothing here.

## DIST editor

| Input | Action |
|---|---|
| Encoder turn, browsing | Move the cursor (wraps): Type, Drive, Bits, Rate, Mix |
| Encoder click | Enter / leave editing (every row is multi-value) |
| Encoder turn, editing | Type: cycle the eight stage sets (OFF is the bypass). Others: one step per detent |
| Button 3 (tap), Button 0 (tap / hold), SHIFT chords | As in the LFO editor |

## Mixer screen

The overview starts with the transport row, named `PLAY` while stopped and
`STOP` while playing; its value cell reads `..` while a stop is armed or
fading. The page opens on the row below it. Then one row per sound source: MAST (master
volume), DRUM (layer 0), L2..L4 (the melodic layers), ARP, DRON (the drone), and LIVE and
CLP1 / CLP2 while the live voice and those clip slots exist, then FADE, the
fade length, and LINK, the active link group A..C (both overview only). A
layer row dives
into its track rows (the drum layer's by role, LOW..AUX; a melodic layer's
T1..T5). Each row shows a bar (the fader position) and an M cell: `M` filled
for the mixer's mute, `m` when only the Layer page's (or the arp's) own mute
is on. While a row fades, a tick on its bar marks the target. A row in a
link group shows the group letter at the right end of its bar. A fade on any
member of a group fades every member the same way, each from its own level,
from the same bar line; members already there or already heading there are
left alone. Links are saved with the project. Up to three quick
cells follow (source rows, the track rows in a layer's dive included), each
a fixed setting of the row's source; two show at a time, and in PARAM mode
the two visible cells follow the selection (the ARP row scrolls to RPT). The
cell shows the value and, while it is selected in PARAM mode, the title
shows its name (`MIXER  CUT`):

| Row | Q1 | Q2 | Q3 |
|---|---|---|---|
| Melodic layer | CUT: every row's filter cutoff, a semitone per detent | GAT: layer gate, the Layer page's Gate steps | - |
| Drum layer | SWG: layer swing, 2 per detent, 0..66 | - | - |
| Track (layer dive) | RPT: repeat rate 1, 2, 4, 8 loops, one value per detent, clamped; the row plays its first loop and is silent for the rest | - | - |
| ARP | OCT: octaves 1..4 | GLD: glide ms, 5 per detent, 0..100 | RPT: repeat rate 1, 2, 4, 8, one value per detent, clamped; one loop is one bar, the arp plays the first bar of every N |
| DRON | RT: root note | CUT: filter cutoff, a semitone per detent | PAT: gate pattern |
| LIVE | GLD: glide ms, 5 per detent, 0..100 | CUT: filter cutoff, a semitone per detent | - |

| Input | Action |
|---|---|
| Encoder turn | LIST mode: move the cursor (clamped); five rows show at a time. PARAM mode, not editing: select among the cursor row's quick cells (clamped, never leaves the row; the two visible cells follow the selection). PARAM mode, editing: step the selected cell (table above), clamped |
| SHIFT hold + turn | Fader position of the cursor row in 5 % steps, 0..100 (MAST included), in either mode; cancels a fade on that row. PLAY row: nothing. FADE row: the fade length, one step per detent through 1, 2, 4, 8, 16, 32 bars. LINK row: the active link group, A..C (clamped). The bar is inverted while SHIFT is held |
| Encoder click | LIST mode: on PLAY, the transport toggle (as Button 0 hold); on a layer row, open its track rows; on LINK, clear every link; other rows, nothing. PARAM mode: start / stop editing the selected cell (outlined while selected, filled while editing) |
| Button 1 (press) | Toggle the mixer mute of the cursor row (not MAST, not PLAY, FADE or LINK) |
| SHIFT + Button 1 | Put the cursor row in the active link group (LINK row), or take it out when it is already in that group; a row in another group moves to this one. Not PLAY, FADE or LINK |
| Button 2 (press) | Toggle LIST <-> PARAM mode on the cursor row. Nothing on a row without quick cells (PLAY, MAST, FADE, LINK, the clips). Entering selects the first cell, not editing |
| SHIFT + Button 2 | Fade the cursor row (MAST included, not PLAY, FADE or LINK), and with it every other member of its link group: from above 0, to 0 over the FADE length from the next bar line (at once while stopped); from 0, back to where the last fade-out started (100 if none). During a fade that has not moved yet (waiting for the bar line): flip it, an out becomes a cut to silence and a fade in from 0 to the old level, an in becomes an out from that level; once it moves: turn it around from where it is, starting at once |
| Button 3 (tap) | In a layer's track rows: back to the overview, on the row it was opened from, in LIST mode. Elsewhere: menu |
| SHOULDER (tap) | Open the menu on its main list, from anywhere on the page; an open dive stays, so returning lands where you were |
| Button 0 (tap / hold) | Cycle the active layer / play-stop |

PARAM mode stays inside the cursor row: the turn cannot move to another row
until Button 2 returns to LIST mode.

While the transport plays, the header shows the clock at its right as
`bar.16th`: `1.1` is the first bar line after Play, the 16th counts 1..16,
and the count-in before it shows as bar 0 (`0.1` .. `0.16`). With the
Settings page's Phrase set to N bars it reads `phrase:bar.16th`, the bar
counting 1..N within the phrase (`3:2.4`); the count-in stays `0.x`.

## Arp screen

| Input | Action |
|---|---|
| Encoder turn, browsing | Move the cursor (clamped) over Enable, Mode, Octaves, Rate, Gate, Portamento, Quant mode, then the slots |
| Encoder click | Enter / leave editing |
| Encoder turn, editing | Change the value. Gate: 5 % steps. Portamento: 1 ms. A slot: chromatic note; below the floor clears it; from empty, up seeds the root and down sets REST |
| Button 1 hold + turn | Cycle the arp's own patch |
| Button 0 (hold) | Play / stop. A tap does nothing |
| Button 2 | Ignored |
| Button 3 (tap) | Menu |
| SHIFT + Button 0 (press / hold) | Toggle the arp's solo / clear every solo (Global gestures) |
| SHIFT + Button 1 | Open the ADSR editor on the arp |

## Ball drop screen

A two-row header in the yellow band over a field of 15 x 8 cells in the
blue band. Balls drop from the spawner
(the chevron at the top of column 7, the center) once per Rate; every segment they hit
plays a note on the DROP synth (the bottom row is Root, each row up Step
scale degrees higher), and a ball crossing the jackpot cells plays the SUB synth at
its own root; place jackpot cells one at a time, anywhere, as many as you
like (adjacent cells form one region, separate ones fire separately, all on
the SUB). The loop (Bars long) is simulated from the seed and repeats
until an edit or a reroll changes it. It has no seam: balls still bouncing
at the loop's end land on into its start. A field busier than the loop's
note budget loses its softest hits, spread over the whole loop. The header reads ON/OFF (MUTE when the focused synth is
muted), the focus (DROP or SUB), the focused synth's patch and root, and the scale on
its first row; the loop bars, the seed (a `*` when frozen), the rate, the
step and the bounce on its second. Scale is what the rows walk: GLOB (the
main menu's scale and root; chromatic while the quantizer is off), CHRD (the
playing progression chord's scale and root, GLOB while no chord is applied),
or one of the drop's own scales on its Root (CHRM, MAJ, MIN, DOR, PHRY, LYD,
MIXO, mPNT, MPNT, HMIN, LOCR, WHOL). Step (R+1 to R+4) is how many scale
degrees each row up adds. Bounce is how much speed a ball keeps at each bounce on a plain or
split segment, and with it each bounce's air time against the last: B.50
halves it every bounce (after the one-beat first fall: 1, 1/2, 1/4, 1/8
beat), B.70 is the default, B.71 halves it every second bounce, B.85 rolls
into long trills. The
screen opens with the cursor on ON/OFF. The boot field is a floor under the
spawner and a jackpot cell above it, so ON plays at once.

| Input | Action |
|---|---|
| Encoder turn, browsing | Move the cursor over the header fields (ON/OFF, focus, root, scale, bars, seed, rate, step, bounce), then the cells, row by row |
| SHOULDER (hold) + encoder turn | Move the cursor by rows: down from the header lands on the top row under the spawner, up from the top row returns to ON/OFF |
| Encoder click | Enter / leave editing |
| Encoder turn, editing | A header field: change its value (the seed field rerolls). A cell: rotate the segment there (8 angles) |
| Button 0 (tap) | Place a plain segment on the cursor cell, or remove the one there |
| Button 0 hold + turn | Rotate the segment under the cursor |
| SHIFT + turn | Cycle the segment's type: plain, split (a rod across the bar: balls leave left or right by its ratio), damp (dotted: ends the ball) |
| SHIFT + Button 0 hold + turn | On a split segment: its ratio, 5 % steps; the rod moves with it, its distance from the bar's left end (top end when vertical) being the share sent left (the release then leaves the seed alone) |
| Button 1 (tap) | Focus the other synth (DROP / SUB): what the patch gesture, the root field and the Layer entry address |
| Button 1 hold + turn | Cycle the focused synth's patch |
| Button 2 (tap) | Place a jackpot cell on the cursor, or remove the one there (on the release; a long hold, or a turn while it is held, cancels the tap, and the turn does nothing else) |
| Button 0 (hold) | Play / stop, unless the hold turned something |
| Button 3 (tap) | Menu |
| SHIFT + Button 0 (press / hold) | Reroll the seed / freeze or unfreeze it, on the release |
| SHIFT + Button 1 | The ADSR editor on the focused synth; Button 3 cycles to EG1, filter, LFO, LFO2 and DIST as on every instrument |
| SHIFT + Button 3 | The Layer page's DROP or SUB entry, the focused synth's own: Level, Key, Mute, Solo, ClrSolo, Unison, Gate, Glide |
| SHIFT + Button 2 | Cursor on a segment: open its popup, titled with the cell (`SEG C<col> R<row>`, row 1 at the top). Pitch: semitones added to the row's note, 1 per detent, +/- `SEQ_STEP_PITCH_OFS_MAX`. Vel: points added to the hit's velocity, 5 per detent, +/- `SEQ_STEP_VEL_ADJ_PCT_MAX` (the sum stays within 0..100 %, so a low enough value silences the hit). Turn, click and close as in the Step Trig popup: Button 0 (tap or hold), Button 3 (tap) or SHIFT + Button 2 close it. It closes on its own when the segment goes |

## Drone screen

A scrollable parameter list.

| Input | Action |
|---|---|
| Encoder turn, browsing | Move the cursor (clamped) |
| Encoder click | Enter / leave editing |
| Encoder turn, editing | Change the value |
| Button 1 hold + turn | Cycle the drone's patch; the full patch name shows in a banner while the button is held |
| Button 0 (hold) | Play / stop. A tap does nothing |
| Button 2 | Ignored |
| Button 3 (tap) | Menu |
| SHIFT + Button 3 | The Layer page's DRONE entry: the Unison dive for the drone's main synth |
| SHIFT + Button 1 | Open the ADSR editor on the drone. Editors then cycle EG0, EG1, Filter, LFO1, LFO2 (while open), DIST |

The PATCH row names the drone's patch and, while editing, cycles the same
patch list as Button 1 hold + turn. LEVEL and DUCK set
the gate's on and off levels, and the PATTERN row draws its 8 steps (filled =
open). Its STUTTER row switches the gate off: the drone then holds LEVEL, and
DUCK, RATE, GATE, SWING, PATTERN and BLIP keep their values in parentheses
until it is on again. Its filter, its sweep (the LFO editor's FILTER target) and its
distortion live in the shared editors.

The FOLLOW row after CHORD (wraps) sets how the drone follows
the chord progression: OFF plays its own ROOT and CHORD, ROOT moves its own
chord shape onto each progression chord's root nearest its ROOT, CHORD does
the same with the progression chord's type (the CHORD row then reads
"(prog)").

## Prog screen

| Input | Action |
|---|---|
| Encoder turn, browsing | Move the cursor (wraps): enable row, the entries, the apply-mode row |
| Encoder click | Enable row: toggle the progression. Apply row: toggle INST / BAR. Entry row: enter editing at Root; each further click moves Root, Type, Duration, then leaves |
| Encoder turn, editing | Root: 12 pitch classes. Type: chord types. Duration: 1, 2, 3, 4, 8, 16 bars |
| Button 1 (press) | Delete the entry under the cursor |
| Button 2 (press) | Append an entry |
| Button 0 (hold) | Play / stop. A tap does nothing |
| Button 3 (tap) | Menu |

While the progression is on, each melodic row follows it by its Layer page
Follow setting: CHORD voices the row onto the live chord (the default), ROOT
keeps the row's scale line and moves it by the nearest interval to each
chord's root, OFF ignores the progression.

## FM screen

Requires `CONFIG_SYNTH_CUSTOM_FM`. Two pages over the selected operator,
flipped with SHOULDER; each page keeps its own cursor.

Page 1: one cursor walks the six operator boxes (selecting as it goes), then
the panel rows RAT, LVL, TO, FB, ALG of the selected operator. The RAT row
shows `RAT 2.00` for a ratio operator and `FIX 440` for a fixed-frequency one,
and adjusts like page 2's coarse cell. The TO row shows `TO  OP1` for one
target and the target labels for several: `TO 1+2+3` up to three, `TO 1234`
above that. A muted operator's box is struck diagonally.

Page 2: the selected operator's frequency and 4-level envelope, `MUTE` in the
title while it is muted. Cursor stops, in order: OP, FRQ, coarse, fine, R1,
L1, R2, L2, R3, L3, R4, L4. From L4 a note moves to L1 at rate R1, then to L2
at R2, then to L3 at R3, and holds L3; the release returns to L4 at R4. Levels
are DX7 levels (0.75 dB per step, 99 full, 0 silent). Rates are DX7 rates
(0..99, higher is faster; six steps halve the time). A rate is a slope: at the
same rate a segment between levels close together is over sooner than one
between levels far apart, and a segment between equal levels takes no time.
The plot shows the resulting shape.

| Input | Action |
|---|---|
| Encoder turn, browsing | Move the cursor (clamped) |
| Encoder click, page 1 | On a box: jump to its RAT row. On FB when the selected operator is not the feedback operator: make it the feedback operator. On another row (or FB on the feedback operator): enter / leave adjusting |
| Encoder turn, adjusting, page 1 | RAT: coarse, as below. LVL: 5 %. TO: one target operator or OUT, replacing any set of targets. FB: 5 %, 0..120 %. ALG: step the algorithm |
| Encoder click, page 2 | FRQ: toggle RAT / FIX (seeded from the operator's pitch at A4). Other cells: enter / leave adjusting |
| Encoder turn, adjusting, page 2 | OP: select OP1..OP6. Coarse: ratio mode steps the curated ratios, keeping the fine offset; fixed mode 1 semitone. Fine: 0.1 Hz (ratio mode shown as Hz at A4). R1..R4: 1. L1..L4: 1 |
| Button 2 (press) | Mute / unmute the selected operator (not saved) |
| SHOULDER (tap) | Flip the page |
| Button 1 (press), page 1 | Start linking from the selected operator (below). Page 2: nothing |
| SHIFT + turn | Step the algorithm, as the ALG row does |
| Button 0 (tap / hold) | Cycle the active layer / play-stop |
| Button 3 (tap) | Menu |

Ratios clamp to 0.25..20, fixed frequencies to 1..9772 Hz.

### Linking

Linking sets which operators the selected operator (the source) modulates,
so one operator can modulate several. While linking, the title reads
`LINK OP<n>`, the source box and the link cursor's box are framed, and the
panel cursor is hidden.

| Input | Action |
|---|---|
| Encoder turn | Move the link cursor over the boxes (clamped) |
| Button 1 (press) | Click the box under the link cursor (rule below) |
| Button 3 (tap), encoder click | End linking |
| SHOULDER (tap) | End linking and flip the page |
| Button 2 (press) | Mute / unmute the source |
| SHIFT + turn | Ignored |

Clicking the source's own box does nothing. Until a click has been accepted,
a click replaces the source's targets with that operator, as TO does; this
includes a first click on a member of a fan-out seeded from a table
algorithm, which replaces the whole set. After that, a click on an operator
outside the set adds it, and a click on a member removes it unless it is
the only target.

Linking reaches operators only: making the source a carrier (OUT) stays on
the TO row. A click that would close a loop, or that needs a third
modulation bus, is refused and changes nothing; the title shows
`LINK: LOOP` or `LINK: NO BUS` until the next turn or click. Boxes whose
click would be refused have a dotted outline. A source that is the only
carrier refuses every link with LOOP, since a graph with no carrier is a
loop. An accepted click switches ALG to CUST and sounds at once.

## WT screen

Requires `CONFIG_SYNTH_CUSTOM_WT`. Edits the one custom wavetable, patch 288
(`Wavetable: Custom`), shared by every row, the arp and the drone on that
patch and saved with the project. The table morphs through three keyframes:
A (frame 0), M (frame 32) and B (frame 63). Each keyframe has five rows, plus
one global row (HRM):

| Row | Range | Meaning |
|---|---|---|
| SHP | 0..100 | Shape: the synced waveform, saw at 0 to square at 100 |
| WID | 10..90 | Width: pulse width of the square part in percent, 50 = symmetric square. No effect at SHP 0 |
| BRT | 0..10 | Bright: slope above the sync harmonic; 10 leaves the waveform as is, 0 rolls off steeply. |
| SYN | 1.0..8.0 | Hard-sync ratio; whole numbers are that many waveform periods per cycle. |
| PK | off, 2..63 | +12 dB formant bump on that harmonic |
| HRM | 63 / 31 / 15 | Harmonics: how many harmonics every frame may hold, shown with the highest note that then plays without aliasing: `63 F#4`, `31 F#5`, `15 G6`. More harmonics is brighter and lowers that note. Notes above G6 alias at every setting. The cell has no label on screen |

The screen has no title. The top band holds, left of a vertical border, the
tabs `A M B S` (the focused one filled) above the harmonics cell, and right
of it the focused keyframe's rows: SHP and WID on the first line, BRT, SYN
and PK on the second. Below, the waveform spans the full width: the focused
keyframe as a line, the other two as dotted traces. It updates when the
rebuild after an edit finishes. Cursor stops, in order: SHP, WID, BRT, SYN,
PK, HRM; they apply to the focused keyframe.

The S tab is a scan viewer: the parameter cells give way to a `FRAME`
readout and a ruler with ticks on frames 0, 32 and 63, and the waveform
shows that one frame of the table with no other trace. A click swaps the
waveform for the frame's harmonics as bars: harmonic 1 on the left up to the
harmonic count (63, 31 or 15 bars, widened to fill the screen), 60 dB from
top to bottom, dotted lines 20 and 40 dB below full scale. The tab only
changes what is drawn; no parameter and no sounding note follows it.

| Input | Action |
|---|---|
| Encoder turn, browsing | Move the cursor (clamped) |
| Encoder click | Enter / leave adjusting |
| Encoder turn, adjusting | Change the value by one step (SYN 0.1, WID 1); PK steps off <-> 2 |
| SHOULDER (tap) | Focus the next tab, A -> M -> B -> S -> A; the cursor stop, adjusting state and scan frame stay |
| Encoder turn, S tab | Step the displayed frame, 0..63 (clamped). Button 1 and Button 2 do nothing there |
| Encoder click, S tab | Flip between the frame's waveform and its harmonics |
| Button 1 (press) | Copy the focused keyframe to the next one: A -> M, M -> B, B -> A. HRM: nothing |
| Button 2 (press) | A or B: reset it to the saw (SHP 0, WID 50, BRT 10, SYN 1.0, PK off). M: set it to the halfway blend of A and B, which makes the table a plain A-to-B morph. HRM: back to 31 harmonics |
| SHIFT + turn | Same as a plain turn |
| Button 0 (tap / hold) | Cycle the active layer / play-stop |
| Button 3 (tap) | Menu |

## DEV screen

Requires `CONFIG_SYNTH_DEV_MENU`. Volatile controls and diagnostics; not
persisted.

| Input | Action |
|---|---|
| Encoder turn, browsing | Move the cursor (wraps). Row 0 is `< back` (`< menu` on the root page) |
| Encoder click | Submenu row: enter. Action or toggle row: run it. Value row: enter / leave editing. Readout: nothing |
| Encoder turn, editing | Change the value |
| Button 3 (tap) | Menu |

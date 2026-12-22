#pragma once

#include "seq_chords.h"   /* SEQ_CHORD_MAX_NOTES for the chord tag-space math */
#include "synth_slots.h"  /* the AMY synth slot map (single source of truth) */
#include "arp_core.h"     /* ARP_MAX_SLOTS / ARP_OCT_MAX size the arp tag block */

/* ── Kconfig defaults ────────────────────────────────────────────────────── */
#ifndef CONFIG_SEQ_QUANTIZER_DEFAULT_ENABLED
#define CONFIG_SEQ_QUANTIZER_DEFAULT_ENABLED 1
#endif
#ifndef CONFIG_SEQ_QUANTIZER_DEFAULT_ROOT_NOTE
#define CONFIG_SEQ_QUANTIZER_DEFAULT_ROOT_NOTE 60
#endif
#ifndef CONFIG_SEQ_QUANTIZER_DEFAULT_SCALE
#define CONFIG_SEQ_QUANTIZER_DEFAULT_SCALE 3
#endif
#ifndef CONFIG_SEQ_MELODIC_EXPRESSIVE_DEFAULTS
#define CONFIG_SEQ_MELODIC_EXPRESSIVE_DEFAULTS 1
#endif
#ifndef CONFIG_SEQ_MELODIC_ENVELOPE_ENABLED
#define CONFIG_SEQ_MELODIC_ENVELOPE_ENABLED 1
#endif
#ifndef CONFIG_SEQ_MELODIC_PATCH
#define CONFIG_SEQ_MELODIC_PATCH 138
#endif
#ifndef CONFIG_SEQ_ENV_DEBUG_DUMP
#define CONFIG_SEQ_ENV_DEBUG_DUMP 0
#endif

/* ── Timing ──────────────────────────────────────────────────────────── */
#define SEQ_TICKS_PER_STEP    (AMY_SEQUENCER_PPQ / 4)
/* Max swing: percent of one step by which odd 16ths are delayed. Mirrors
 * DRONE_SWING_MAX and must stay < 100 so a swung note-on never crosses into the
 * next step's slot. The Digitakt 50-80% scalar maps to 0-60 here. */
#define SEQ_SWING_MAX         66
/* Delay in ticks that swing_pct gives an odd step. Integer floor, so pct values
 * that land on the same tick play identically (8 distinct delays at 48 PPQ). */
#define SEQ_SWING_TICKS(pct)  (((uint32_t)SEQ_TICKS_PER_STEP * (uint32_t)(pct)) / 100u)
/* Smallest swing_pct whose delay is `ticks`: the inverse, for per-tick editors. */
#define SEQ_SWING_PCT_FOR_TICKS(ticks) \
    ((uint8_t)(((uint32_t)(ticks) * 100u + SEQ_TICKS_PER_STEP - 1u) / SEQ_TICKS_PER_STEP))
/* A musical bar = 16 steps. Fixed regardless of layer length so the bar
 * counter and repeat-rate are independent of which layers are active. */
#define SEQ_TICKS_PER_BAR     (16u * SEQ_TICKS_PER_STEP)
/* Per-step micro-timing range in sequencer ticks, folded in at the
 * step->absolute-tick conversion on both emit paths (sequencer_emit_step() and
 * trig_schedule_ratchets()). +-6 is half a step - a strong but musical
 * push/drag, safely below the smallest loop period. A chosen range, not a
 * spec; the step_nudge setter clamps to +-this. */
#define SEQ_STEP_NUDGE_MAX    6
/* Per-step velocity offset range in signed percentage points of full scale,
 * added after the track's amp_trim on both emit paths; the sum is clamped to
 * 0..1 there, so +-100 spans silence to full without the setter needing a
 * wider range. */
#define SEQ_STEP_VEL_ADJ_MAX  100
/* Ratchet taper range: percent of full velocity removed per sub-hit, so sub-hit
 * k scales by (1 - taper*k%). Positive decays toward the tail, negative ramps
 * up; +-100 lets the second sub-hit already reach silence or full. */
#define SEQ_STEP_TAPER_MAX    100
/* How far ahead of the sequencer clock sequencer_core_service_tick() evaluates
 * decorated steps, so an early nudge can be honoured: the step is detected
 * when the advanced clock crosses its grid boundary and its sub-hits are
 * scheduled at the absolute grid tick + 1 + swing + nudge. Detection lags the
 * boundary by r ticks (0 or 1 per block below ~230 BPM, 2 after a skipped
 * tick), so the earliest fire tick is now + LOOKAHEAD - r + 1 - NUDGE_MAX,
 * which stays >= now + 1 for r <= 2. */
#define SEQ_TRIG_LOOKAHEAD_TICKS (SEQ_STEP_NUDGE_MAX + 2)
/* Tempo-synced LFO frequency ceilings. NATIVE keeps AMY-carrier LFOs
 * sub-audible - fast rates at high BPM would otherwise cross 20 Hz into
 * AM/sideband territory. SW also protects the 20 Hz software stepper: under ~4
 * steps per LFO cycle the stepped waveform degenerates (a sine at exactly 2
 * steps/cycle aliases to DC). Fast rates cap here rather than being hidden from
 * the pickers, so the selectable range stays uniform across surfaces. */
#define SEQ_LFO_NATIVE_MAX_HZ 20.0f
#define SEQ_LFO_SW_MAX_HZ     5.0f
/* Per-layer gate (the Layer page's Gate row) range and defaults, as a % of the
 * step; the ranges and the next-trig cut are in the sequencer_core.h gate
 * comment. A drum hit is held half a step before its note-off, the choke
 * point; the voice's release tail still plays out afterwards. Melodic notes
 * default near-legato so they connect instead of stabbing. */
#define SEQ_GATE_PCT_MIN   10u
#define SEQ_GATE_PCT_MAX   800u
#define SEQ_GATE_HOLD      0xFFFFu
#define SEQ_DRUM_GATE_DEFAULT_PCT         50u
#if CONFIG_SEQ_MELODIC_EXPRESSIVE_DEFAULTS
#define SEQ_MELODIC_GATE_DEFAULT_PCT      92u   /* 11/12 of a step */
#else
#define SEQ_MELODIC_GATE_DEFAULT_PCT      67u   /* 2/3 of a step */
#endif
/* Melodic glide (Layer page Glide) ceiling, ms. Matches ARP_PORTAMENTO_MAX_MS so
 * both glide controls share the same feel. */
#define SEQ_MELODIC_PORTAMENTO_MAX_MS  100u
#define SEQ_MIN_BPM           40
#define SEQ_MAX_BPM           300
/* SEQ_DEFAULT_BPM is declared in sequencer_core.h (shared with synth_ui). */

/* ── Drum layer slot ─────────────────────────────────────────────────────
 * Layer slot 0 is always the drum layer and is permanent; the rest are melodic
 * and deletable. An invariant, not a preference - several paths assume
 * s_layers[SEQ_DRUM_LAYER_IDX].type == SEQ_LAYER_DRUM. Deliberately NOT coupled
 * to the SEQ_LAYER_DRUM enum (also 0): one is a slot index, the other a type
 * tag, and separate constants avoid a silent alias if the enum is renumbered. */
#define SEQ_DRUM_LAYER_IDX    0u

/* ── Drum synth slots ────────────────────────────────────────────────────
 * Each drum track owns its own synth slot, like melodic rows. Fixed block
 * 6..10 (SEQ_TRACKS wide) in the static pool (synth_slots.h), below the
 * melodic base, so the melodic running allocator is untouched. */
#define SEQ_DRUM_VOICES       1  /* one pitch at a time per row, as melodic */
/* Drum tracks play real pitches, so they clamp to the same musical range as
 * melodic rows rather than a GM-drum note span. */
#define SEQ_MIDI_NOTE_MIN     24    /* C1 */
#define SEQ_MIDI_NOTE_MAX     96    /* C7 */

/* ── Melodic synth defaults ──────────────────────────────────────────── */
#define SEQ_MEL_PATCH         CONFIG_SEQ_MELODIC_PATCH
/* Wave-patch ID constants live in sequencer_core.h so arp_core and drone_core
 * can use them too. */
/* One AMY synth PER ROW; voice count is Kconfig-driven (see
 * CONFIG_SEQ_MEL_VOICES help for the osc-cost rationale). */
#define SEQ_MEL_VOICES        CONFIG_SEQ_MEL_VOICES
/* SEQ_MEL_SYNTH_BASE / SEQ_MAX_SYNTH come from synth_slots.h: the melodic
 * range is the open-ended arena above the static slot pool. */
#define SEQ_MEL_NOTE_MIN      24    /* C1 */
#define SEQ_MEL_NOTE_MAX      96    /* C7 */

/* ── Arpeggiator synth slot ──────────────────────────────────────────────
 * SEQ_ARP_SYNTH lives in synth_slots.h's static pool, below the melodic
 * base, so it never collides with a melodic layer's per-row block. */
#define SEQ_ARP_VOICES        4     /* allow note overlap at fast rates       */

/* ── Ball drop synth slots ───────────────────────────────────────────────
 * DROP_SYNTH / DROP_SUB_SYNTH (synth_slots.h) sit in the static pool with
 * the arp. SEQ_DROP_VOICES is the default of the impact voice count, which
 * the DEV menu and a project load change at run time (drop_set_voices(), up to
 * DROP_VOICES_MAX); the sub fires only on jackpot crossings, so two voices
 * cover a crossing landing on a tail. */
#define SEQ_DROP_VOICES       6
#define SEQ_DROP_SUB_VOICES   2
/* Per loop: impacts and jackpot crossings the sim emits; past the cap the
 * softest give way (drop_core.h). Each takes a tag pair in the drop tag
 * space, and every tag one 20-byte entry in AMY's internal-RAM sequence
 * table. */
#define SEQ_DROP_IMPACT_MAX   192
#define SEQ_DROP_JACKPOT_MAX  64

/* One-shot preview fires this many ticks after an adjustment */
#define SEQ_PREVIEW_DELAY_TICKS 4

/* Per-track oscillator budget for string-patch loads: num_voices is clamped
 * so oscs_per_voice x voices <= this. 32 keeps the standard polyphony intact
 * (DX7 = 8 oscs/voice x 4 voices, Juno = 6 x 4) while the 25-osc/voice
 * built-in piano degrades to 1 voice/track instead of exhausting the 250-osc
 * pool and internal heap on a layer-wide load (see seq_clamp_patch_voices in
 * seq_core_synth.c). */
#define SEQ_TRACK_OSC_BUDGET 32

/* ── Tag space (arp, ratchet, chord, clip blocks below) ──────────────────
 * Each block sits just above the previous one, starting after the sequencer's
 * own step on/off and preview tags (seq_core_engine.c):
 *   step on/off : 0 .. MAX_LAYERS*SEQ_TRACKS*SEQ_MAX_STEPS*2 - 1
 *   previews    : MAX_LAYERS*SEQ_TRACKS*2 tags directly after
 * then arp, drop, ratchet, chord, chord preview, clip.
 *
 * AMY's sequencer_add_wire rejects `tag >= max_sequences`, so sequences[]
 * needs at least (highest_tag + 1) user-addressable entries. The same count
 * is the event pool: sends to a tag add to it, so the app clears a tag before
 * re-sending, and every tag outside the drop, ratchet and chord blocks holds
 * at most one event.
 * main.c sizes amy_cfg.max_sequencer_tags from SEQ_AMY_SEQUENCE_SLOTS (below
 * the clip block, the top one), so appending a block means moving that
 * reference. */
#define SEQ_STEP_TAG_COUNT    (MAX_LAYERS * SEQ_TRACKS * SEQ_MAX_STEPS * 2u) /* 1280 */
#define SEQ_PREVIEW_TAG_COUNT (MAX_LAYERS * SEQ_TRACKS * 2u)                 /* 40 */
#define SEQ_ARP_TAG_BASE      (SEQ_STEP_TAG_COUNT + SEQ_PREVIEW_TAG_COUNT)    /* 1320 */
/* A repeat-rate arp unrolls one bar: 4 ticks (1/32T) is the shortest
 * division in note_div.c, so at most SEQ_TICKS_PER_BAR / 4 steps. */
#define ARP_BAR_MAX_STEPS     (SEQ_TICKS_PER_BAR / 4u)                       /* 48 */
#define SEQ_ARP_TAG_COUNT     (2u * ((ARP_MAX_SLOTS * ARP_OCT_MAX > ARP_BAR_MAX_STEPS) \
                                     ? ARP_MAX_SLOTS * ARP_OCT_MAX : ARP_BAR_MAX_STEPS)) /* 96 */
#define SEQ_ARP_TAG_MAX       (SEQ_ARP_TAG_BASE + SEQ_ARP_TAG_COUNT - 1)  /* 1415 */

/* ── Ball drop tag space ──────────────────────────────────────────────────
 * Four tags, each holding a whole loop's worth of events: the DROP synth's
 * note-offs and note-ons, then the SUB synth's. A note-off tag sits below its
 * note-on tag, so on a shared tick a note ends before the next one starts.
 * drop_core_refresh() clears the four and re-emits the loop. The events still
 * take a pool slot each: SEQ_DROP_EVENT_MAX of them, which
 * SEQ_AMY_SEQUENCE_SLOTS adds to the pool beyond the four tags. */
#define SEQ_DROP_TAG_BASE     (SEQ_ARP_TAG_MAX + 1u)                          /* 1416 */
#define SEQ_DROP_TAG_COUNT    4u
#define SEQ_DROP_TAG_MAX      (SEQ_DROP_TAG_BASE + SEQ_DROP_TAG_COUNT - 1)    /* 1419 */
#define SEQ_DROP_EVENT_MAX    ((SEQ_DROP_IMPACT_MAX + SEQ_DROP_JACKPOT_MAX) * 2u) /* 512 */

/* ── Ratchet tag space ────────────────────────────────────────────────────
 * A decorated step never uses the plain per-step ON/OFF pair: instead
 * sequencer_core_service_tick() one-shot schedules up to SEQ_MAX_RATCHET
 * note-on/off pairs per firing, all on the track's one ON/OFF pair. Sends to
 * a tag accumulate, so sub-hits never overwrite each other; the pair exists
 * so a clear can take back one track's schedule. */
#define SEQ_RATCHET_TAG_BASE  (SEQ_DROP_TAG_MAX + 1u)                         /* 1420 */
#define SEQ_RATCHET_TAG_COUNT (MAX_LAYERS * SEQ_TRACKS * 2)                   /* 40 */
#define SEQ_RATCHET_TAG_MAX   (SEQ_RATCHET_TAG_BASE + SEQ_RATCHET_TAG_COUNT - 1) /* 1459 */

/* ── Chord tag space ──────────────────────────────────────────────────────
 * Chord steps always take the decorated one-shot path (a chord sentinel in
 * step_note makes the step decorated, see seq_core_trig.c), so chord tones need
 * one-shot tags only, never a periodic per-step block. Tone 0 reuses the
 * ratchet pair; higher tones get one pair per (layer, track, tone), shared by
 * every sub-hit, plus a second small block for the edit-preview path. */
#define SEQ_CHORD_TAG_BASE    (SEQ_RATCHET_TAG_MAX + 1u)                      /* 1460 */
#define SEQ_CHORD_TAG_COUNT   (MAX_LAYERS * SEQ_TRACKS \
                               * (SEQ_CHORD_MAX_NOTES - 1) * 2)               /* 160 */
#define SEQ_CHORD_TAG_MAX     (SEQ_CHORD_TAG_BASE + SEQ_CHORD_TAG_COUNT - 1)  /* 1619 */
#define SEQ_CHORD_PREVIEW_TAG_BASE  (SEQ_CHORD_TAG_MAX + 1u)                  /* 1620 */
#define SEQ_CHORD_PREVIEW_TAG_COUNT (MAX_LAYERS * SEQ_TRACKS \
                                     * (SEQ_CHORD_MAX_NOTES - 1) * 2)         /* 160 */
#define SEQ_CHORD_PREVIEW_TAG_MAX   (SEQ_CHORD_PREVIEW_TAG_BASE + \
                                     SEQ_CHORD_PREVIEW_TAG_COUNT - 1)         /* 1779 */

/* ── Bounce clip start tags ──────────────────────────────────────────────
 * Two per clip slot (clip_player.c): an aux config entry that sets the
 * right-channel osc's start parameters, then the note-on that starts the clip
 * at its end tick or re-anchors it on a bar line. The aux tag is the lower
 * one so it fires first within the tick. */
#define SEQ_CLIP_TAG_BASE     (SEQ_CHORD_PREVIEW_TAG_MAX + 1u)                /* 1780 */
#define SEQ_CLIP_TAG_COUNT    (2u * CLIP_SLOT_COUNT)
#define SEQ_CLIP_TAG_MAX      (SEQ_CLIP_TAG_BASE + SEQ_CLIP_TAG_COUNT - 1)    /* 1783 */

/* ── Decorated-step event budget ──────────────────────────────────────────
 * Events one decorated fire may schedule: sub-hits times chord tones, on and
 * off. The pool below reserves this many slots per track, one fire's worth.
 * A track can hold two fires at once (the next is scheduled about a step
 * ahead while the last one's offs may still be pending); the second fire's
 * share comes from the rest of the pool, chiefly the periodic step pairs a
 * decorated step leaves empty. That is an observed margin, not a proven
 * worst case. On a full pool AMY drops the event, and a dropped off leaves
 * the note hanging.
 * The budget is the 4 hits x 5 tones it was sized for before the hit cap
 * rose, so the pool size does not move with SEQ_MAX_RATCHET: chords with
 * more tones play fewer hits (trig_schedule_ratchets drops the tail). */
#define SEQ_TRIG_FIRE_EVENTS  40u
#define SEQ_TRIG_EVENT_SLOTS  (MAX_LAYERS * SEQ_TRACKS * SEQ_TRIG_FIRE_EVENTS) /* 800 */

/* AMY's sequence pool (amy_cfg.max_sequencer_tags): the tag space plus the
 * two above the top tag, plus the events beyond their tags' own slots: the
 * drop's, and the decorated budget past the ratchet and chord pairs. */
#define SEQ_AMY_SEQUENCE_SLOTS (SEQ_CLIP_TAG_MAX + 2u \
                                + SEQ_DROP_EVENT_MAX - SEQ_DROP_TAG_COUNT \
                                + SEQ_TRIG_EVENT_SLOTS \
                                - SEQ_RATCHET_TAG_COUNT - SEQ_CHORD_TAG_COUNT) /* 2893 */

/* ── Global chord progression ────────────────────────────────────────────── */
#define CHORD_PROG_MAX_ENTRIES 8

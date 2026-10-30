#pragma once

/* ── MIDI map: CC, bend, program and pressure to the existing setters ────
 * The midi_core sink's non-note entries store each message into a latch
 * (last value per channel and number, plus a dirty bit) and return;
 * midi_map_service() applies what is dirty through the owners' getters and
 * setters, routed by channel to a target row:
 *   ch 1 LIVE (once the live slot is ready), ch 2 ARP, ch 3 DRONE,
 *   ch 4-7 LAYER 0-3 (dropped beyond the layer count), ch 10 the first drum
 *   layer, ch 16 the mixer cursor row (synth_ui_mixer_cursor_row); the rest
 *   are dropped. TRACK and CLIP rows are never targets; MASTER (through
 *   ch 16) takes CC 7 only.
 * CC table: 74 cutoff, 71 resonance, 73 / 75 / 72 EG0 attack / decay /
 * release, 5 glide (LIVE, ARP, melodic LAYER), 7 mixer position (every
 * target). The filter and EG CCs reach LIVE, ARP, DRONE and melodic layers,
 * the layer's edit fanning out over its rows like the mixer CUT cell. A
 * value maps through the owner's param_range_t at norm = value / 127.
 * Program change loads patch bank_lsb (CC 32) * 128 + program on LIVE, ARP,
 * DRONE and melodic layers, dropped past SEQ_PATCH_FULL_MAX or when
 * compiled out. CC 0 / 32 are latched only; pitch bend and channel pressure
 * are latched and not applied. CC 64, 120 and 123 on the live channel are
 * handled in midi_map_cc(), never latched; on other channels they are
 * latched and dropped.
 * The channel table and the CC table are this module's defaults, const in
 * midi_map.c.
 *
 * Contract:
 * - Sink entries (midi_map_cc, _pitch_bend, _program, _channel_pressure):
 *   midi_sink_t-compatible (midi_core.h). Any task, never an ISR. Store and
 *   return: one byte or halfword store plus one atomic OR; no lock, no
 *   allocation, never block. Arguments are masked to 4 bits (channel), 7
 *   bits (number, value) and 14 bits (bend). Guarantee: the latest value per
 *   (channel, number) is what the next service applies. On channel 1, CC
 *   64, 120 and 123 are forwarded to the live voice on the caller's task
 *   (live_play_sustain, live_play_all_notes_off) and not latched.
 * - midi_map_service(): seq_ui task only (the UI/input task rule of
 *   ui_mixer_quick.h). Applies every dirty entry through the setters, at
 *   most one setter call per (channel, parameter) per call (a melodic
 *   layer's fan-out over its rows counts as one). A target that is absent
 *   drops the entry. Never under amy_queue_lock; blocks only where the
 *   setters do. Guarantee on return: no dirty bit set before the call
 *   remains.
 * - Invariant: the latch holds the last value seen per (channel, number)
 *   since boot; a session stop does not clear it.
 * - Jump policy: absolute, the value lands where the controller is. */

#include <stdint.h>

void midi_map_cc(uint8_t ch, uint8_t num, uint8_t val);
void midi_map_pitch_bend(uint8_t ch, uint16_t value14);
void midi_map_program(uint8_t ch, uint8_t num);
void midi_map_channel_pressure(uint8_t ch, uint8_t val);

/* Apply the dirty latch entries (contract above). Every seq_ui wake. */
void midi_map_service(void);

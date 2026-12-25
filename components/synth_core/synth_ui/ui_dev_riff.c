#include "sdkconfig.h"
#if CONFIG_SYNTH_DEV_MENU

#include "synth_ui/synth_ui_internal.h"
#include "synth_ui.h"
#include "sequencer_core.h"
#include "synth_slots.h"
#include "transport_stop.h"
#include "amy_helpers.h"
#include "amy.h"

#define RIFF_STRINGS            6u
#define RIFF_EIGHTH_MS          220u
#define RIFF_STRUM_STEP_MS      15u
#define RIFF_RING_OUT_MS        2600u
#define RIFF_SCHEDULE_AHEAD_MS  150u

#define STRING_FEEDBACK             0.996f
#define KS_DUTY_AT_BRIDGE           0.5f
#define PLUCK_ALONG_STRING_FRACTION 0.13f
#define PLUCK_ALONG_STRING_DUTY     (KS_DUTY_AT_BRIDGE - PLUCK_ALONG_STRING_FRACTION)

#define SYNTHS_PER_MELODIC_LAYER SEQ_MAX_TRACKS

#define STEPS_PER_BEAT          4u
#define STEP_MS_AT_1_BPM        (60000u / STEPS_PER_BEAT)
#define FALLBACK_BPM            120

typedef struct {
    uint8_t eighth;
    uint8_t string;
    uint8_t midi_note;
    float   velocity;
} riff_note_t;

static const riff_note_t s_riff[] = {
    { 0, 0, 40, 0.8f }, { 0, 1, 47, 0.8f }, { 0, 2, 52, 0.8f },
    { 2, 3, 55, 0.7f }, { 3, 3, 57, 0.7f }, { 4, 4, 59, 0.7f }, { 5, 3, 55, 0.7f },
    { 6, 0, 40, 0.8f }, { 6, 1, 47, 0.8f }, { 6, 2, 52, 0.8f },
    { 8, 1, 48, 0.8f }, { 8, 2, 55, 0.8f }, { 8, 3, 60, 0.8f },
    { 10, 1, 50, 0.8f }, { 10, 2, 57, 0.8f }, { 10, 3, 62, 0.8f },
    { 12, 5, 64, 0.9f }, { 13, 5, 67, 0.9f }, { 14, 5, 69, 0.9f }, { 15, 5, 67, 0.9f },
    { 16, 0, 40, 0.9f }, { 16, 1, 47, 0.9f }, { 16, 2, 52, 0.9f },
    { 16, 3, 55, 0.9f }, { 16, 4, 59, 0.9f }, { 16, 5, 64, 0.9f },
};
#define RIFF_NOTES (sizeof s_riff / sizeof *s_riff)

static float    s_pluck_duty = KS_DUTY_AT_BRIDGE;
static uint32_t s_riff_end_clock_ms;

static uint32_t note_on_ms(unsigned index)
{
    unsigned earlier_in_chord = 0;
    for (unsigned i = 0; i < index; i++)
        if (s_riff[i].eighth == s_riff[index].eighth) earlier_in_chord++;
    return (uint32_t)s_riff[index].eighth * RIFF_EIGHTH_MS + earlier_in_chord * RIFF_STRUM_STEP_MS;
}

static bool next_note_on_string_ms(unsigned index, uint32_t *on_ms)
{
    for (unsigned i = index + 1; i < RIFF_NOTES; i++) {
        if (s_riff[i].string == s_riff[index].string) {
            *on_ms = note_on_ms(i);
            return true;
        }
    }
    return false;
}

static uint32_t riff_length_ms(void)
{
    return (uint32_t)s_riff[RIFF_NOTES - 1].eighth * RIFF_EIGHTH_MS + RIFF_RING_OUT_MS;
}

static void schedule_velocity(uint8_t synth_id, uint8_t midi_note, float velocity,
                              uint32_t clock_ms)
{
    amy_event *event = amy_helpers_event_begin();
    event->synth     = synth_id;
    event->midi_note = midi_note;
    event->velocity  = velocity;
    event->time      = clock_ms;
    amy_helpers_event_send(event);
}

static void schedule_note(uint8_t synth_id, const riff_note_t *note,
                          uint32_t on_clock_ms, uint32_t off_clock_ms)
{
    schedule_velocity(synth_id, note->midi_note, note->velocity, on_clock_ms);
    schedule_velocity(synth_id, note->midi_note, 0.0f, off_clock_ms);
}

static int first_melodic_layer(void)
{
    for (uint8_t layer = 0; layer < sequencer_core_get_num_layers(); layer++)
        if (sequencer_core_get_layer_type(layer) == SEQ_LAYER_MELODIC) return layer;
    return -1;
}

static uint8_t first_synth_after_layer_block(uint8_t layer)
{
    return (uint8_t)(sequencer_core_get_track_synth(layer, 0) + SYNTHS_PER_MELODIC_LAYER);
}

bool synth_ui_dev_riff_busy(void)
{
    return s_riff_end_clock_ms && !AMY_TIME_GEQ(amy_sysclock(), s_riff_end_clock_ms);
}

static void stop_transport(void)
{
    if (ui_state.playing) transport_set_playing(false);
}

float synth_ui_dev_riff_pluck_duty(void) { return s_pluck_duty; }

void synth_ui_dev_riff_toggle_pluck_duty(void)
{
    s_pluck_duty = s_pluck_duty == KS_DUTY_AT_BRIDGE ? PLUCK_ALONG_STRING_DUTY
                                                     : KS_DUTY_AT_BRIDGE;
}

static void turn_synth_into_string(uint8_t synth_id)
{
    amy_event *allocate = amy_helpers_event_begin();
    allocate->synth          = synth_id;
    allocate->num_voices     = 1;
    allocate->oscs_per_voice = 1;
    amy_helpers_event_send(allocate);

    amy_event *string = amy_helpers_event_begin();
    string->synth                  = synth_id;
    string->osc                    = 0;
    string->wave                   = KS;
    string->feedback               = STRING_FEEDBACK;
    string->freq_coefs[COEF_NOTE]  = 1.0f;
    string->amp_coefs[COEF_CONST]  = 1.0f;
    string->amp_coefs[COEF_VEL]    = 1.0f;
    string->amp_coefs[COEF_EG0]    = 0.0f;
    string->duty_coefs[COEF_CONST] = s_pluck_duty;
    amy_helpers_event_send(string);
}

void synth_ui_dev_riff_play_bare_strings(void)
{
    int layer = first_melodic_layer();
    if (layer < 0 || synth_ui_dev_riff_busy()) return;
    uint8_t first_string_synth = first_synth_after_layer_block((uint8_t)layer);
    if (first_string_synth + RIFF_STRINGS - 1u > SEQ_LAST_SYNTH) return;
    stop_transport();

    for (uint8_t string = 0; string < RIFF_STRINGS; string++) {
        turn_synth_into_string((uint8_t)(first_string_synth + string));
    }

    uint32_t start_clock_ms = amy_sysclock() + RIFF_SCHEDULE_AHEAD_MS;
    uint32_t riff_end_ms = riff_length_ms();
    for (unsigned i = 0; i < RIFF_NOTES; i++) {
        uint32_t off_ms = riff_end_ms;
        uint32_t next_on_ms;
        if (next_note_on_string_ms(i, &next_on_ms)) off_ms = next_on_ms - 1u;
        schedule_note((uint8_t)(first_string_synth + s_riff[i].string), &s_riff[i],
                      start_clock_ms + note_on_ms(i), start_clock_ms + off_ms);
    }
    s_riff_end_clock_ms = start_clock_ms + riff_end_ms;
}

static uint32_t layer_gate_ms(uint8_t layer)
{
    uint16_t bpm = seq_get_bpm();
    if (bpm == 0) bpm = FALLBACK_BPM;
    uint32_t gate_pct = sequencer_core_get_layer_gate_pct(layer);
    if (gate_pct > 100u) gate_pct = 100u;
    uint32_t gate_ms = STEP_MS_AT_1_BPM * gate_pct / 100u / bpm;
    return gate_ms < 1u ? 1u : gate_ms;
}

void synth_ui_dev_riff_play_on_melodic_layer(void)
{
    int layer = first_melodic_layer();
    if (layer < 0 || synth_ui_dev_riff_busy()) return;
    uint8_t rows = sequencer_core_get_layer_tracks((uint8_t)layer);
    if (rows == 0) return;
    stop_transport();
    uint32_t gate_ms = layer_gate_ms((uint8_t)layer);

    uint32_t start_clock_ms = amy_sysclock() + RIFF_SCHEDULE_AHEAD_MS;
    for (unsigned i = 0; i < RIFF_NOTES; i++) {
        uint8_t row = (uint8_t)(s_riff[i].string % rows);
        uint32_t on_ms = note_on_ms(i);
        uint32_t off_ms = on_ms + gate_ms;
        uint32_t next_on_ms;
        if (next_note_on_string_ms(i, &next_on_ms) && off_ms >= next_on_ms) {
            off_ms = next_on_ms - 1u;
        }
        schedule_note(sequencer_core_get_track_synth((uint8_t)layer, row), &s_riff[i],
                      start_clock_ms + on_ms, start_clock_ms + off_ms);
    }
    s_riff_end_clock_ms = start_clock_ms + riff_length_ms();
}

/* Never under amy_grab_lock(): printing to the UART would stall the render task. */
static void dump_voice(uint16_t voice)
{
    uint16_t base_osc;
    if (!amy_voice_base_osc(voice, &base_osc)) return;
    for (uint16_t osc = base_osc; osc < AMY_OSCS && osc_to_voice[osc] == voice; osc++) {
        print_osc_debug(osc, true);
        if (synth[osc] != NULL && synth[osc]->dist != NULL)
            fprintf(stderr, "  voice %u dist stages=%u bits=%u rate=%u\n",
                    (unsigned)voice, (unsigned)synth[osc]->dist->stages,
                    (unsigned)synth[osc]->dist->bits, (unsigned)synth[osc]->dist->rate);
    }
}

static void dump_synth(uint8_t synth_id)
{
    uint16_t voices[MAX_VOICES_PER_INSTRUMENT];
    int num_voices = instrument_get_num_voices(synth_id, voices);
    fprintf(stderr, "synth %u: %d voices, bus %d, level %.3f\n", (unsigned)synth_id, num_voices,
            num_voices ? instrument_get_bus(synth_id) : -1,
            num_voices ? (double)instrument_get_level(synth_id) : 0.0);
    for (int i = 0; i < num_voices; i++) dump_voice(voices[i]);
}

void synth_ui_dev_riff_dump(void)
{
    float soft, hard, pick, shape, comb;
    ks_excite_get(&soft, &hard, &pick, &shape, &comb);
    fprintf(stderr, "==== RIFF AMY DUMP ks excite soft=%g hard=%g pick=%g shape=%g comb=%g ====\n",
            (double)soft, (double)hard, (double)pick, (double)shape, (double)comb);
    int layer = first_melodic_layer();
    if (layer >= 0) {
        uint8_t rows = sequencer_core_get_layer_tracks((uint8_t)layer);
        fprintf(stderr, "-- B: L%d rows\n", layer + 1);
        for (uint8_t row = 0; row < rows; row++)
            dump_synth(sequencer_core_get_track_synth((uint8_t)layer, row));
        uint8_t first_string_synth = first_synth_after_layer_block((uint8_t)layer);
        fprintf(stderr, "-- A: strings\n");
        for (uint8_t string = 0;
             string < RIFF_STRINGS && first_string_synth + string <= SEQ_LAST_SYNTH; string++)
            dump_synth((uint8_t)(first_string_synth + string));
    }
    fprintf(stderr, "==== RIFF AMY DUMP END ====\n");
}

#endif

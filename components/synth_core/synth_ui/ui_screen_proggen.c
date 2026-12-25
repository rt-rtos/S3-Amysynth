#include "synth_ui/synth_ui_internal.h"
#include "synth_ui/ui_menu_row.h"
#include "synth_ui/ui_turn.h"
#include "sequencer_core.h"
#include "prog_gen.h"
#include "arp_core.h"
#include "quantizer.h"
#include <stdio.h>

enum {
    PGEN_ROW_ROOT = 0,
    PGEN_ROW_SCALE,
    PGEN_ROW_ARP_QUANT,
    PGEN_ROW_STYLE,
    PGEN_ROW_LEN,
    PGEN_ROW_BARS,
    PGEN_ROW_EXTENSION,
    PGEN_ROW_VARIATION,
    PGEN_ROW_SEED,
    PGEN_ROW_LAST_VALUE = PGEN_ROW_SEED,
    PGEN_ROW_GENERATE,
    PGEN_ROW_UNDO,
    PGEN_ROW_BACK,
    PGEN_ROW_COUNT
};

#define ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const uint8_t s_len_choices[]  = { 2, 4, 8 };
static const uint8_t s_bars_choices[] = { 1, 2, 4 };

#define SEED_COUNT      1000
#define VARIATION_COUNT 4

#define PITCH_CLASSES     12
#define ROOT_NOTE_FOR_PC0 60

static menu_item_view_t s_items[PGEN_ROW_COUNT];

typedef struct {
    bool             enabled;
    uint8_t          count;
    prog_gen_entry_t entries[PROG_GEN_MAX_ENTRIES];
} progression_t;

#define NO_SEED (-1)

static struct {
    progression_t undo;
    bool          undo_available;
    int           last_generated_seed;
} s_kept_between_visits = { .last_generated_seed = NO_SEED };

static uint8_t step_choice(const uint8_t *choices, size_t count, uint8_t current, int delta)
{
    int index = 0;
    for (size_t i = 0; i < count; i++) {
        if (choices[i] == current) { index = (int)i; break; }
    }
    return choices[ui_wrap_index(index + delta, (int)count)];
}

static uint8_t quantizer_root_pitch_class(void)
{
    return (uint8_t)(sequencer_core_get_quantizer_root_note() % PITCH_CLASSES);
}

static uint8_t clamp_style(prog_gen_family_t family, uint8_t style)
{
    uint8_t count = prog_gen_style_count(family);
    return (style >= count) ? (uint8_t)(count - 1) : style;
}

static const char *arp_quant_label(arp_quant_mode_t mode)
{
    switch (mode) {
        case ARP_QUANT_OWN:    return "OWN";
        case ARP_QUANT_GLOBAL: return "GLOB";
        default:               return "CHRD";
    }
}

static const char *extension_label(uint8_t extension)
{
    switch (extension) {
        case PROG_GEN_EXT_7TH: return "7th";
        case PROG_GEN_EXT_9TH: return "9th";
        default:               return "Tri";
    }
}

static void copy_current_progression(progression_t *out)
{
    out->enabled = sequencer_core_progression_get_enabled();
    out->count   = sequencer_core_progression_get_count();
    if (out->count > PROG_GEN_MAX_ENTRIES) out->count = PROG_GEN_MAX_ENTRIES;
    for (uint8_t i = 0; i < out->count; i++) {
        prog_gen_entry_t *entry = &out->entries[i];
        sequencer_core_progression_get_entry(i, &entry->root, &entry->chord_type,
                                             &entry->duration_bars);
    }
}

static void replace_progression(const progression_t *progression)
{
    for (uint8_t i = 0; i < progression->count; i++) {
        const prog_gen_entry_t *entry = &progression->entries[i];
        sequencer_core_progression_set_entry(i, entry->root, entry->chord_type,
                                             entry->duration_bars);
    }
    sequencer_core_progression_set_count(progression->count);
    sequencer_core_progression_set_enabled(progression->enabled);
}

static void request_a_row_per_chord_note(const progression_t *progression)
{
    uint8_t rows = 0;
    for (uint8_t i = 0; i < progression->count; i++) {
        uint8_t notes = quantizer_chord_tone_count(progression->entries[i].chord_type);
        if (notes > rows) rows = notes;
    }
    sequencer_core_progression_grow_rows_at_apply(rows);
}

static void advance_seed_if_already_generated(prog_gen_params_t *params)
{
    if ((int)params->seed != s_kept_between_visits.last_generated_seed) return;
    params->seed = (uint16_t)((params->seed + 1u) % SEED_COUNT);
    sequencer_core_progression_set_gen_params(params);
}

static void generate(void)
{
    prog_gen_params_t params;
    sequencer_core_progression_get_gen_params(&params);
    advance_seed_if_already_generated(&params);

    copy_current_progression(&s_kept_between_visits.undo);
    s_kept_between_visits.undo_available = true;

    uint8_t root_pitch_class = quantizer_root_pitch_class();
    uint8_t scale_index      = sequencer_core_get_quantizer_scale();
    progression_t generated  = { .enabled = true };
    generated.count = prog_gen_generate(&params, root_pitch_class, scale_index, generated.entries);
    request_a_row_per_chord_note(&generated);
    replace_progression(&generated);

    s_kept_between_visits.last_generated_seed = (int)params.seed;
}

static void undo_generate(void)
{
    if (!s_kept_between_visits.undo_available) return;
    replace_progression(&s_kept_between_visits.undo);
    s_kept_between_visits.undo_available = false;
}

const char *proggen_menu_title(void)
{
    return "PROG GEN";
}

const menu_item_view_t *proggen_menu_build_items(void)
{
    prog_gen_params_t params;
    sequencer_core_progression_get_gen_params(&params);

    uint8_t scale_index = sequencer_core_get_quantizer_scale();
    const quantizer_scale_t *scale = quantizer_get_scale(scale_index);
    prog_gen_family_t family = prog_gen_family_for_scale(scale_index);

    menu_row_set(&s_items[PGEN_ROW_ROOT], "Root", "%s", chord_root_name(quantizer_root_pitch_class()));
    menu_row_set(&s_items[PGEN_ROW_SCALE], "Scale", "%s", scale ? scale->name : "?");
    menu_row_set(&s_items[PGEN_ROW_ARP_QUANT], "Arp Q", "%s", arp_quant_label(arp_get_quant_mode()));
    menu_row_set(&s_items[PGEN_ROW_STYLE], "Style", "%s", prog_gen_style_name(family, clamp_style(family, params.style)));
    menu_row_set(&s_items[PGEN_ROW_LEN], "Len", "%u", (unsigned)params.chord_count);
    menu_row_set(&s_items[PGEN_ROW_BARS], "Bars", "%u", (unsigned)params.bars_per_chord);
    menu_row_set(&s_items[PGEN_ROW_EXTENSION], "Ext", "%s", extension_label(params.extension));
    menu_row_set(&s_items[PGEN_ROW_VARIATION], "Var", "%u", (unsigned)params.variation);
    menu_row_set(&s_items[PGEN_ROW_SEED], "Seed", "%u", (unsigned)params.seed);
    menu_row_set_action(&s_items[PGEN_ROW_GENERATE], "Generate");
    menu_row_set_action(&s_items[PGEN_ROW_UNDO], "Undo");
    menu_row_set_action(&s_items[PGEN_ROW_BACK], "< Back");
    return s_items;
}

uint8_t proggen_menu_item_count(void)
{
    return (uint8_t)PGEN_ROW_COUNT;
}

bool proggen_menu_item_is_back(uint8_t idx)
{
    return idx == PGEN_ROW_BACK;
}

bool proggen_menu_item_is_value(uint8_t idx)
{
    return idx <= PGEN_ROW_LAST_VALUE;
}

bool proggen_menu_handle_click(uint8_t idx)
{
    bool editing_after_click = false;
    if (proggen_menu_item_is_value(idx)) editing_after_click = !ui_state.menu_editing;
    else if (idx == PGEN_ROW_GENERATE)   generate();
    else if (idx == PGEN_ROW_UNDO)       undo_generate();
    return editing_after_click;
}

static void step_quantizer_root(int semitones)
{
    int pitch_class = ui_wrap_index((int)quantizer_root_pitch_class() + semitones, PITCH_CLASSES);
    sequencer_core_set_quantizer_root_note((uint8_t)(ROOT_NOTE_FOR_PC0 + pitch_class));
}

static void step_quantizer_scale(int dir)
{
    sequencer_core_set_quantizer_scale((uint8_t)ui_wrap_index(
        (int)sequencer_core_get_quantizer_scale() + dir, QUANTIZER_SCALE_COUNT));
}

static void step_arp_quant_mode(int dir)
{
    arp_set_quant_mode((arp_quant_mode_t)ui_wrap_index((int)arp_get_quant_mode() + dir, ARP_QUANT_COUNT));
}

static uint8_t step_style_across_families(uint8_t style, int delta)
{
    int major_styles = (int)prog_gen_style_count(PROG_GEN_FAMILY_MAJOR);
    int minor_styles = (int)prog_gen_style_count(PROG_GEN_FAMILY_MINOR);

    prog_gen_family_t family = prog_gen_family_for_scale(sequencer_core_get_quantizer_scale());
    int first_of_family = (family == PROG_GEN_FAMILY_MINOR) ? major_styles : 0;
    int position = ui_wrap_index(first_of_family + (int)clamp_style(family, style) + delta,
                                 major_styles + minor_styles);

    bool lands_on_minor = position >= major_styles;
    prog_gen_family_t new_family = lands_on_minor ? PROG_GEN_FAMILY_MINOR : PROG_GEN_FAMILY_MAJOR;
    if (new_family != family) {
        sequencer_core_set_quantizer_scale(lands_on_minor ? QUANTIZER_SCALE_NATURAL_MINOR
                                                          : QUANTIZER_SCALE_MAJOR);
    }
    return (uint8_t)(lands_on_minor ? position - major_styles : position);
}

static void edit_generator_param(uint8_t row, int delta)
{
    prog_gen_params_t params;
    sequencer_core_progression_get_gen_params(&params);
    switch (row) {
        case PGEN_ROW_STYLE:
            params.style = step_style_across_families(params.style, delta);
            break;
        case PGEN_ROW_LEN:
            params.chord_count = step_choice(s_len_choices, ARRAY_COUNT(s_len_choices),
                                             params.chord_count, delta);
            break;
        case PGEN_ROW_BARS:
            params.bars_per_chord = step_choice(s_bars_choices, ARRAY_COUNT(s_bars_choices),
                                                params.bars_per_chord, delta);
            break;
        case PGEN_ROW_EXTENSION:
            params.extension = (uint8_t)ui_wrap_index((int)params.extension + delta, PROG_GEN_EXT_COUNT);
            break;
        case PGEN_ROW_VARIATION:
            params.variation = (uint8_t)ui_wrap_index((int)params.variation + delta, VARIATION_COUNT);
            break;
        case PGEN_ROW_SEED:
            params.seed = (uint16_t)ui_wrap_index((int)params.seed + delta, SEED_COUNT);
            break;
        default:
            return;
    }
    sequencer_core_progression_set_gen_params(&params);
}

void proggen_menu_edit_value(uint8_t idx, int delta)
{
    if (delta == 0) return;
    int dir = (delta > 0) ? 1 : -1;
    switch (idx) {
        case PGEN_ROW_ROOT:      step_quantizer_root(delta);       break;
        case PGEN_ROW_SCALE:     step_quantizer_scale(dir);        break;
        case PGEN_ROW_ARP_QUANT: step_arp_quant_mode(dir);         break;
        default:                 edit_generator_param(idx, delta); break;
    }
}

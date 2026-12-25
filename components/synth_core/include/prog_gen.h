#pragma once

#include <stdint.h>
#include "chord_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PROG_GEN_MAX_ENTRIES 8

typedef enum { PROG_GEN_FAMILY_MAJOR = 0, PROG_GEN_FAMILY_MINOR = 1 } prog_gen_family_t;

typedef enum {
    PROG_GEN_EXT_TRIAD = 0,
    PROG_GEN_EXT_7TH   = 1,
    PROG_GEN_EXT_9TH   = 2,
    PROG_GEN_EXT_COUNT
} prog_gen_ext_t;

typedef struct {
    uint8_t  style;
    uint8_t  chord_count;
    uint8_t  bars_per_chord;
    uint8_t  extension;
    uint8_t  variation;
    uint16_t seed;
} prog_gen_params_t;

void prog_gen_params_defaults(prog_gen_params_t *out);

typedef struct {
    uint8_t      root;
    chord_type_t chord_type;
    uint8_t      duration_bars;
} prog_gen_entry_t;

prog_gen_family_t prog_gen_family_for_scale(uint8_t scale_index);

uint8_t prog_gen_style_count(prog_gen_family_t family);

const char *prog_gen_style_name(prog_gen_family_t family, uint8_t style);

chord_type_t prog_gen_chord_for_degree(uint8_t scale_index, uint8_t degree,
                                       prog_gen_ext_t ext, uint8_t *semitones_above_tonic_out);

uint8_t prog_gen_generate(const prog_gen_params_t *params, uint8_t key_pitch_class,
                          uint8_t scale_index, prog_gen_entry_t out[PROG_GEN_MAX_ENTRIES]);

#ifdef __cplusplus
}
#endif

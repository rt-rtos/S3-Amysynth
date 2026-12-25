#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "amy.h"
#include "fx_bus.h"
#include "seq_model.h"
#include "note_div.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t attack_x10ms;
    uint16_t hold_ms;
    uint16_t release_ms;
    uint8_t  rel_sync;
    uint8_t  rel_div;
} bus_dyn_env_t;

typedef struct {
    uint8_t  on;
    int8_t   thr_db;
    uint8_t  ratio_x10;
    uint8_t  knee_db;
    bus_dyn_env_t env;
    uint8_t  makeup_db;
    uint8_t  mix_pct;
    uint8_t  sidechain_src;
    int8_t   sidechain_filter;
} bus_dyn_comp_t;

typedef struct {
    uint8_t  duck_on;
    uint8_t  duck_src;
    uint8_t  duck_depth_db;
    bus_dyn_env_t duck_env;
    uint8_t  duck_bus_mask;
    uint8_t  duck_follows_velocity;
    uint8_t  duck_mode;
    bus_dyn_comp_t comp[FX_BUS_COUNT];
    uint8_t  lim_on;
    int8_t   lim_ceiling_x10db;
    uint16_t lim_release_ms;
    uint8_t  lim_lookahead;
} bus_dyn_params_t;

#define BUS_DYN_DEF_DUCK_DEPTH_DB     9
#define BUS_DYN_DUCK_DEPTH_MAX_DB     30
#define BUS_DYN_DEF_DUCK_ATTACK_X10MS 50
#define BUS_DYN_DEF_DUCK_HOLD_MS      20
#define BUS_DYN_DEF_DUCK_RELEASE_MS   200
#define BUS_DYN_DEF_DUCK_BUS_MASK     0x05
#define BUS_DYN_DEF_COMP_THR_DB       (-18)
#define BUS_DYN_DEF_COMP_RATIO_X10    40
#define BUS_DYN_DEF_COMP_KNEE_DB      6
#define BUS_DYN_DEF_COMP_ATTACK_X10MS 50
#define BUS_DYN_DEF_COMP_HOLD_MS      0
#define BUS_DYN_DEF_COMP_RELEASE_MS   120
#define BUS_DYN_DEF_COMP_MIX_PCT      100
#define BUS_DYN_DEF_ENV_REL_DIV       NOTE_DIV_1_8
#define BUS_DYN_DEF_LIM_CEILING_X10DB (-5)
#define BUS_DYN_DEF_LIM_RELEASE_MS    80
#define BUS_DYN_DEF_LIM_LOOKAHEAD     1

#define BUS_DYN_COMP_RATIO_INF_X10    201
#define BUS_DYN_ENV_RELEASE_MIN_MS    10
#define BUS_DYN_ENV_RELEASE_MAX_MS    2000

#define BUS_DYN_ENV_DUCK        0
#define BUS_DYN_ENV_COMP(b)     (1 + (b))
#define BUS_DYN_ENV_OWNER_COUNT (1 + FX_BUS_COUNT)

typedef enum { BUS_DYN_DUCK_MODE_DUCK = 0, BUS_DYN_DUCK_MODE_GATE } bus_dyn_duck_mode_t;

enum { BUS_DYN_COMP_SIDECHAIN_SRC_SELF = 0, BUS_DYN_COMP_SIDECHAIN_SRC_BUS0 };

typedef enum {
    BUS_DYN_ENV_ATTACK_X10MS = 0, BUS_DYN_ENV_HOLD_MS, BUS_DYN_ENV_RELEASE_MS, BUS_DYN_ENV_REL_SYNC,
    BUS_DYN_ENV_REL_DIV,
    BUS_DYN_ENV_FIELD_COUNT
} bus_dyn_env_field_t;

typedef enum {
    BUS_DYN_DUCK_ON = 0, BUS_DYN_DUCK_SRC, BUS_DYN_DUCK_DEPTH_DB, BUS_DYN_DUCK_MASK,
    BUS_DYN_DUCK_FOLLOWS_VELOCITY, BUS_DYN_DUCK_MODE,
    BUS_DYN_DUCK_FIELD_COUNT
} bus_dyn_duck_field_t;

typedef enum {
    BUS_DYN_COMP_ON = 0, BUS_DYN_COMP_THR_DB, BUS_DYN_COMP_RATIO_X10, BUS_DYN_COMP_KNEE_DB,
    BUS_DYN_COMP_MAKEUP_DB, BUS_DYN_COMP_MIX_PCT, BUS_DYN_COMP_SIDECHAIN_SRC, BUS_DYN_COMP_SIDECHAIN_FILTER,
    BUS_DYN_COMP_FIELD_COUNT
} bus_dyn_comp_field_t;

typedef enum {
    BUS_DYN_LIM_ON = 0, BUS_DYN_LIM_CEILING_X10DB, BUS_DYN_LIM_RELEASE_MS, BUS_DYN_LIM_LOOKAHEAD,
    BUS_DYN_LIM_FIELD_COUNT
} bus_dyn_lim_field_t;

void bus_dyn_file_defaults(bus_dyn_params_t *out);
void bus_dyn_clamp_params(bus_dyn_params_t *p);

/* Before the render task starts: it reads the note-output records allocated here unlocked. */
void bus_dyn_init(void);

/* UI task only: the setters and bus_dyn_apply_params can wait for the AMY lock. */
bool bus_dyn_set_duck(bus_dyn_duck_field_t f, int32_t v);
bool bus_dyn_set_comp(uint8_t bus, bus_dyn_comp_field_t f, int32_t v);
bool bus_dyn_set_lim(bus_dyn_lim_field_t f, int32_t v);
bool bus_dyn_set_env(uint8_t env_owner, bus_dyn_env_field_t f, int32_t v);
void bus_dyn_apply_params(const bus_dyn_params_t *p);

int32_t bus_dyn_get_duck(bus_dyn_duck_field_t f);
int32_t bus_dyn_get_comp(uint8_t bus, bus_dyn_comp_field_t f);
int32_t bus_dyn_get_lim(bus_dyn_lim_field_t f);
int32_t bus_dyn_get_env(uint8_t env_owner, bus_dyn_env_field_t f);
void    bus_dyn_get_params(bus_dyn_params_t *out);

int32_t bus_dyn_env_release_in_force_ms(uint8_t env_owner);
int32_t bus_dyn_comp_gain_reduction_x10db(uint8_t bus);
int32_t bus_dyn_lim_gain_reduction_x10db(void);
bool    bus_dyn_duck_lacks_drums_bus(void);
bool    bus_dyn_duck_hit_signal_available(void);
bool    bus_dyn_lim_available(void);

void bus_dyn_on_tempo_change(void);
void bus_dyn_publish_drums_split(void);

void bus_dyn_bus_hook(uint16_t bus, SAMPLE *buf, uint16_t len);
void bus_dyn_hit_velocity_cv_hook(uint8_t channel, float volts);

#ifdef __cplusplus
}
#endif

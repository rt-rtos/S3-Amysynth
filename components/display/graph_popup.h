#pragma once

#include <stdint.h>
#include <stdbool.h>

#include "u8g2.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GPOPUP_MAX_POINTS 16

typedef struct {
    float x;
    float y;
} gpopup_point_t;

typedef enum {
    GPOPUP_MODE_VIEW = 0,
    GPOPUP_MODE_EDIT = 1,
} gpopup_mode_t;

typedef enum {
    GPOPUP_RESULT_NONE = 0,
    GPOPUP_RESULT_CONFIRMED,
    GPOPUP_RESULT_CANCELLED,
} gpopup_result_t;

typedef enum {
    GPOPUP_STYLE_PLAIN = 0,
    GPOPUP_STYLE_ADSR  = 1,
    GPOPUP_STYLE_AHR   = 2,
} gpopup_style_t;

enum {
    GPOPUP_POINT_ORIGIN  = 0,
    GPOPUP_POINT_ATTACK  = 1,
    GPOPUP_POINT_SUSTAIN = 2,
    GPOPUP_POINT_HOLD    = 2,
    GPOPUP_POINT_RELEASE = 3,
    GPOPUP_ENVELOPE_POINTS,
};

typedef float (*gpopup_shape_fn)(float y_start, float y_end, float t);

typedef float (*gpopup_step_x_fn)(uint8_t point, float x, long detents);

typedef struct {
    bool             active;
    gpopup_mode_t    mode;
    gpopup_style_t   style;
    const char       *title;
    uint8_t          x, y, w, h;
    gpopup_point_t   points[GPOPUP_MAX_POINTS];
    uint8_t          num_points;
    uint8_t          cursor;
    bool             editing_value;
    bool             adjust_axis_y;
    float            tick_xs[GPOPUP_MAX_POINTS];
    uint8_t          num_ticks;
    bool             sustain_x_locked;
    gpopup_shape_fn  segment_shape;
    gpopup_step_x_fn step_x;
    float            min_x_gap;
    float            mark_xs[GPOPUP_MAX_POINTS];
    uint8_t          num_marks;
    char             mark_label;
} gpopup_t;

void graph_popup_init(gpopup_t *p, uint8_t x, uint8_t y, uint8_t w, uint8_t h);

void graph_popup_set_points(gpopup_t *p, const gpopup_point_t *pts, uint8_t n);

void graph_popup_set_min_x_gap(gpopup_t *p, float gap);

void graph_popup_open(gpopup_t *p, gpopup_mode_t mode, const char *title);

void graph_popup_set_style(gpopup_t *p, gpopup_style_t style);

void graph_popup_set_ticks(gpopup_t *p, const float *xs, uint8_t n);

void graph_popup_set_marks(gpopup_t *p, const float *xs, uint8_t n, char label);

void graph_popup_set_sustain_x_locked(gpopup_t *p, bool lock);

void graph_popup_set_shape(gpopup_t *p, gpopup_shape_fn fn);

void graph_popup_set_step_x(gpopup_t *p, gpopup_step_x_fn fn);

void graph_popup_close(gpopup_t *p);

bool graph_popup_is_active(const gpopup_t *p);

uint8_t graph_popup_get_points(const gpopup_t *p, gpopup_point_t *out, uint8_t max_out);

void graph_popup_draw(u8g2_t *u8g2, const gpopup_t *p);

gpopup_result_t graph_popup_handle_encoder(gpopup_t *p, long delta);
gpopup_result_t graph_popup_handle_button(gpopup_t *p);
gpopup_result_t graph_popup_handle_button_long(gpopup_t *p);

#ifdef __cplusplus
}
#endif

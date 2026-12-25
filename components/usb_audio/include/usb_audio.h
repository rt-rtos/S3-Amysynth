#pragma once

#include "esp_err.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define USB_AUDIO_ERR_RING_FULL ESP_ERR_NO_MEM

typedef struct {
	bool    initialized;
	size_t  fill_samples;
	size_t  peak_fill_samples;
	uint32_t write_calls;
	uint32_t write_drop_events;
	int16_t  peak_abs_sample;
} usb_audio_diag_snapshot_t;

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t usb_audio_init(void);

esp_err_t usb_audio_write_from_render_task(const int16_t *interleaved_stereo, size_t num_frames);

bool usb_audio_host_is_recording(void);

bool usb_audio_peek_levels(size_t n_samples, int32_t *peak_abs,
                           int32_t *mean_abs, size_t *write_idx);

void usb_audio_diag_get_snapshot(usb_audio_diag_snapshot_t *snapshot);

#ifdef __cplusplus
}
#endif
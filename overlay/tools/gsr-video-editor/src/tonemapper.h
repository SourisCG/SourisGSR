#ifndef GSR_TONEMAPPER_H
#define GSR_TONEMAPPER_H

#include "tone_mapping.h"
#include "parallel_rows.h"

#include <libavutil/frame.h>

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    hdr_to_sdr hdr_to_sdr;
    float linear_to_bt709[3][3];
    float *pq_to_linear;
    uint16_t *linear_to_srgb;
    parallel_rows rows;
} tonemapper;

bool tonemapper_init(tonemapper *self, const AVFrame *frame);
void tonemapper_deinit(tonemapper *self);
void tonemapper_apply(tonemapper *self, AVFrame *rgb_frame);

#endif

#include "tonemapper.h"
#include "frame_color.h"

#include <math.h>
#include <stdlib.h>

#define PQ_LUT_SHIFT 4
#define PQ_LUT_SIZE (65536 >> PQ_LUT_SHIFT)
#define SRGB_LUT_SIZE 16384
#define MAX_16BIT 65535

typedef struct {
    const tonemapper *tonemapper;
    AVFrame *frame;
} rows_job;

static uint16_t to_16bit(float value) {
    return (uint16_t)lrintf(value * MAX_16BIT);
}

bool tonemapper_init(tonemapper *self, const AVFrame *frame) {
    *self = (tonemapper){ .hdr_to_sdr = frame_hdr_to_sdr(frame) };
    self->pq_to_linear = malloc(PQ_LUT_SIZE * sizeof(float));
    self->linear_to_srgb = malloc(SRGB_LUT_SIZE * sizeof(uint16_t));
    if (!self->pq_to_linear || !self->linear_to_srgb) {
        free(self->pq_to_linear);
        free(self->linear_to_srgb);
        return false;
    }

    const float pq_bucket_size = 1 << PQ_LUT_SHIFT;
    for (int i = 0; i < PQ_LUT_SIZE; ++i) {
        const float pq = (i * pq_bucket_size + (pq_bucket_size - 1.0f) * 0.5f) / MAX_16BIT;
        self->pq_to_linear[i] = tone_mapping_pq_to_linear(&self->hdr_to_sdr.tone_mapping, pq);
    }
    tone_mapping_get_linear_to_bt709_matrix(&self->hdr_to_sdr.tone_mapping, self->linear_to_bt709);
    for (int i = 0; i < SRGB_LUT_SIZE; ++i) {
        self->linear_to_srgb[i] = to_16bit(linear_to_srgb(i / (float)(SRGB_LUT_SIZE - 1)));
    }

    parallel_rows_init(&self->rows);
    return true;
}

void tonemapper_deinit(tonemapper *self) {
    parallel_rows_deinit(&self->rows);
    free(self->pq_to_linear);
    free(self->linear_to_srgb);
    *self = (tonemapper){0};
}

static uint16_t linear_to_srgb_lut(const tonemapper *self, const float row[3], const float linear[3]) {
    const float value = row[0] * linear[0] + row[1] * linear[1] + row[2] * linear[2];
    const float clamped = value < 0.0f ? 0.0f : value > 1.0f ? 1.0f : value;
    return self->linear_to_srgb[(int)(clamped * (SRGB_LUT_SIZE - 1) + 0.5f)];
}

static void apply_pq_row(const tonemapper *self, uint16_t *r, uint16_t *g, uint16_t *b, int width) {
    for (int x = 0; x < width; ++x) {
        const float linear[3] = {
            self->pq_to_linear[r[x] >> PQ_LUT_SHIFT],
            self->pq_to_linear[g[x] >> PQ_LUT_SHIFT],
            self->pq_to_linear[b[x] >> PQ_LUT_SHIFT],
        };
        r[x] = linear_to_srgb_lut(self, self->linear_to_bt709[0], linear);
        g[x] = linear_to_srgb_lut(self, self->linear_to_bt709[1], linear);
        b[x] = linear_to_srgb_lut(self, self->linear_to_bt709[2], linear);
    }
}

static void apply_exact_row(const tonemapper *self, uint16_t *r, uint16_t *g, uint16_t *b, int width) {
    for (int x = 0; x < width; ++x) {
        float rgb[3] = { r[x] / (float)MAX_16BIT, g[x] / (float)MAX_16BIT, b[x] / (float)MAX_16BIT };
        hdr_to_sdr_apply(&self->hdr_to_sdr, rgb);
        r[x] = to_16bit(rgb[0]);
        g[x] = to_16bit(rgb[1]);
        b[x] = to_16bit(rgb[2]);
    }
}

static void apply_rows(void *userdata, int first_row, int end_row) {
    const rows_job *job = userdata;
    const tonemapper *self = job->tonemapper;
    const AVFrame *frame = job->frame;
    for (int y = first_row; y < end_row; ++y) {
        uint16_t *g = (uint16_t*)(frame->data[0] + y * frame->linesize[0]);
        uint16_t *b = (uint16_t*)(frame->data[1] + y * frame->linesize[1]);
        uint16_t *r = (uint16_t*)(frame->data[2] + y * frame->linesize[2]);
        if (self->hdr_to_sdr.transfer == TRANSFER_PQ)
            apply_pq_row(self, r, g, b, frame->width);
        else
            apply_exact_row(self, r, g, b, frame->width);
    }
}

void tonemapper_apply(tonemapper *self, AVFrame *rgb_frame) {
    rows_job job = { self, rgb_frame };
    parallel_rows_run(&self->rows, rgb_frame->height, apply_rows, &job);
}

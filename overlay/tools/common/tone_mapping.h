#ifndef GSR_TONE_MAPPING_H
#define GSR_TONE_MAPPING_H

typedef enum {
    TRANSFER_SDR,
    TRANSFER_PQ,
    TRANSFER_HLG,
} transfer_function;

typedef struct {
    float knee[3];
    float shape[3];
} tone_curve;

typedef struct {
    tone_curve curve;
    float max_pq;
    float output_peak_nits;
    float saturation;
} tone_mapping;

typedef struct {
    transfer_function transfer;
    float peak_nits;
    tone_mapping tone_mapping;
} hdr_to_sdr;

tone_mapping tone_mapping_to_sdr(float source_peak_nits);
float tone_mapping_pq_to_linear(const tone_mapping *self, float pq);
void tone_mapping_linear_to_bt709(const tone_mapping *self, float linear[3]);
void tone_mapping_get_linear_to_bt709_matrix(const tone_mapping *self, float matrix[3][3]);
float linear_to_srgb(float value);
void hdr_to_sdr_apply(const hdr_to_sdr *self, float rgb[3]);

#endif

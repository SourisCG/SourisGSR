#include "frame_color.h"

#include <libavutil/mastering_display_metadata.h>

#include <math.h>

#define DEFAULT_HDR_PEAK_NITS                   1000.0f
#define MIN_TRUSTED_MASTERING_DISPLAY_PEAK_NITS 100.0f

static transfer_function frame_transfer_function(const AVFrame *frame) {
    switch (frame->color_trc) {
    case AVCOL_TRC_SMPTE2084:    return TRANSFER_PQ;
    case AVCOL_TRC_ARIB_STD_B67: return TRANSFER_HLG;
    default:                     return TRANSFER_SDR;
    }
}

static float mastering_display_peak_nits(const AVFrame *frame) {
    const AVFrameSideData *side_data = av_frame_get_side_data(frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
    if (!side_data)
        return DEFAULT_HDR_PEAK_NITS;

    const AVMasteringDisplayMetadata *mastering_display = (const AVMasteringDisplayMetadata*)side_data->data;
    const float peak_nits = mastering_display->has_luminance ? (float)av_q2d(mastering_display->max_luminance) : 0.0f;
    if (!mastering_display->has_primaries || peak_nits < MIN_TRUSTED_MASTERING_DISPLAY_PEAK_NITS)
        return DEFAULT_HDR_PEAK_NITS;
    return peak_nits;
}

static float content_light_level_peak_nits(const AVFrame *frame) {
    const AVFrameSideData *side_data = av_frame_get_side_data(frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
    return side_data ? (float)((const AVContentLightMetadata*)side_data->data)->MaxCLL : 0.0f;
}

hdr_to_sdr frame_hdr_to_sdr(const AVFrame *frame) {
    const transfer_function transfer = frame_transfer_function(frame);
    if (transfer == TRANSFER_SDR)
        return (hdr_to_sdr){ .transfer = TRANSFER_SDR };

    const float peak_nits = fmaxf(mastering_display_peak_nits(frame), content_light_level_peak_nits(frame));
    return (hdr_to_sdr){
        .transfer = transfer,
        .peak_nits = peak_nits,
        .tone_mapping = tone_mapping_to_sdr(peak_nits),
    };
}

enum AVColorSpace frame_colorspace(const AVFrame *frame, transfer_function transfer, int height) {
    if (frame->colorspace != AVCOL_SPC_UNSPECIFIED)
        return frame->colorspace;
    if (transfer != TRANSFER_SDR)
        return AVCOL_SPC_BT2020_NCL;
    return height < 720 ? AVCOL_SPC_SMPTE170M : AVCOL_SPC_BT709;
}

enum AVColorRange frame_color_range(const AVFrame *frame) {
    return frame->color_range == AVCOL_RANGE_UNSPECIFIED ? AVCOL_RANGE_MPEG : frame->color_range;
}

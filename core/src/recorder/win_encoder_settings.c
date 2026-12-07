#include "../../include/recorder/win_encoder_settings.h"

void gsr_win_encoder_apply_low_latency(AVDictionary **options,
                                       gsr_win_encoder_vendor vendor,
                                       gsr_win_encoder_codec codec,
                                       bool low_power,
                                       bool quality_tune,
                                       bool zero_delay) {
    if (!options)
        return;

    switch (vendor) {
        case GSR_WIN_VENDOR_NVIDIA:
            /* NVENC on Ampere/Ada: p1 is the fastest preset. Never enable
               lookahead or multipass for a live capture; they add latency and
               steal SM time from the game. Local recording pipelines 2 frames
               (delay=2, surfaces=12) to avoid per-frame GPU fence stalls;
               livestream / -low-latency keeps delay=0. */
            av_dict_set(options, "preset", quality_tune ? "p2" : (low_power ? "p2" : "p1"), 0);
            av_dict_set(options, "tune", "ll", 0);
            av_dict_set_int(options, "rc-lookahead", 0, 0);
            av_dict_set(options, "multipass", "disabled", 0);
            av_dict_set_int(options, "bf", 0, 0);
            av_dict_set_int(options, "surfaces", zero_delay ? 4 : 12, 0);
            av_dict_set(options, "delay", zero_delay ? "0" : "2", 0);
            av_dict_set_int(options, "forced-idr", 1, 0);
            (void)codec;
            break;

        case GSR_WIN_VENDOR_AMD:
            /* AMF: ultralowlatency disables lookahead/B-frames. async_depth 1
               when low power is requested keeps the submit queue shallow. */
            av_dict_set(options, "usage", "ultralowlatency", 0);
            av_dict_set(options, "quality", quality_tune ? "balanced" : "speed", 0);
            av_dict_set_int(options, "async_depth", low_power ? 1 : 2, 0);
            av_dict_set_int(options, "bf", 0, 0);
            av_dict_set_int(options, "rc-lookahead", 0, 0);
            (void)codec;
            (void)zero_delay;
            break;

        case GSR_WIN_VENDOR_INTEL:
            /* QSV: veryfast maps to the low-power-friendly VDEnc path where
               available. -low-power selects the low power entrypoint. */
            av_dict_set(options, "preset", "veryfast", 0);
            av_dict_set_int(options, "async_depth", low_power ? 1 : 2, 0);
            av_dict_set_int(options, "low_power", low_power ? 1 : 0, 0);
            av_dict_set_int(options, "bf", 0, 0);
            (void)codec;
            (void)zero_delay;
            break;

        case GSR_WIN_VENDOR_OTHER:
        default:
            /* Media Foundation: display scenario + speed quality keeps the
               pipeline from buffering frames for transcoding. */
            av_dict_set(options, "scenario", "display", 0);
            av_dict_set(options, "quality", "speed", 0);
            (void)codec;
            (void)low_power;
            (void)quality_tune;
            (void)zero_delay;
            break;
    }
}

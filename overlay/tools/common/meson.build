gsr_video_common_lib = static_library(
    'gsr-video-common',
    [
        'tone_mapping.c',
        'frame_color.c',
        'driver_setup.c',
        'volume.c',
        'hw_decoder.c',
        'gpu_device.c',
        'cuda_loader.c',
    ],
    dependencies : [
        dependency('libavcodec'),
        dependency('libavutil'),
        dependency('libdrm'),
        cc.find_library('m', required : false),
    ],
)

gsr_video_common_dep = declare_dependency(
    link_with : gsr_video_common_lib,
    include_directories : include_directories('.'),
    dependencies : [
        dependency('libdrm'),
        cc.find_library('dl', required : false),
    ],
)

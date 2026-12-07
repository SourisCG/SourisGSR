c_compiler = meson.get_compiler('c')
tool_is_windows = host_machine.system() == 'windows'

gsr_video_common_deps = [
    dependency('libavcodec'),
    dependency('libavutil'),
]

if tool_is_windows
    # gpu_device.c uses DXGI to enumerate adapters on Windows.
    gsr_video_common_deps += [
        c_compiler.find_library('dxgi', required : false),
        c_compiler.find_library('dxguid', required : false),
    ]
    common_args = ['-D_CRT_SECURE_NO_WARNINGS']
else
    gsr_video_common_deps += [
        dependency('libdrm'),
        c_compiler.find_library('dl', required : false),
        c_compiler.find_library('m', required : false),
    ]
    common_args = []
endif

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
    c_args : common_args,
    dependencies : gsr_video_common_deps,
)

gsr_video_common_dep = declare_dependency(
    link_with : gsr_video_common_lib,
    include_directories : include_directories('.'),
    dependencies : gsr_video_common_deps,
)

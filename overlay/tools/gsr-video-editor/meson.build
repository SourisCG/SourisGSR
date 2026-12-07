c_compiler = meson.get_compiler('c')
tool_is_windows = host_machine.system() == 'windows'

libswscale_dep = dependency('libswscale', required : false)
if not libswscale_dep.found()
    libswscale_dep = c_compiler.find_library('swscale', required : true)
endif

if tool_is_windows
    tool_install_dir = get_option('libexecdir') / 'sgsr-ui'
    platform_deps = [
        c_compiler.find_library('ws2_32', required : false),
        c_compiler.find_library('ole32', required : false),
        c_compiler.find_library('d3d11', required : false),
        c_compiler.find_library('dxgi', required : false),
        c_compiler.find_library('dxguid', required : false),
    ]
    platform_args = ['-D_CRT_SECURE_NO_WARNINGS']
else
    tool_install_dir = gsr_ui_tools_install_path
    platform_deps = [
        dependency('libva', version: '>= 1.0.0'),
        dependency('threads'),
        c_compiler.find_library('m', required : false),
    ]
    platform_args = []
endif

executable(
    'gsr-video-editor',
    [
        'src/main.c',
        'src/edit_job.c',
        'src/sections.c',
        'src/audio_selection.c',
        'src/audio_transcoder.c',
        'src/cut_input.c',
        'src/cut_output.c',
        'src/section_copy.c',
        'src/section_head.c',
        'src/video_encoder.c',
        'src/video_decoder.c',
        'src/video_transcoder.c',
        'src/hardware.c',
        'src/pixel_format.c',
        'src/frame_converter.c',
        'src/tonemapper.c',
        'src/parallel_rows.c',
        'src/gpu_scaler.c',
        'src/parameter_sets.c',
        'src/packet_list.c',
        'src/progress.c',
        'src/gpu_names.c',
    ],
    install : true,
    install_dir : tool_install_dir,
    c_args : platform_args,
    dependencies : [
        dependency('libavformat'),
        dependency('libavcodec'),
        dependency('libavfilter'),
        dependency('libavutil'),
        libswscale_dep,
        gsr_video_common_dep,
    ] + platform_deps,
)

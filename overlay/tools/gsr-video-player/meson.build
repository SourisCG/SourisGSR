c_compiler = meson.get_compiler('c')
tool_is_windows = host_machine.system() == 'windows'

libswresample_dep = dependency('libswresample', required : false)
if not libswresample_dep.found()
    libswresample_dep = c_compiler.find_library('swresample', required : true)
endif

libswscale_dep = dependency('libswscale', required : false)
if not libswscale_dep.found()
    libswscale_dep = c_compiler.find_library('swscale', required : true)
endif

if tool_is_windows
    tool_install_dir = get_option('libexecdir') / 'sgsr-ui'
    sources = [
        'src/main.c',
        'src/ipc.c',
        'src/shared_texture.c',
        'src/player.c',
        'src/media_size.c',
        'src/utils.c',
    ]
    platform_deps = [
        c_compiler.find_library('ws2_32', required : true),
        c_compiler.find_library('ole32', required : true),
        c_compiler.find_library('uuid', required : false),
        c_compiler.find_library('mmdevapi', required : true),
        c_compiler.find_library('avrt', required : false),
        c_compiler.find_library('d3d11', required : false),
        c_compiler.find_library('dxgi', required : false),
        c_compiler.find_library('dxguid', required : false),
    ]
    platform_args = ['-D_CRT_SECURE_NO_WARNINGS']
else
    tool_install_dir = gsr_ui_tools_install_path
    sources = [
        'src/main.c',
        'src/ipc.c',
        'src/egl_context.c',
        'src/shared_texture.c',
        'src/player.c',
        'src/media_size.c',
        'src/audio_mixer.c',
        'src/video_decoder.c',
        'src/renderer.c',
        'src/frame_layout.c',
        'src/video_shader.c',
        'src/queue.c',
        'src/utils.c',
    ]
    platform_deps = [
        dependency('libva', version: '>= 1.0.0'),
        dependency('libpulse-simple'),
        dependency('egl'),
        dependency('opengl'),
        dependency('threads'),
        c_compiler.find_library('m', required : false),
    ]
    platform_args = ['-DGL_GLEXT_PROTOTYPES']
endif

executable(
    'gsr-video-player',
    sources,
    install : true,
    install_dir : tool_install_dir,
    c_args : platform_args,
    dependencies : [
        gsr_video_common_dep,
        dependency('libavformat'),
        dependency('libavcodec'),
        dependency('libavutil'),
        libswresample_dep,
        libswscale_dep,
    ] + platform_deps,
)

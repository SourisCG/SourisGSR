c_compiler = meson.get_compiler('c')

if host_machine.system() == 'windows'
    tool_install_dir = get_option('libexecdir') / 'sgsr-ui'
    platform_deps = []
else
    tool_install_dir = gsr_ui_tools_install_path
    platform_deps = [c_compiler.find_library('m', required : false)]
endif

executable(
    'gsr-video-thumbnailer',
    [
        'src/main.c',
        'src/thumbnail_frame.c',
        'src/thumbnail_image.c',
        'src/frame_convert.c',
        'src/jpeg_writer.c',
    ],
    install : true,
    install_dir : tool_install_dir,
    c_args : ['-D_CRT_SECURE_NO_WARNINGS'],
    dependencies : [
        gsr_video_common_dep,
        dependency('libavformat'),
        dependency('libavcodec'),
        dependency('libavutil'),
        dependency('libswscale'),
    ] + platform_deps,
)

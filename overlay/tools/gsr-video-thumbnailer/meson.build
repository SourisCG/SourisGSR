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
    install_dir : gsr_ui_tools_install_path,
    dependencies : [
        gsr_video_common_dep,
        dependency('libavformat'),
        dependency('libavcodec'),
        dependency('libavutil'),
        dependency('libswscale'),
        cc.find_library('m', required : false),
    ],
)

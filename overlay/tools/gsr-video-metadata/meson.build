executable(
    'gsr-video-metadata',
    [
        'src/main.c',
    ],
    install : true,
    install_dir : gsr_ui_tools_install_path,
    dependencies : [
        dependency('libavformat'),
        dependency('libavcodec'),
        dependency('libavutil'),
    ],
)

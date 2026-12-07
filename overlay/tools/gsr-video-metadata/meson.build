if host_machine.system() == 'windows'
    tool_install_dir = get_option('libexecdir') / 'sgsr-ui'
else
    tool_install_dir = gsr_ui_tools_install_path
endif

executable(
    'gsr-video-metadata',
    [
        'src/main.c',
    ],
    install : true,
    install_dir : tool_install_dir,
    dependencies : [
        dependency('libavformat'),
        dependency('libavcodec'),
        dependency('libavutil'),
    ],
)

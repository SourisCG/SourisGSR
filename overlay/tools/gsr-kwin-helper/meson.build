executable(
    'gsr-kwin-helper',
    [
        'main.cpp'
    ],
    install : true,
    install_dir : gsr_ui_tools_install_path,
    dependencies : [
        dependency('dbus-1'),
    ],
)

install_data(
    'gsrkwinhelper.js',
    install_dir : gsr_ui_resources_path,
    install_mode : 'rwxr-xr-x'
)

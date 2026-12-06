executable(
    'gsr-gnome-helper',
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
    'extension/metadata.json',
    'extension/extension.js',
    install_dir : join_paths(gsr_ui_resources_path, 'gnome-extension'),
    install_mode : 'rw-r--r--'
)

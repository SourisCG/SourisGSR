project('sgsr-ui', ['c', 'cpp'], version : '2.0.1', default_options : ['warning_level=2', 'cpp_std=c++17'], subproject_dir : 'depends')

add_project_arguments('-D_FILE_OFFSET_BITS=64', language : ['c', 'cpp'])

if get_option('buildtype') == 'debug'
    if meson.get_compiler('cpp').get_argument_syntax() != 'msvc'
        add_project_arguments('-g3', language : ['c', 'cpp'])
    endif
elif get_option('buildtype') == 'release'
    add_project_arguments('-DNDEBUG', language : ['c', 'cpp'])
endif

is_windows = host_machine.system() == 'windows'

prefix = get_option('prefix')
datadir = get_option('datadir')
gsr_ui_resources_path = join_paths(prefix, datadir, 'sgsr-ui')
gsr_ui_tools_install_path = join_paths(get_option('libexecdir'), 'sgsr-ui')
gsr_ui_tools_path = join_paths(prefix, gsr_ui_tools_install_path)
licenses_path = join_paths(prefix, datadir, 'licenses', 'gpu-screen-recorder-ui')
icons_path = join_paths(prefix, datadir, 'icons')

add_project_arguments('-DGSR_UI_VERSION="' + meson.project_version() + '"', language: ['c', 'cpp'])

if is_windows
    add_project_arguments(['-DUNICODE', '-D_UNICODE'], language : ['c', 'cpp'])
    add_project_arguments('-DGSR_FLATPAK_VERSION="N/A"', language : ['c', 'cpp'])

    subdir('win32_mglpp')

    win_inc = include_directories('include')
    cpp = meson.get_compiler('cpp')
    cc = meson.get_compiler('c')
    fs = import('fs')

    win_deps = [
        cpp.find_library('user32'),
        cpp.find_library('gdi32'),
        cpp.find_library('gdiplus'),
        cpp.find_library('shell32'),
        cpp.find_library('shlwapi'),
        cpp.find_library('ole32'),
        cpp.find_library('oleaut32'),
        cpp.find_library('uuid'),
        cpp.find_library('dwmapi'),
        cpp.find_library('advapi32'),
        cpp.find_library('comctl32'),
        cpp.find_library('setupapi'),
        cpp.find_library('ws2_32'),
        cpp.find_library('mmdevapi'),
        cpp.find_library('avrt'),
        cpp.find_library('winmm'),
        cpp.find_library('propsys'),
    ]

    win_cpp_args = [
        '-D_CRT_SECURE_NO_WARNINGS',
        '-D_CRT_NONSTDC_NO_WARNINGS',
        '-DWIN32_LEAN_AND_MEAN',
        '-DNOMINMAX',
    ]

    # The full Linux UI, ported to Windows on top of win32_mglpp. Linux-only
    # backends are replaced by their Win32 counterparts.
    win_src = [
        'src/main.cpp',
        'src/Theme.cpp',
        'src/Translation.cpp',
        'src/Utils.cpp',
        'src/Config.cpp',
        'src/GsrInfo.cpp',
        'src/Process.cpp',
        'src/Rpc.cpp',
        'src/Sha256.cpp',
        'src/Overlay.cpp',
        'src/WindowUtils.cpp',
        'src/NotificationPopupWin.cpp',
        'src/TrayIconWin.cpp',
        'src/Tray/TrayWin.cpp',
        'src/GlobalHotkeys/GlobalHotkeysWin.cpp',
        'src/GlobalHotkeys/ControllerHotkeys.cpp',
        'src/CursorTracker/CursorTrackerWin.cpp',
        'src/DesktopEnvironment/DesktopEnvironmentWin.cpp',
        'src/RegionSelector/RegionSelectorWin.cpp',
        'src/Clipboard/ClipboardWin.cpp',
        'src/AudioMeter.cpp',
        'src/AudioPlayer.cpp',
        'src/RecordedVideos.cpp',
        'src/VideoPlayerProcess.cpp',
        'src/VideoThumbnails.cpp',
        'src/VideoEditorJobs.cpp',
        'src/VideoEditState.cpp',
        'src/VideoMetadata.cpp',
        'src/Hotplug.cpp',
        'src/LedIndicator.cpp',
        'src/RecorderArgs.cpp',
        'src/CaptureSourcePicker.cpp',

        'src/gui/Widget.cpp',
        'src/gui/ScrollablePage.cpp',
        'src/gui/Button.cpp',
        'src/gui/ControllerHotkeyButton.cpp',
        'src/gui/RadioButton.cpp',
        'src/gui/Entry.cpp',
        'src/gui/CheckBox.cpp',
        'src/gui/ComboBox.cpp',
        'src/gui/Page.cpp',
        'src/gui/StaticPage.cpp',
        'src/gui/PageStack.cpp',
        'src/gui/List.cpp',
        'src/gui/Utils.cpp',
        'src/gui/DropdownButton.cpp',
        'src/gui/Slider.cpp',
        'src/gui/Label.cpp',
        'src/gui/Image.cpp',
        'src/gui/LineSeparator.cpp',
        'src/gui/CustomRendererWidget.cpp',
        'src/gui/FileChooser.cpp',
        'src/gui/NavigationBar.cpp',
        'src/gui/SettingsPage.cpp',
        'src/gui/ScreenshotSettingsPage.cpp',
        'src/gui/GlobalSettingsPage.cpp',
        'src/gui/VideoEditorPage.cpp',
        'src/gui/VideoEncodingOptions.cpp',
        'src/gui/VideoPlayerView.cpp',
        'src/gui/VideoSectionsTimeline.cpp',
        'src/gui/DirectoryButton.cpp',
        'src/gui/VolumeSlider.cpp',
        'src/gui/RecordedVideosPage.cpp',
        'src/gui/RenderJobsPage.cpp',
        'src/gui/RecordedVideoGrid.cpp',
        'src/gui/PlaybackBar.cpp',
        'src/gui/MediaControls.cpp',
        'src/gui/VolumeControl.cpp',
        'src/gui/GsrPage.cpp',
        'src/gui/Subsection.cpp',
        'src/gui/Tooltip.cpp',
    ]

    sgsr_ui = executable(
        meson.project_name(),
        win_src,
        include_directories : win_inc,
        dependencies : [win32_mglpp_dep] + win_deps,
        cpp_args : win_cpp_args,
        win_subsystem : 'windows',
        install : true,
    )

    test_overlay_win = executable(
        'test_overlay_win',
        [
            'tests/test_overlay_win.cpp',
            'src/GlobalHotkeys/GlobalHotkeysWin.cpp',
            'src/TrayIconWin.cpp',
            'src/Translation.cpp',
        ],
        include_directories : win_inc,
        dependencies : win_deps,
        cpp_args : win_cpp_args,
        install : false,
    )
    test('windows shadowplay overlay tests', test_overlay_win)

    test_win_paths = executable(
        'test-win-paths',
        ['tests/test_win_paths.cpp'],
        include_directories : win_inc,
        dependencies : win_deps,
        cpp_args : win_cpp_args,
        install : false,
    )
    test('windows folder path handling', test_win_paths)

    test_recorder_args = executable(
        'test-recorder-args',
        ['tests/test_recorder_args.cpp', 'src/RecorderArgs.cpp'],
        include_directories : win_inc,
        cpp_args : win_cpp_args,
        install : false,
    )
    test('recorder args builder (replay/common/settings)', test_recorder_args)

    test_capture_source_picker = executable(
        'test-capture-source-picker',
        ['tests/test_capture_source_picker.cpp', 'src/CaptureSourcePicker.cpp'],
        include_directories : win_inc,
        dependencies : win_deps,
        cpp_args : win_cpp_args,
        install : false,
    )
    test('win32 capture source picker enumeration/filter/dialog', test_capture_source_picker)

    test_config_roundtrip = executable(
        'test-config-roundtrip',
        ['tests/test_config_roundtrip.cpp', 'src/Config.cpp', 'src/Utils.cpp', 'src/Translation.cpp'],
        include_directories : win_inc,
        dependencies : [win32_mglpp_dep] + win_deps,
        cpp_args : win_cpp_args,
        install : false,
    )
    test('config atomic save and roundtrip', test_config_roundtrip)

    subdir('tools/common')
    subdir('tools/gsr-video-player')
    subdir('tools/gsr-video-thumbnailer')
    subdir('tools/gsr-video-metadata')
    subdir('tools/gsr-video-editor')
    subdir('tools/gsr-ui-cli')
    subdir('tools/gsr-game-tracker')

    install_subdir('images', install_dir : gsr_ui_resources_path)
    install_data('LICENSE', install_dir : licenses_path)
    install_subdir('external_licenses', install_dir : licenses_path, strip_directory : true)
    install_subdir('shaders', install_dir : gsr_ui_resources_path)
    install_subdir('translations', install_dir : gsr_ui_resources_path)
else

src = [
    'src/Theme.cpp',
    'src/AudioMeter.cpp',
    'src/gui/Widget.cpp',
    'src/gui/ScrollablePage.cpp',
    'src/gui/Button.cpp',
    'src/gui/ControllerHotkeyButton.cpp',
    'src/gui/RadioButton.cpp',
    'src/gui/Entry.cpp',
    'src/gui/CheckBox.cpp',
    'src/gui/ComboBox.cpp',
    'src/gui/Page.cpp',
    'src/gui/StaticPage.cpp',
    'src/gui/PageStack.cpp',
    'src/gui/List.cpp',
    'src/gui/Utils.cpp',
    'src/gui/DropdownButton.cpp',
    'src/gui/Slider.cpp',
    'src/gui/Label.cpp',
    'src/gui/Image.cpp',
    'src/gui/LineSeparator.cpp',
    'src/gui/CustomRendererWidget.cpp',
    'src/gui/FileChooser.cpp',
    'src/gui/NavigationBar.cpp',
    'src/gui/SettingsPage.cpp',
    'src/gui/ScreenshotSettingsPage.cpp',
    'src/gui/GlobalSettingsPage.cpp',
    'src/gui/VideoEditorPage.cpp',
    'src/gui/VideoEncodingOptions.cpp',
    'src/gui/VideoPlayerView.cpp',
    'src/gui/VideoSectionsTimeline.cpp',
    'src/gui/DirectoryButton.cpp',
    'src/gui/VolumeSlider.cpp',
    'src/gui/RecordedVideosPage.cpp',
    'src/gui/RenderJobsPage.cpp',
    'src/gui/RecordedVideoGrid.cpp',
    'src/gui/PlaybackBar.cpp',
    'src/gui/MediaControls.cpp',
    'src/gui/VolumeControl.cpp',
    'src/gui/GsrPage.cpp',
    'src/gui/Subsection.cpp',
    'src/gui/Tooltip.cpp',
    'src/TrayIcon.cpp',
    'src/GlobalHotkeys/GlobalHotkeysLinux.cpp',
    'src/GlobalHotkeys/GlobalHotkeysJoystick.cpp',
    'src/GlobalHotkeys/ControllerHotkeys.cpp',
    'src/CursorTracker/CursorTrackerDrm.cpp',
    'src/CursorTracker/CursorTrackerHyprland.cpp',
    'src/CursorTracker/CursorTrackerNiri.cpp',
    'src/CursorTracker/CursorTrackerSway.cpp',
    'src/RegionSelector/RegionSelectorWayland.cpp',
    'src/DesktopEnvironment/DesktopEnvironmentWlroots.cpp',
    'src/DesktopEnvironment/DesktopEnvironmentKde.cpp',
    'src/DesktopEnvironment/DesktopEnvironmentGnome.cpp',
    'src/Utils.cpp',
    'src/WindowUtils.cpp',
    'src/WaylandHostBridge.cpp',
    'src/Clipboard/ClipboardTransfer.cpp',
    'src/Clipboard/ClipboardWayland.cpp',
    'src/Config.cpp',
    'src/GsrInfo.cpp',
    'src/Process.cpp',
    'src/RecordedVideos.cpp',
    'src/VideoPlayerProcess.cpp',
    'src/VideoThumbnails.cpp',
    'src/VideoEditorJobs.cpp',
    'src/VideoEditState.cpp',
    'src/VideoMetadata.cpp',
    'src/Sha256.cpp',
    'src/Overlay.cpp',
    'src/NotificationPopup.cpp',
    'src/AudioPlayer.cpp',
    'src/Hotplug.cpp',
    'src/LedIndicator.cpp',
    'src/RecorderArgs.cpp',
    'src/Rpc.cpp',
    'src/Tray/Tray.cpp',
    'src/Tray/TraySni.cpp',
    'src/Translation.cpp',
    'src/main.cpp',
]

subdir('protocol')
src += protocol_src

mglpp_proj = subproject('mglpp', default_options : ['wayland=true'])
mglpp_dep = mglpp_proj.get_variable('mglpp_dep')

add_project_arguments('-DGSR_FLATPAK_VERSION="6.2.1"', language: ['c', 'cpp'])

add_project_arguments('-DKWIN_HELPER_SCRIPT_PATH="' + gsr_ui_resources_path + '/gsrkwinhelper.js"', language: ['c', 'cpp'])
add_project_arguments('-DGNOME_EXTENSION_SOURCE_DIR="' + gsr_ui_resources_path + '/gnome-extension"', language: ['c', 'cpp'])

executable(
    meson.project_name(),
    src,
    install : true,
    dependencies : [
        mglpp_dep,
        dependency('threads'),
        dependency('libpulse-simple'),
        dependency('libdrm'),
        dependency('dbus-1'),
        dependency('gio-2.0'),
        dependency('wayland-client'),
        dependency('xkbcommon'),
        dependency('pangoft2'),
    ],
    cpp_args : [
        '-DGSR_UI_RESOURCES_PATH="' + gsr_ui_resources_path + '"',
        '-DGSR_UI_TOOLS_PATH="' + gsr_ui_tools_path + '"',
    ],
)

test_recorder_args_linux = executable(
    'test-recorder-args',
    ['tests/test_recorder_args.cpp', 'src/RecorderArgs.cpp'],
    install : false,
)
test('recorder args builder (replay/common/settings)', test_recorder_args_linux)

executable(
    'sgsr-global-hotkeys',
    [
        'tools/gsr-global-hotkeys/hotplug.c',
        'tools/gsr-global-hotkeys/keyboard_event.c',
        'tools/gsr-global-hotkeys/keys.c',
        'tools/gsr-global-hotkeys/leds.c',
        'tools/gsr-global-hotkeys/main.c'
    ],
    c_args : '-fstack-protector-all',
    install : true
)

executable(
    'sgsr-ui-cli',
    [
        'tools/gsr-ui-cli/main.c'
    ],
    install : true
)

executable(
    'sgsr-wayland-bridge',
    [
        'tools/gsr-wayland-bridge/main.c'
    ],
    install : true
)

executable(
    'sgsr-game-tracker',
    [
        'tools/gsr-game-tracker/native_games.c',
        'tools/gsr-game-tracker/game_name.c',
        'tools/gsr-game-tracker/main.c'
    ],
    install : true
)

cc = meson.get_compiler('c')

fs = import('fs')
gsr_ffmpeg_libs = ['libavformat', 'libavcodec', 'libavfilter', 'libavutil', 'libswresample', 'libswscale']
gsr_ffmpeg_pkgconfig_dir = prefix / get_option('libdir') / 'gpu-screen-recorder' / 'ffmpeg' / 'lib' / 'pkgconfig'

use_gsr_ffmpeg = true
foreach lib : gsr_ffmpeg_libs
    use_gsr_ffmpeg = use_gsr_ffmpeg and fs.exists(gsr_ffmpeg_pkgconfig_dir / lib + '.pc')
endforeach

if use_gsr_ffmpeg
    message('Using the ffmpeg build from GPU Screen Recorder in ' + gsr_ffmpeg_pkgconfig_dir)
    pkgconfig = find_program('pkg-config')
    pkgconfig_env = environment({'PKG_CONFIG_PATH' : gsr_ffmpeg_pkgconfig_dir})
    foreach lib : gsr_ffmpeg_libs
        lib_version = run_command(pkgconfig, '--modversion', lib, env : pkgconfig_env, check : true).stdout().strip()
        lib_cflags = run_command(pkgconfig, '--cflags', lib, env : pkgconfig_env, check : true).stdout().split()
        lib_ldflags = run_command(pkgconfig, '--libs', lib, env : pkgconfig_env, check : true).stdout().split()
        meson.override_dependency(lib, declare_dependency(compile_args : lib_cflags, link_args : lib_ldflags, version : lib_version))
    endforeach
endif

subdir('tools/common')
subdir('tools/gsr-video-player')
subdir('tools/gsr-video-thumbnailer')
subdir('tools/gsr-video-metadata')
subdir('tools/gsr-video-editor')
subdir('tools/gsr-kwin-helper')
subdir('tools/gsr-gnome-helper')

install_subdir('images', install_dir : gsr_ui_resources_path)
install_data('LICENSE', install_dir : licenses_path)
install_subdir('external_licenses', install_dir : licenses_path, strip_directory : true)
install_subdir('shaders', install_dir : gsr_ui_resources_path)
install_subdir('translations', install_dir : gsr_ui_resources_path)
install_man('sgsr-ui.1', 'sgsr-ui-cli.1')

if get_option('desktop-files') == true
    install_data(files('sourisgsr.desktop'), install_dir : join_paths(prefix, datadir, 'applications'))
    install_subdir('icons/hicolor', install_dir : icons_path)

    gnome = import('gnome')
    gnome.post_install(update_desktop_database : true)
endif

if get_option('capabilities') == true
    meson.add_install_script('meson_post_install.sh')
endif

endif # is_windows

project('sourisgsr', 'c', 'cpp', version : '6.2.1', default_options : ['c_std=gnu11', 'cpp_std=c++17', 'warning_level=2'])

is_windows = build_machine.system() == 'windows'
is_linux = build_machine.system() == 'linux'

cc = meson.get_compiler('c')
if cc.get_id() != 'msvc'
    add_project_arguments('-Wshadow', language : 'c')
else
    add_project_arguments('/experimental:c11atomics', language : 'c')
endif
if get_option('buildtype') == 'debug'
    if cc.get_id() != 'msvc'
        add_project_arguments('-g3', language : 'c')
    endif
elif get_option('buildtype') == 'release'
    add_project_arguments('-DNDEBUG', language : 'c')
endif

if is_windows
    add_project_arguments('-DSOURIS_WINDOWS', language : ['c', 'cpp'])
    add_project_arguments('-D_SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS', language : 'cpp')
endif

src_lib = [
    'src/capture/capture.c',
    'src/encoder/encoder.c',
    'src/encoder/packet_queue.c',
    'src/encoder/video/video.c',
    'src/encoder/video/software.c',
    'src/encoder/video/d3d11.c',
    'src/replay_buffer/replay_buffer.c',
    'src/replay_buffer/replay_buffer_ram.c',
    'src/replay_buffer/replay_buffer_disk.c',
    'src/log.c',
    'src/json.c',
    'src/ffmpeg_utils.c',
    'src/recorder/audio_codec.c',
    'src/recorder/video_codec.c',
    'src/recorder/codec_select.c',
    'src/recorder/windowing.c',
    'src/recorder/capture_source.c',
    'src/recorder/capture_setup.c',
    'src/recorder/audio_input.c',
    'src/recorder/audio_capture.c',
    'src/recorder/audio_resampler.c',
    'src/recorder/recording_clock.c',
    'src/recorder/frame_pacing.c',
    'src/recorder/frame_queue.c',
    'src/recorder/perf_metrics.c',
    'src/recorder/win_encoder_settings.c',
    'src/recorder/muxer.c',
    'src/recorder/replay_save.c',
    'src/recorder/screenshot.c',
    'src/recorder/recorder.c',
    'src/cli/ipc.c',
    'src/egl.c',
    'src/shader.c',
    'src/color_conversion.c',
    'src/utils.c',
    'src/library_loader.c',
    'src/image_writer.c',
    'src/args_parser.c',
    'src/defs.c',
    'src/plugins.c',
    'src/souris_gain.c',
    'src/souris_scaler.c',
    'src/souris_window_list.c',
    'src/souris_gsr.c',
    'src/window/window.c',
    # Platform-neutral SourisGSR shims (working stubs on Linux, real
    # implementations live in src/capture/win/ and are added below).
    'src/capture/win_capture_stub.c',
    'src/encoder/video/souris_win_encode.c',
]
# CLI entry point kept separate so the same sources can be archived as
# libsouris_gsr for the Rust SDK (see sdk/rust/souris-gsr-sdk/build.rs).
src_cli_main = ['src/cli/main.c']
src = src_lib + src_cli_main

if is_linux
    linux_src = [
        'src/cli/commands.c',
        'src/souris_win_audio_stub.c',
        'src/platform/platform_linux.c',
        'kms/client/kms_client.c',
        'src/capture/kms.c',
        'src/capture/v4l2.c',
        'src/encoder/video/nvenc.c',
        'src/encoder/video/vaapi.c',
        'src/encoder/video/vulkan.c',
        'src/codec_query/nvenc.c',
        'src/codec_query/vaapi.c',
        'src/codec_query/vulkan.c',
        'src/cuda.c',
        'src/window/wayland.c',
        'src/kde_night_light.c',
        'src/wayland_host_bridge.c',
        'src/dbus.c',
        'src/sound.c',
    ]
    src_lib += linux_src
    src += linux_src
    subdir('protocol')
    src_lib += protocol_src
    src += protocol_src
endif

if is_windows
    # Real Windows backends: WGC (default, window+monitor) with DXGI monitor
    # fallback, WASAPI audio (loopback/mic/per-app). See docs/WINDOWS_PORT.md.
    win_src = [
        'src/cli/commands_win.c',
        'src/capture/win/wgc.cpp',
        'src/capture/win/dxgi.cpp',
        'src/capture/win/d3d11_scaler.cpp',
        'src/souris_win_audio_wasapi.cpp',
        'src/platform/platform_windows.c',
        'src/window/win32.c',
        'src/capture/win/win_capture.cpp',
        'src/codec_query/win.c',
    ]
    src_lib += win_src
    src += win_src
endif

m_dep = cc.find_library('m', required : not is_windows)

ffmpeg_static = get_option('ffmpeg_static')
ffmpeg_shared = get_option('ffmpeg_shared')
ffmpeg_build_rpath = ''

if ffmpeg_static and ffmpeg_shared
    error('The ffmpeg_static and ffmpeg_shared options can not both be enabled')
endif

if get_option('ffmpeg_decoding') and not ffmpeg_shared
    error('The ffmpeg_decoding option requires the ffmpeg_shared option')
endif

# Overrides the libav* dependencies below with ffmpeg built from source.
if ffmpeg_static or ffmpeg_shared
    subdir('extra/ffmpeg')
    add_project_arguments('-DGSR_FFMPEG_BUNDLED', language : 'c')
endif

dep = [
    m_dep,
    dependency('threads'),
    dependency('libavcodec'),
    dependency('libavformat'),
    dependency('libavutil'),
    dependency('libswresample'),
    dependency('libavfilter'),
]

if is_linux
    dep += [
        dependency('libpulse'),
        dependency('libva'),
        dependency('libva-drm'),
        dependency('libdrm'),
        dependency('wayland-egl'),
        dependency('wayland-client'),
        dependency('dbus-1'),
        dependency('libcap'),
    ]
endif

if is_windows
    # System libraries: no pkg-config needed (SDK + vcpkg for FFmpeg).
    win_cpp = meson.get_compiler('cpp')
    dep += [
        win_cpp.find_library('d3d11'),
        win_cpp.find_library('dxgi'),
        cc.find_library('dxguid', required : true),
        cc.find_library('mmdevapi', required : true),
        win_cpp.find_library('ole32'),
        win_cpp.find_library('avrt'),
        win_cpp.find_library('dwmapi'),
        win_cpp.find_library('mfplat'),
        win_cpp.find_library('ws2_32'),
        win_cpp.find_library('windowsapp'),
        win_cpp.find_library('shcore'),
        # timeBeginPeriod/timeEndPeriod for 1ms frame pacing (platform_windows.c).
        cc.find_library('winmm', required : true),
        win_cpp.find_library('user32'),
        win_cpp.find_library('gdi32'),
        win_cpp.find_library('shell32'),
        win_cpp.find_library('bcrypt'),
    ]
endif

uses_pipewire = false

# PipeWire backends only exist on Linux.
if is_linux and get_option('portal') == true
    portal_src = [
        'src/capture/portal.c',
        'src/pipewire_video.c',
    ]
    src_lib += portal_src
    src += portal_src
    add_project_arguments('-DGSR_PORTAL', language : 'c')
    uses_pipewire = true
endif

if is_linux and get_option('app_audio') == true
    app_audio_src = [
        'src/pipewire_audio.c',
    ]
    src_lib += app_audio_src
    src += app_audio_src
    add_project_arguments('-DGSR_APP_AUDIO', language : 'c')
    uses_pipewire = true
endif

# Windows captures application audio with WASAPI process loopback
# (see souris_win_audio_wasapi.cpp), so app audio is always available there
# without PipeWire/libspa.
if is_windows
    add_project_arguments('-DGSR_APP_AUDIO', language : 'c')
endif

if uses_pipewire == true
    dep += [
        dependency('libpipewire-0.3'),
        dependency('libspa-0.2'),
    ]
endif

add_project_arguments('-DGSR_VERSION="' + meson.project_version() + '"', language: 'c')

if is_linux
    executable('sgsr-kms-server', 'kms/server/kms_server.c', dependencies : dependency('libdrm'), c_args : '-fstack-protector-all', install : true)
endif
sgsr_cli_deps = []
if is_windows
    sgsr_cli_deps += [cc.find_library('ws2_32', required : true)]
endif
executable('sgsr-cli', ['tools/gsr-cli/main.c', 'src/json.c', 'src/log.c'], dependencies : sgsr_cli_deps, install : true)
executable('sgsr', src, dependencies : dep, build_rpath : ffmpeg_build_rpath, install : true)

# Embeddable engine for the Rust SDK (same sources as the CLI minus main).
# Static lib is what build.rs links (SOURIS_GSR_LIB_DIR/libsouris_gsr.a);
# shared lib is for distro packagers / dlopen embedders.
souris_gsr_static = static_library('souris_gsr', src_lib, dependencies : dep, install : true)
sgsr_shared_c_args = []
if is_windows
    # Make the shared library export the public sgsr_* symbols (SGSR_API).
    sgsr_shared_c_args += ['-DSGSR_BUILDING_DLL']
endif
souris_gsr_shared = shared_library('souris_gsr_shared', src_lib, dependencies : dep,
    c_args : sgsr_shared_c_args, version : meson.project_version(), install : true)

install_headers('../include/souris_gsr.h', subdir : 'souris')
install_headers('plugin/plugin.h', install_dir : 'include/sgsr')

# Offline unit tests for recording-only gain (no EGL/GPU needed).
avutil_dep = dependency('libavutil')
test_gain = executable('test-gain', ['tests/test_gain.c', 'src/souris_gain.c'],
    dependencies : [avutil_dep, m_dep],
    include_directories : include_directories('include'))
test('gain math + resolve + mic heuristic', test_gain)

test_scaler = executable('test-scaler', ['tests/test_scaler.c', 'src/souris_scaler.c'],
    dependencies : [m_dep],
    include_directories : include_directories('include'))
test('scaler downscale + CAS + bitrate', test_scaler)

test_frame_pacing = executable('test-recorder-timing', ['tests/test_recorder_timing.c', 'src/recorder/frame_pacing.c'],
    dependencies : [m_dep],
    include_directories : include_directories('include'))
test('recorder frame pacing 60/144/240, behind, pause, content', test_frame_pacing)

test_perf_metrics = executable('test-perf-metrics', ['tests/test_perf_metrics.c', 'src/recorder/perf_metrics.c', 'src/recorder/frame_pacing.c'],
    dependencies : [m_dep],
    include_directories : include_directories('include'))
test('recording metrics counters and per-second rates', test_perf_metrics)

packet_queue_platform_src = is_windows ? 'src/platform/platform_windows.c' : 'src/platform/platform_linux.c'
packet_queue_deps = [m_dep, dependency('libavcodec'), dependency('threads')]
if is_windows
    packet_queue_deps += [cc.find_library('ws2_32'), cc.find_library('shell32'), cc.find_library('bcrypt'), cc.find_library('winmm'), cc.find_library('avrt')]
endif
test_packet_queue = executable('test-packet-queue', ['tests/test_packet_queue.c', 'src/encoder/packet_queue.c', packet_queue_platform_src],
    dependencies : packet_queue_deps,
    include_directories : include_directories('include'))
test('bounded writer queue backpressure and shutdown', test_packet_queue)

frame_queue_deps = [m_dep, dependency('libavutil'), dependency('threads')]
if is_windows
    frame_queue_deps += [cc.find_library('ws2_32'), cc.find_library('shell32'), cc.find_library('bcrypt'), cc.find_library('winmm'), cc.find_library('avrt')]
endif
test_frame_queue = executable('test-frame-queue',
    ['tests/test_frame_queue.c', 'src/recorder/frame_queue.c', 'src/recorder/frame_pacing.c', packet_queue_platform_src],
    dependencies : frame_queue_deps,
    include_directories : include_directories('include'))
test('bounded capture->encoder queue, stall drops and CFR timeline', test_frame_queue)


test_window_list = executable('test-window-list', ['tests/test_window_list.c', 'src/souris_window_list.c'],
    include_directories : include_directories('include'))
test('window list and monitor enumeration', test_window_list)

# vol= parser tests link the static engine lib (no display/server needed).
test_volparse = executable('test-volparse', ['tests/test_volparse.c'],
    link_with : souris_gsr_static, dependencies : dep,
    include_directories : include_directories('include'))
test('vol= parse + tracks + resolve precedence', test_volparse)

# C ABI layout and lifecycle/concurrency (registry, idempotent stop, callback
# reentrancy). The engine-dependent part skips when capture is unavailable.
test_c_abi_layout = executable('test-c-abi-layout', ['tests/test_c_abi_layout.c'],
    include_directories : [include_directories('include'), include_directories('../include')])
test('C ABI struct layout', test_c_abi_layout)

test_c_abi_concurrency = executable('test-c-abi-concurrency', ['tests/test_c_abi_concurrency.c'],
    link_with : souris_gsr_static, dependencies : dep,
    include_directories : [include_directories('include'), include_directories('../include')])
test('C ABI lifecycle, stop idempotency and callback reentrancy', test_c_abi_concurrency,
    timeout : 120, is_parallel : false)

test_replay_disk_race = executable('test-replay-disk-race', ['tests/test_replay_disk_race.c'],
    link_with : souris_gsr_static, dependencies : dep,
    include_directories : include_directories('include'))
test('replay disk buffer clone/append race', test_replay_disk_race)

test_ipc_stress = executable('test-ipc-stress', ['tests/test_ipc_stress.c'],
    link_with : souris_gsr_static, dependencies : dep,
    include_directories : include_directories('include'))
test('IPC partial reads, concurrent clients and clean shutdown', test_ipc_stress)

# Strict platform abstraction unit test (Win32 & POSIX)
platform_test_src = ['tests/test_platform.c']
if is_windows
    platform_test_src += ['src/platform/platform_windows.c']
else
    platform_test_src += ['src/platform/platform_linux.c']
endif

platform_deps = [m_dep]
if is_windows
    win_c = meson.get_compiler('c')
    platform_deps += [win_c.find_library('ws2_32'), win_c.find_library('shell32'), win_c.find_library('bcrypt'), win_c.find_library('winmm')]
else
    platform_deps += [dependency('threads')]
endif

test_platform = executable('test-platform', platform_test_src,
    dependencies : platform_deps,
    include_directories : include_directories('include'))
test('platform abstraction (clock, sleep, threads, mutex, fs, ipc)', test_platform)

if is_windows
    win_window_deps = [m_dep, win_c.find_library('user32'), win_c.find_library('gdi32')]
    test_win32_window = executable('test-window-win32', ['tests/test_window_win32.c', 'src/window/win32.c',
        'src/window/window.c'],
        dependencies : win_window_deps,
        include_directories : include_directories('include'))
    test('win32 window and monitor enumeration', test_win32_window)

    win_cap_deps = [m_dep, win_cpp.find_library('d3d11'), win_cpp.find_library('dxgi'), win_c.find_library('dxguid'), win_cpp.find_library('ole32'), win_cpp.find_library('user32'), win_cpp.find_library('windowsapp'), win_c.find_library('ws2_32'), win_c.find_library('shell32'), win_c.find_library('bcrypt'), win_c.find_library('winmm'), win_c.find_library('avrt'), dependency('libavutil'), dependency('libavcodec')]
    test_capture_win = executable('test-capture-win', [
        'tests/test_capture_win.cpp',
        'src/capture/win/wgc.cpp',
        'src/capture/win/dxgi.cpp',
        'src/capture/win/d3d11_scaler.cpp',
        'src/capture/win/win_capture.cpp',
        'src/capture/win_capture_stub.c',
        'src/capture/capture.c',
        'src/encoder/video/d3d11.c',
        'src/encoder/video/souris_win_encode.c',
        'src/codec_query/win.c',
        'src/souris_scaler.c',
        'src/platform/platform_windows.c',
        'src/log.c'
    ],
        dependencies : win_cap_deps,
        include_directories : include_directories('include'))
    test('windows 11 WGC and DXGI capture engine', test_capture_win)

    test_encoder_win = executable('test-encoder-win', [
        'tests/test_encoder_win.c',
        'src/codec_query/win.c',
        'src/encoder/video/souris_win_encode.c',
        'src/recorder/win_encoder_settings.c',
        'src/log.c'
    ],
        dependencies : [m_dep, dependency('libavutil'), dependency('libavcodec')],
        include_directories : include_directories('include'))
    test('windows video encoders query and fallback selection', test_encoder_win)

    test_audio_wasapi = executable('test-audio-wasapi', [
        'tests/test_audio_wasapi.cpp',
        'src/souris_win_audio_wasapi.cpp',
        'src/souris_scaler.c',
        'src/window/window.c',
        'src/window/win32.c',
        'src/platform/platform_windows.c',
        'src/utils.c',
        'src/log.c'
    ],
        dependencies : [m_dep, dependency('libswresample'), dependency('libavutil'), win_cpp.find_library('ole32'), win_cpp.find_library('oleaut32'), win_cpp.find_library('user32'), win_cpp.find_library('gdi32'), win_cpp.find_library('avrt'), win_cpp.find_library('mmdevapi'), win_cpp.find_library('windowsapp'), win_c.find_library('ws2_32'), win_c.find_library('shell32'), win_c.find_library('bcrypt'), win_c.find_library('winmm')],
        include_directories : include_directories('include'))
    test('windows WASAPI audio subsystem and loopback capture', test_audio_wasapi)

    test_cli_parity = executable('test-cli-parity', [
        'tests/test_cli_parity.c',
        'src/args_parser.c',
        'src/cli/commands_win.c',
        'src/recorder/capture_source.c',
        'src/capture/win/wgc.cpp',
        'src/souris_win_audio_wasapi.cpp',
        'src/codec_query/win.c',
        'src/encoder/video/souris_win_encode.c',
        'src/souris_scaler.c',
        'src/window/window.c',
        'src/utils.c',
        'src/platform/platform_windows.c',
        'src/log.c'
    ],
        dependencies : [m_dep, dependency('libswresample'), dependency('libavutil'), dependency('libavcodec'), dependency('libavformat'), win_cpp.find_library('ole32'), win_cpp.find_library('user32'), win_cpp.find_library('d3d11'), win_cpp.find_library('dxgi'), cc.find_library('dxguid', required : true), cc.find_library('mmdevapi', required : true), win_cpp.find_library('windowsapp'), win_c.find_library('ws2_32'), win_c.find_library('shell32'), win_c.find_library('bcrypt'), win_c.find_library('winmm')],
        include_directories : include_directories('include'))
    test('windows CLI argument parser and commands parity', test_cli_parity)

    test_c_abi_v3 = executable('test-c-abi-v3', ['tests/test_c_abi_v3.c'],
        link_with : souris_gsr_static,
        dependencies : dep,
        include_directories : [include_directories('include'), include_directories('../include')])
    test('windows C ABI v3 parity and strict API test', test_c_abi_v3)
endif
if is_linux
    install_man('sgsr.1', 'sgsr-cli.1', 'sgsr-kms-server.1')
    install_subdir('scripts', install_dir: 'share/sourisgsr')
    install_data('LICENSE', install_dir : 'share/licenses/sourisgsr')
    install_subdir('external_licenses', install_dir : 'share/licenses/sourisgsr', strip_directory : true)
endif

if is_linux and get_option('systemd') == true
    install_data(files('extra/sourisgsr.service'), install_dir : 'lib/systemd/user')
endif

if is_linux and get_option('capabilities') == true
    meson.add_install_script('extra/meson_post_install.sh')
endif

if is_linux and get_option('nvidia_suspend_fix') == true
    install_data(files('extra/gsr-nvidia.conf'), install_dir : 'lib/modprobe.d')
endif

if get_option('plugin_examples') == true and is_linux
    shared_library('triangle', 'plugin/examples/hello_triangle/triangle.c',
        dependencies: [dependency('gl'), m_dep],
        name_prefix : '',
        name_suffix: 'so')
endif

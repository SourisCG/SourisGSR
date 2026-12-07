# Win32 + WGL + DirectWrite implementation of mgl/mglpp.
# Agent 3B includes this directory with subdir('win32_mglpp').

win32_mglpp_inc = include_directories('include')
win32_mglpp_external_inc = include_directories('external')

win32_mglpp_cpp = meson.get_compiler('cpp')

win32_mglpp_dep_opengl32 = win32_mglpp_cpp.find_library('opengl32', required : true)
win32_mglpp_dep_user32   = win32_mglpp_cpp.find_library('user32', required : true)
win32_mglpp_dep_gdi32    = win32_mglpp_cpp.find_library('gdi32', required : true)
win32_mglpp_dep_shell32  = win32_mglpp_cpp.find_library('shell32', required : true)
win32_mglpp_dep_ole32    = win32_mglpp_cpp.find_library('ole32', required : true)
win32_mglpp_dep_dwmapi   = win32_mglpp_cpp.find_library('dwmapi', required : true)
win32_mglpp_dep_dwrite   = win32_mglpp_cpp.find_library('dwrite', required : true)
win32_mglpp_dep_gdiplus  = win32_mglpp_cpp.find_library('gdiplus', required : true)

win32_mglpp_deps = [
    win32_mglpp_dep_opengl32,
    win32_mglpp_dep_user32,
    win32_mglpp_dep_gdi32,
    win32_mglpp_dep_shell32,
    win32_mglpp_dep_ole32,
    win32_mglpp_dep_dwmapi,
    win32_mglpp_dep_dwrite,
    win32_mglpp_dep_gdiplus,
]

win32_mglpp_sources = files(
    'src/utf8.cpp',
    'src/clock.cpp',
    'src/key.cpp',
    'src/primitive_type.cpp',
    'src/image.cpp',
    'src/fileutils.cpp',
    'src/gl.cpp',
    'src/mgl.cpp',
    'src/window.cpp',
    'src/graphics.cpp',
    'src/text_engine.cpp',
    'src/text.cpp',
    'src/text_edit.cpp',
    'src/mglpp.cpp',
    'src/mglpp_window.cpp',
    'src/mglpp_graphics.cpp',
    'src/mglpp_system.cpp',
)

win32_mglpp_cpp_args = [
    '-D_CRT_SECURE_NO_WARNINGS',
    '-DNOMINMAX',
    '-DWIN32_LEAN_AND_MEAN',
    '-DUNICODE',
    '-D_UNICODE',
]

win32_mglpp_lib = static_library(
    'win32_mglpp',
    win32_mglpp_sources,
    include_directories : [win32_mglpp_inc, win32_mglpp_external_inc],
    dependencies : win32_mglpp_deps,
    cpp_args : win32_mglpp_cpp_args,
    install : false,
)

win32_mglpp_dep = declare_dependency(
    include_directories : [win32_mglpp_inc, win32_mglpp_external_inc],
    link_with : win32_mglpp_lib,
    dependencies : win32_mglpp_deps,
)

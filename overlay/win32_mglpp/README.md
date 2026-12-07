# win32_mglpp

Clean Win32 + WGL + DirectWrite implementation of the `mgl`/`mglpp` APIs used by
`overlay/`.

## Integration

From `overlay/meson.build`:

```meson
subdir('win32_mglpp')
# use win32_mglpp_dep instead of the Linux mglpp subproject on Windows
```

`win32_mglpp_dep` exposes:

- `win32_mglpp/include` (mgl + mglpp headers)
- `win32_mglpp/external` (stb_image)
- links against `opengl32`, `user32`, `gdi32`, `shell32`, `ole32`, `dwmapi`,
  `dwrite` and `gdiplus`.

Make sure `win32_mglpp/include` appears before
`depends/mglpp/include` / `depends/mglpp/depends/mgl/include` in the include
path, or do not add the vendored Linux mglpp include directories on Windows.

## Notes

- Windows are borderless `WS_POPUP` overlays (`WS_EX_TOPMOST | WS_EX_TOOLWINDOW`)
  when the create params request an overlay / alpha window.
- `support_alpha` enables an 8-bit alpha WGL pixel format plus
  `DwmExtendFrameIntoClientArea(MARGINS{-1,-1,-1,-1})`, so
  `glClearColor(0, 0, 0, alpha)` produces a translucent desktop/game backdrop.
- `set_visible(false)` always calls `ShowWindow(hwnd, SW_HIDE)`.
- Text is rasterized with DirectWrite into RGBA OpenGL textures and modulated
  with the requested text color. Wrapping, ellipsis, caret hit-testing,
  selection ranges, clipping, IME-free UTF-8 insertion, masking and number
  entry are supported.
- `get_egl_display()` / `get_egl_context()` return `nullptr` on Win32.

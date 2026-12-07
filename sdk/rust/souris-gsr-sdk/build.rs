//! Link helper for the `ffi` feature.
//!
//! Set `SOURIS_GSR_LIB_DIR` to a directory containing `libsouris_gsr.a` (or `souris_gsr.lib`)
//! (archived from a core meson build, minus the CLI `main` object).
//! Optionally set `SOURIS_GSR_PKG_CONFIG_PATH` to prepend entries to
//! `PKG_CONFIG_PATH` (e.g. a sysroot with libcap-devel-only headers).
//! Without `SOURIS_GSR_LIB_DIR`, `cargo check --features ffi` still
//! typechecks (no linking).

fn main() {
    println!("cargo::rerun-if-env-changed=SOURIS_GSR_LIB_DIR");
    println!("cargo::rerun-if-env-changed=SOURIS_GSR_PKG_CONFIG_PATH");
    if std::env::var("CARGO_FEATURE_FFI").is_err() {
        return;
    }
    if std::env::var("SOURIS_GSR_LIB_DIR").is_err() {
        return;
    }
    let dir = std::env::var("SOURIS_GSR_LIB_DIR").unwrap();
    let target_os = std::env::var("CARGO_CFG_TARGET_OS").unwrap_or_default();

    if target_os == "windows" {
        // Meson's MSVC static_library output is `libsouris_gsr.a`. Rust/MSVC
        // expects `souris_gsr.lib`, so copy it into OUT_DIR under that name
        // instead of forcing users to rename it by hand.
        let out_dir = std::env::var("OUT_DIR").expect("OUT_DIR is not set");
        let lib_path = std::path::Path::new(&dir).join("souris_gsr.lib");
        let archive_path = std::path::Path::new(&dir).join("libsouris_gsr.a");
        let mut search_dir = dir.clone();
        if !lib_path.exists() && archive_path.exists() {
            let copied_lib = std::path::Path::new(&out_dir).join("souris_gsr.lib");
            std::fs::copy(&archive_path, &copied_lib).unwrap_or_else(|err| {
                panic!(
                    "failed to copy {} to {}: {err}",
                    archive_path.display(),
                    copied_lib.display()
                )
            });
            println!("cargo::rerun-if-changed={}", archive_path.display());
            search_dir = out_dir;
        }

        println!("cargo::rustc-link-search=native={search_dir}");
        println!("cargo::rustc-link-lib=static=souris_gsr");

        let target_env = std::env::var("CARGO_CFG_TARGET_ENV").unwrap_or_default();
        // FFmpeg libraries
        for lib in ["avcodec", "avformat", "avutil", "swresample", "avfilter"] {
            println!("cargo::rustc-link-lib={lib}");
        }
        // C++ runtime (WGC/DXGI/WASAPI C++ translation units)
        if target_env == "gnu" {
            println!("cargo::rustc-link-lib=stdc++");
        }
        // Win32 / D3D11 / DXGI / WASAPI / WinRT system libraries
        for lib in [
            "ole32",
            "oleaut32",
            "user32",
            "gdi32",
            "shell32",
            "ws2_32",
            "bcrypt",
            "d3d11",
            "dxgi",
            "dxguid",
            "dwmapi",
            "shcore",
            "mmdevapi",
            "avrt",
            "winmm",
            "ksuser",
            "mfplat",
            "mfuuid",
            "strmiids",
            "windowsapp",
        ] {
            println!("cargo::rustc-link-lib={lib}");
        }
        return;
    }

    println!("cargo::rustc-link-search=native={dir}");
    println!("cargo::rustc-link-lib=static=souris_gsr");

    let mut pkg_path = std::env::var("PKG_CONFIG_PATH").unwrap_or_default();
    if let Ok(extra) = std::env::var("SOURIS_GSR_PKG_CONFIG_PATH") {
        if !pkg_path.is_empty() {
            pkg_path = format!("{extra}:{pkg_path}");
        } else {
            pkg_path = extra.clone();
        }
        // A ".../lib64/pkgconfig" entry usually pairs with a ".../lib64"
        // sibling holding the actual .so files (sysroot case).
        for entry in extra.split(':') {
            if let Some(libdir) = entry.strip_suffix("/pkgconfig") {
                println!("cargo::rustc-link-search=native={libdir}");
            }
        }
    }
    let libs = [
        "libavcodec",
        "libavformat",
        "libavutil",
        "libpulse",
        "libswresample",
        "libavfilter",
        "libva",
        "libva-drm",
        "libdrm",
        "wayland-egl",
        "wayland-client",
        "dbus-1",
        "libcap",
        "libpipewire-0.3",
        "libspa-0.2",
    ];
    for pkg in libs {
        let out = std::process::Command::new("pkg-config")
            .env("PKG_CONFIG_PATH", &pkg_path)
            .arg("--libs")
            .arg(pkg)
            .output();
        if let Ok(out) = out {
            if out.status.success() {
                for token in String::from_utf8_lossy(&out.stdout).split_whitespace() {
                    if let Some(lib) = token.strip_prefix("-l") {
                        println!("cargo::rustc-link-lib={lib}");
                    } else if let Some(path) = token.strip_prefix("-L") {
                        println!("cargo::rustc-link-search=native={path}");
                    }
                }
            }
        }
    }
    println!("cargo::rustc-link-lib=m");
}

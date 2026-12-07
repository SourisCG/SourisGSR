//! Raw + safe bindings to the SourisGSR C ABI (`include/souris_gsr.h`).
//!
//! Enable with the `ffi` feature and link `libsouris_gsr` (built from
//! `core/` with meson, then archived, e.g.):
//! ```sh
//! # from the repo root:
//! meson setup /tmp/sgsr-build core && meson compile -C /tmp/sgsr-build
//! SOURIS_GSR_LIB_DIR=/tmp/sgsr-native cargo test --features ffi -p souris-gsr-sdk
//! ```
//! `SOURIS_GSR_LIB_DIR` must contain `libsouris_gsr.a` (or recognize the
//! system library path). Without it, only `cargo check` works (no linking).

use std::ffi::{CStr, CString};
use std::os::raw::{c_char, c_double, c_int};
use std::path::Path;

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RawError {
    Ok = 0,
    Generic = -1,
    InvalidArg = -2,
    Unsupported = -3,
    NoDevice = -4,
    AlreadyRunning = -5,
    NotRunning = -6,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RawSourceKind {
    Monitor = 0,
    Window = 1,
    Portal = 2,
    Region = 3,
    Focused = 4,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct RawSource {
    pub kind: RawSourceKind,
    pub id: [c_char; 256],
    pub title: [c_char; 256],
    pub width: c_int,
    pub height: c_int,
    pub x: c_int,
    pub y: c_int,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct RawAudioDevice {
    pub name: [c_char; 256],
    pub description: [c_char; 256],
    pub is_input: c_int,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RawEventKind {
    Started = 0,
    Stopped = 1,
    Paused = 2,
    Resumed = 3,
    ReplaySaved = 4,
    FrameDropped = 5,
    Error = 6,
    LevelMeter = 7,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct RawEvent {
    pub kind: RawEventKind,
    pub code: c_int,
    pub data0: c_double,
    pub message: [c_char; 512],
}

pub type RawEventCb = Option<unsafe extern "C" fn(*const RawEvent, *mut std::ffi::c_void)>;

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct RawConfig {
    pub video_source: RawSource,
    pub fps: c_int,
    pub video_codec: *const c_char,
    pub container: *const c_char,
    pub output_path: *const c_char,
    pub audio_inputs: [*const c_char; 8],
    pub num_audio_inputs: c_int,
    pub mic_volume_percent: c_int,
    pub system_volume_percent: c_int,
    pub app_volume_percent: c_int,
    pub replay_buffer_secs: c_int,
    pub record_cursor: c_int,
    pub portal_session_token_path: *const c_char,
    pub restore_portal_session: c_int,
    pub on_event: RawEventCb,
    pub event_userdata: *mut std::ffi::c_void,
    pub resolution_preset: *const c_char,
    pub scaler_mode: *const c_char,
    pub cas_sharpness_percent: c_int,
    pub separate_audio_tracks: c_int,
    pub audio_limiter: c_int,
    pub mic_noise_suppression: c_int,
    pub replay_storage: *const c_char,
    pub video_bitrate_kbps: c_int,
    pub video_quality: *const c_char,
    pub audio_codec: *const c_char,
    pub color_range: c_int,
    pub bitrate_mode: *const c_char,
    pub framerate_mode: *const c_char,
    pub tune: *const c_char,
    pub pixel_format: *const c_char,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct RawChannelLevels {
    pub peak_l: f32,
    pub peak_r: f32,
    pub rms_l: f32,
    pub rms_r: f32,
    pub peak_hold_l: f32,
    pub peak_hold_r: f32,
    pub clip_l: c_int,
    pub clip_r: c_int,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct RawAudioLevels {
    pub mic: RawChannelLevels,
    pub system: RawChannelLevels,
    pub app: RawChannelLevels,
}

#[repr(C)]
pub struct RawRecorder {
    _opaque: [u8; 0],
}

unsafe extern "C" {
    pub fn sgsr_version() -> *const c_char;
    pub fn sgsr_api_version() -> c_int;
    pub fn sgsr_init() -> RawError;
    pub fn sgsr_shutdown();
    pub fn sgsr_enumerate_video_sources(out: *mut *mut RawSource, out_n: *mut usize) -> RawError;
    pub fn sgsr_enumerate_windows(out: *mut *mut RawSource, out_n: *mut usize) -> RawError;
    pub fn sgsr_enumerate_audio_devices(out: *mut *mut RawAudioDevice, out_n: *mut usize) -> RawError;
    pub fn sgsr_free_video_sources(p: *mut RawSource);
    pub fn sgsr_free_audio_devices(p: *mut RawAudioDevice);
    pub fn sgsr_start(config: *const RawConfig, out: *mut *mut RawRecorder) -> RawError;
    pub fn sgsr_start_ex(config: *const RawConfig, config_size: usize, out: *mut *mut RawRecorder) -> RawError;
    pub fn sgsr_stop(r: *mut RawRecorder) -> RawError;
    pub fn sgsr_pause(r: *mut RawRecorder) -> RawError;
    pub fn sgsr_resume(r: *mut RawRecorder) -> RawError;
    pub fn sgsr_save_replay(r: *mut RawRecorder, path: *const c_char) -> RawError;
    pub fn sgsr_save_replay_seconds(r: *mut RawRecorder, seconds: c_int, path: *const c_char) -> RawError;
    pub fn sgsr_screenshot(r: *mut RawRecorder, path: *const c_char) -> RawError;
    pub fn sgsr_set_volumes(r: *mut RawRecorder, mic: c_int, system: c_int, app: c_int) -> RawError;
    pub fn sgsr_get_audio_levels(r: *mut RawRecorder, levels: *mut RawAudioLevels) -> RawError;
    pub fn sgsr_start_replay_recording(r: *mut RawRecorder) -> RawError;
    pub fn sgsr_stop_replay_recording(r: *mut RawRecorder) -> RawError;
    pub fn sgsr_toggle_replay_recording(r: *mut RawRecorder) -> RawError;
    pub fn sgsr_query_info(buf: *mut c_char, buf_size: usize) -> RawError;
    pub fn sgsr_strerror(e: RawError) -> *const c_char;
}

fn cstr_to_string(ptr: *const c_char) -> String {
    if ptr.is_null() {
        return String::new();
    }
    unsafe { CStr::from_ptr(ptr).to_string_lossy().into_owned() }
}

fn fixed_to_string(buf: &[c_char]) -> String {
    let bytes: Vec<u8> = buf.iter().take_while(|&&c| c != 0).map(|&c| c as u8).collect();
    String::from_utf8_lossy(&bytes).into_owned()
}

/// C ABI version string, e.g. "0.3.0-souris".
pub fn version() -> String {
    cstr_to_string(unsafe { sgsr_version() })
}

pub fn api_version() -> i32 {
    unsafe { sgsr_api_version() }
}

/// (name, description, is_input) for every audio device.
pub fn list_audio_devices() -> Result<Vec<(String, String, bool)>, RawError> {
    let mut ptr: *mut RawAudioDevice = std::ptr::null_mut();
    let mut n: usize = 0;
    let rc = unsafe { sgsr_enumerate_audio_devices(&mut ptr, &mut n) };
    if rc != RawError::Ok {
        return Err(rc);
    }
    let mut out = Vec::with_capacity(n);
    for i in 0..n {
        let d = unsafe { &*ptr.add(i) };
        out.push((fixed_to_string(&d.name), fixed_to_string(&d.description), d.is_input != 0));
    }
    unsafe { sgsr_free_audio_devices(ptr) };
    Ok(out)
}

/// Full raw video source metadata returned by `list_video_sources_detailed()`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct VideoSourceInfo {
    pub id: String,
    pub title: String,
    pub kind: RawSourceKind,
    pub width: i32,
    pub height: i32,
    pub x: i32,
    pub y: i32,
}

/// Full metadata for generic video sources (including title and geometry).
pub fn list_video_sources_detailed() -> Result<Vec<VideoSourceInfo>, RawError> {
    let mut ptr: *mut RawSource = std::ptr::null_mut();
    let mut n: usize = 0;
    let rc = unsafe { sgsr_enumerate_video_sources(&mut ptr, &mut n) };
    if rc != RawError::Ok {
        return Err(rc);
    }
    let mut out = Vec::with_capacity(n);
    for i in 0..n {
        let s = unsafe { &*ptr.add(i) };
        out.push(VideoSourceInfo {
            id: fixed_to_string(&s.id),
            title: fixed_to_string(&s.title),
            kind: s.kind,
            width: s.width as i32,
            height: s.height as i32,
            x: s.x as i32,
            y: s.y as i32,
        });
    }
    unsafe { sgsr_free_video_sources(ptr) };
    Ok(out)
}

/// (id, title, kind) for the generic video sources.
pub fn list_video_sources() -> Result<Vec<(String, String, RawSourceKind)>, RawError> {
    Ok(list_video_sources_detailed()?
        .into_iter()
        .map(|s| (s.id, s.title, s.kind))
        .collect())
}

/// (id, title, width, height) for individual windows.
pub fn list_windows() -> Result<Vec<(String, String, i32, i32)>, RawError> {
    let mut ptr: *mut RawSource = std::ptr::null_mut();
    let mut n: usize = 0;
    let rc = unsafe { sgsr_enumerate_windows(&mut ptr, &mut n) };
    if rc != RawError::Ok {
        return Err(rc);
    }
    let mut out = Vec::with_capacity(n);
    for i in 0..n {
        let s = unsafe { &*ptr.add(i) };
        out.push((fixed_to_string(&s.id), fixed_to_string(&s.title), s.width as i32, s.height as i32));
    }
    unsafe { sgsr_free_video_sources(ptr) };
    Ok(out)
}

pub fn path_to_cstring(p: &Path) -> Result<CString, RawError> {
    let s = p.to_str().ok_or(RawError::InvalidArg)?;
    CString::new(s.as_bytes()).map_err(|_| RawError::InvalidArg)
}

pub fn query_info() -> Result<String, RawError> {
    let mut buf = vec![0u8; 4096];
    let rc = unsafe { sgsr_query_info(buf.as_mut_ptr() as *mut c_char, buf.len()) };
    if rc != RawError::Ok {
        return Err(rc);
    }
    let s = unsafe { CStr::from_ptr(buf.as_ptr() as *const c_char) };
    Ok(s.to_string_lossy().into_owned())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn abi_version_matches_header() {
        assert_eq!(api_version(), 3);
        assert!(version().starts_with("0.3"));
    }

    #[test]
    fn abi_enumerate_works() {
        assert_eq!(unsafe { sgsr_init() }, RawError::Ok);
        let has_display =
            std::env::var_os("WAYLAND_DISPLAY").is_some_and(|v| !v.is_empty())
                || std::env::var_os("DISPLAY").is_some_and(|v| !v.is_empty());

        let audio = list_audio_devices().unwrap();
        if !audio.is_empty() {
            assert_eq!(audio[0].0, "default_output");
        }
        let video = list_video_sources().unwrap();
        // Real monitors when a display is available, else stub screen+portal (or empty headless).
        if has_display {
            assert!(video.len() >= 2);
            assert!(video.iter().any(|(_, _, k)| *k == RawSourceKind::Portal));
        }

        // Test window enumeration
        let windows = list_windows().unwrap();
        if has_display {
            assert!(!windows.is_empty(), "expected at least one window entry or portal fallback");
        }

        unsafe { sgsr_shutdown() };
    }

    #[test]
    fn abi_rejects_bad_args() {
        assert_eq!(unsafe { sgsr_init() }, RawError::Ok);
        let mut rec: *mut RawRecorder = std::ptr::null_mut();
        assert_eq!(unsafe { sgsr_start(std::ptr::null(), &mut rec) }, RawError::InvalidArg);
        assert_eq!(unsafe { sgsr_stop(std::ptr::null_mut()) }, RawError::InvalidArg);
        assert_eq!(unsafe { sgsr_set_volumes(std::ptr::null_mut(), 0, 0, 0) }, RawError::InvalidArg);
        unsafe { sgsr_shutdown() };
    }
}

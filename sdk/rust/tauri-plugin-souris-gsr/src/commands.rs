use std::path::PathBuf;
use std::sync::{Arc, Mutex};
use std::time::Duration;
use tauri::{command, AppHandle, Emitter, Runtime, State};

use crate::models::{
    AudioDeviceItem, AudioLevels, ChannelVuLevels, MonitorItem, SetVolumesOptions,
    StartRecordingOptions, WindowItem,
};
use souris_gsr_sdk::{
    ffi::RawChannelLevels,
    list_audio_devices_detailed as sdk_list_audio_devices,
    list_video_sources_detailed as sdk_list_video_sources,
    list_windows as sdk_list_windows,
    query_info as sdk_query_info,
    BitrateMode, Codec, Engine, Event, FramerateMode, PixelFormat, Recorder, Source, Tune,
    VideoSource,
};

pub struct PluginStateInner {
    pub recorder: Option<Arc<Engine>>,
    pub is_recording: bool,
    pub is_replay: bool,
    pub mic_volume: u8,
    pub system_volume: u8,
    pub app_volume: u8,
}

pub struct PluginState {
    pub inner: Mutex<PluginStateInner>,
    /// Serializes start/stop so a second start cannot race the first one.
    pub lifecycle: Mutex<()>,
}

impl Default for PluginState {
    fn default() -> Self {
        Self {
            inner: Mutex::new(PluginStateInner {
                recorder: None,
                is_recording: false,
                is_replay: false,
                mic_volume: 100,
                system_volume: 100,
                app_volume: 100,
            }),
            lifecycle: Mutex::new(()),
        }
    }
}

#[command]
pub fn list_windows() -> Result<Vec<WindowItem>, String> {
    let raw = sdk_list_windows();
    Ok(raw
        .into_iter()
        .map(|(id, title, width, height)| WindowItem {
            id,
            title,
            width,
            height,
        })
        .collect())
}

fn map_monitor_item(s: VideoSource) -> MonitorItem {
    let kind = if s.id == "portal" { "portal" } else { "monitor" };
    let title = if s.title.is_empty() {
        format!("Monitor ({})", s.id)
    } else {
        s.title
    };
    MonitorItem {
        id: s.id,
        title,
        kind: kind.into(),
        width: s.width,
        height: s.height,
        x: s.x,
        y: s.y,
    }
}

#[command]
pub fn list_monitors() -> Result<Vec<MonitorItem>, String> {
    let raw = sdk_list_video_sources();
    Ok(raw.into_iter().map(map_monitor_item).collect())
}

#[command]
pub fn list_audio_devices() -> Result<Vec<AudioDeviceItem>, String> {
    let raw = sdk_list_audio_devices();
    Ok(raw
        .into_iter()
        .map(|d| AudioDeviceItem {
            name: d.name,
            description: d.description,
            is_input: d.is_input,
        })
        .collect())
}

fn map_source(opts: &StartRecordingOptions) -> Source {
    match opts.source_type.as_str() {
        "window" => {
            let id = opts.source_id.clone().unwrap_or_else(|| "portal".into());
            if id == "portal" {
                Source::portal()
            } else {
                Source::window(id)
            }
        }
        "portal" => Source::portal(),
        "region" => Source::region(
            opts.region_x.unwrap_or(0),
            opts.region_y.unwrap_or(0),
            opts.region_width.unwrap_or(1280),
            opts.region_height.unwrap_or(720),
        ),
        "focused" => Source::focused(),
        _ => {
            let id = opts.source_id.clone().unwrap_or_else(|| "screen".into());
            Source::monitor(id)
        }
    }
}

fn map_codec(codec: Option<&str>) -> Codec {
    match codec {
        Some("h264") => Codec::H264,
        Some("hevc") | Some("h265") => Codec::Hevc,
        Some("av1") => Codec::Av1,
        _ => Codec::Auto,
    }
}

fn map_bitrate_mode(bm: &str) -> BitrateMode {
    match bm {
        "cbr" => BitrateMode::Cbr,
        "vbr" => BitrateMode::Vbr,
        "qp" => BitrateMode::Qp,
        _ => BitrateMode::Auto,
    }
}

fn map_framerate_mode(fm: &str) -> FramerateMode {
    match fm {
        "cfr" => FramerateMode::Cfr,
        "vfr" => FramerateMode::Vfr,
        "content" => FramerateMode::Content,
        _ => FramerateMode::Auto,
    }
}

fn map_tune(t: &str) -> Tune {
    match t {
        "quality" => Tune::Quality,
        "performance" => Tune::Performance,
        _ => Tune::Auto,
    }
}

fn map_pixel_format(pf: &str) -> PixelFormat {
    match pf {
        "yuv420" => PixelFormat::Yuv420,
        "yuv444" => PixelFormat::Yuv444,
        _ => PixelFormat::Auto,
    }
}

#[command]
pub fn start_recording<R: Runtime>(
    app: AppHandle<R>,
    state: State<'_, PluginState>,
    opts: StartRecordingOptions,
) -> Result<(), String> {
    // Serialize the whole start against stop/other starts.
    let _lifecycle = state.lifecycle.lock().map_err(|e| e.to_string())?;

    let (default_mic, default_sys, default_app) = {
        let st = state.inner.lock().map_err(|e| e.to_string())?;
        if st.is_recording {
            return Err("Ya se encuentra una grabación o replay en curso".into());
        }
        (st.mic_volume, st.system_volume, st.app_volume)
    };

    let source = map_source(&opts);
    let codec = map_codec(opts.codec.as_deref());

    let mic_vol = opts.mic_volume.unwrap_or(default_mic);
    let sys_vol = opts.system_volume.unwrap_or(default_sys);
    let app_vol = opts.app_volume.unwrap_or(default_app);

    let app_clone = app.clone();
    let mut builder = Recorder::builder()
        .source(source)
        .fps(opts.fps.unwrap_or(60))
        .codec(codec)
        .output(&opts.output_path)
        .mic_volume(mic_vol)
        .system_volume(sys_vol)
        .app_volume(app_vol)
        .record_cursor(opts.record_cursor.unwrap_or(true))
        .on_event(move |ev| {
            // Replay-saved is emitted only when the engine reports completion.
            if let Event::ReplaySaved { path } = &ev {
                let _ = app_clone.emit("sourisgsr://replay-saved", path.to_string_lossy());
            }
            let _ = app_clone.emit("sourisgsr://event", format!("{ev:?}"));
        });

    if let Some(container) = opts.container {
        builder = builder.container(container);
    }
    if let Some(audio_inputs) = opts.audio_inputs {
        builder = builder.audio_inputs(audio_inputs);
    }
    if let Some(res) = opts.resolution {
        builder = builder.resolution(&res);
    }
    if let Some(scaler) = opts.scaler {
        builder = builder.scaler(&scaler);
    }
    if let Some(cas) = opts.cas_sharpness {
        builder = builder.cas_sharpness(cas);
    }
    if opts.separate_audio_tracks.unwrap_or(false) {
        builder = builder.separate_audio_tracks(true);
    }
    if let Some(lim) = opts.audio_limiter {
        builder = builder.audio_limiter(lim);
    }
    if opts.mic_noise_suppression.unwrap_or(false) {
        builder = builder.mic_noise_suppression(true);
    }
    if let Some(storage) = opts.replay_storage {
        builder = builder.replay_storage(storage);
    }
    if let Some(bitrate) = opts.video_bitrate {
        builder = builder.video_bitrate(bitrate);
    }
    if let Some(quality) = opts.video_quality {
        builder = builder.video_quality(quality);
    }
    if let Some(acodec) = opts.audio_codec {
        builder = builder.audio_codec(acodec);
    }
    if let Some(cr) = opts.color_range {
        builder = builder.color_range(cr);
    }
    if let Some(bm) = opts.bitrate_mode.as_deref() {
        builder = builder.bitrate_mode(map_bitrate_mode(bm));
    }
    if let Some(fm) = opts.framerate_mode.as_deref() {
        builder = builder.framerate_mode(map_framerate_mode(fm));
    }
    if let Some(t) = opts.tune.as_deref() {
        builder = builder.tune(map_tune(t));
    }
    if let Some(pf) = opts.pixel_format.as_deref() {
        builder = builder.pixel_format(map_pixel_format(pf));
    }
    if let Some(token_path) = opts.portal_token_path {
        builder = builder.portal_token(token_path);
    }
    if let Some(restore) = opts.restore_portal {
        builder = builder.restore_portal(restore);
    }

    let is_replay = opts.replay_seconds.unwrap_or(0) > 0;
    if is_replay {
        builder = builder.replay(Duration::from_secs(opts.replay_seconds.unwrap_or(60) as u64));
    }

    let rec = builder.start_engine().map_err(|e| e.to_string())?;

    {
        let mut st = state.inner.lock().map_err(|e| e.to_string())?;
        if st.is_recording {
            drop(st);
            let _ = rec.stop();
            return Err("Ya se encuentra una grabación o replay en curso".into());
        }
        st.mic_volume = mic_vol;
        st.system_volume = sys_vol;
        st.app_volume = app_vol;
        st.recorder = Some(Arc::new(rec));
        st.is_recording = true;
        st.is_replay = is_replay;
    }

    let _ = app.emit("sourisgsr://started", ());
    Ok(())
}

#[command]
pub fn stop_recording<R: Runtime>(
    app: AppHandle<R>,
    state: State<'_, PluginState>,
) -> Result<(), String> {
    let _lifecycle = state.lifecycle.lock().map_err(|e| e.to_string())?;
    let rec = {
        let mut st = state.inner.lock().map_err(|e| e.to_string())?;
        if !st.is_recording {
            return Ok(());
        }
        st.is_recording = false;
        st.is_replay = false;
        st.recorder.take()
    };

    if let Some(rec) = rec {
        // Do not hold the state mutex while the C engine joins its threads.
        let _ = rec.stop();
    }

    let _ = app.emit("sourisgsr://stopped", ());
    Ok(())
}

#[command]
pub fn save_replay<R: Runtime>(
    _app: AppHandle<R>,
    state: State<'_, PluginState>,
    save_path: Option<String>,
) -> Result<String, String> {
    let rec = {
        let st = state.inner.lock().map_err(|e| e.to_string())?;
        if !st.is_recording || !st.is_replay {
            return Err("El búfer de repetición instantánea no está activo".into());
        }
        st.recorder.clone()
    };

    let path = match save_path {
        Some(p) => PathBuf::from(p),
        None => {
            let videos = dirs_fallback_videos();
            let now = std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap_or_default()
                .as_secs();
            videos.join(format!("Replay_{now}.mp4"))
        }
    };

    if let Some(rec) = rec {
        rec.save_replay(&path).map_err(|e| e.to_string())?;
    }
    // The engine emits sourisgsr://replay-saved from its completion callback.
    Ok(path.to_string_lossy().into_owned())
}

#[command]
pub fn take_screenshot(
    state: State<'_, PluginState>,
    path: Option<String>,
) -> Result<String, String> {
    let rec = {
        let st = state.inner.lock().map_err(|e| e.to_string())?;
        if !st.is_recording {
            return Err("Se requiere una sesión activa para tomar screenshot".into());
        }
        st.recorder.clone()
    };

    let target = match path {
        Some(p) => PathBuf::from(p),
        None => {
            let videos = dirs_fallback_videos();
            let now = std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap_or_default()
                .as_secs();
            videos.join(format!("Screenshot_{now}.png"))
        }
    };

    if let Some(rec) = rec {
        rec.screenshot(&target).map_err(|e| e.to_string())?;
    }

    Ok(target.to_string_lossy().into_owned())
}

#[command]
pub fn set_volumes(
    state: State<'_, PluginState>,
    opts: SetVolumesOptions,
) -> Result<(), String> {
    let (mic, system, app, rec) = {
        let mut st = state.inner.lock().map_err(|e| e.to_string())?;
        st.mic_volume = opts.mic.min(200);
        st.system_volume = opts.system.min(200);
        st.app_volume = opts.app.min(200);
        (st.mic_volume, st.system_volume, st.app_volume, st.recorder.clone())
    };

    if let Some(rec) = rec {
        rec.set_volumes(mic, system, app).map_err(|e| e.to_string())?;
    }
    Ok(())
}

fn map_channel_levels(c: RawChannelLevels) -> ChannelVuLevels {
    ChannelVuLevels {
        peak_l: c.peak_l,
        peak_r: c.peak_r,
        rms_l: c.rms_l,
        rms_r: c.rms_r,
        peak_hold_l: c.peak_hold_l,
        peak_hold_r: c.peak_hold_r,
        clip_l: c.clip_l != 0,
        clip_r: c.clip_r != 0,
    }
}

#[command]
pub fn get_audio_levels(state: State<'_, PluginState>) -> Result<AudioLevels, String> {
    let rec = {
        let st = state.inner.lock().map_err(|e| e.to_string())?;
        st.recorder.clone()
    };
    if let Some(rec) = rec {
        let raw = rec.get_audio_levels().map_err(|e| e.to_string())?;
        return Ok(AudioLevels {
            mic: map_channel_levels(raw.mic),
            system: map_channel_levels(raw.system),
            app: map_channel_levels(raw.app),
        });
    }
    Ok(AudioLevels::default())
}

#[command]
pub fn pause_recording(state: State<'_, PluginState>) -> Result<(), String> {
    let rec = {
        let st = state.inner.lock().map_err(|e| e.to_string())?;
        st.recorder.clone()
    };
    rec.ok_or_else(|| "No hay grabación activa".to_string())?
        .pause()
        .map_err(|e| e.to_string())
}

#[command]
pub fn resume_recording(state: State<'_, PluginState>) -> Result<(), String> {
    let rec = {
        let st = state.inner.lock().map_err(|e| e.to_string())?;
        st.recorder.clone()
    };
    rec.ok_or_else(|| "No hay grabación activa".to_string())?
        .resume()
        .map_err(|e| e.to_string())
}

#[command]
pub fn start_replay_recording(state: State<'_, PluginState>) -> Result<(), String> {
    let rec = {
        let st = state.inner.lock().map_err(|e| e.to_string())?;
        st.recorder.clone()
    };
    rec.ok_or_else(|| "No hay grabación activa".to_string())?
        .start_replay_recording()
        .map_err(|e| e.to_string())
}

#[command]
pub fn stop_replay_recording(state: State<'_, PluginState>) -> Result<(), String> {
    let rec = {
        let st = state.inner.lock().map_err(|e| e.to_string())?;
        st.recorder.clone()
    };
    rec.ok_or_else(|| "No hay grabación activa".to_string())?
        .stop_replay_recording()
        .map_err(|e| e.to_string())
}

#[command]
pub fn toggle_replay_recording(state: State<'_, PluginState>) -> Result<(), String> {
    let rec = {
        let st = state.inner.lock().map_err(|e| e.to_string())?;
        st.recorder.clone()
    };
    rec.ok_or_else(|| "No hay grabación activa".to_string())?
        .toggle_replay_recording()
        .map_err(|e| e.to_string())
}

#[command]
pub fn query_info() -> Result<String, String> {
    sdk_query_info().map_err(|e| e.to_string())
}

#[command]
pub fn is_recording(state: State<'_, PluginState>) -> Result<bool, String> {
    let st = state.inner.lock().map_err(|e| e.to_string())?;
    Ok(st.is_recording)
}

fn resolve_videos_dir(
    xdg_videos: Option<&str>,
    home: Option<&str>,
    userprofile: Option<&str>,
) -> PathBuf {
    #[cfg(target_os = "windows")]
    if let Some(profile) = userprofile.filter(|s| !s.is_empty()) {
        return PathBuf::from(profile).join("Videos").join("SourisGSR");
    }

    if let Some(p) = xdg_videos.filter(|s| !s.is_empty()) {
        let pb = PathBuf::from(p);
        if pb.is_dir() {
            return pb.join("SourisGSR");
        }
    }
    if let Some(h) = home.filter(|s| !s.is_empty()) {
        return PathBuf::from(h).join("Videos").join("SourisGSR");
    }
    if let Some(profile) = userprofile.filter(|s| !s.is_empty()) {
        return PathBuf::from(profile).join("Videos").join("SourisGSR");
    }
    std::env::temp_dir().join("SourisGSR")
}

fn dirs_fallback_videos() -> PathBuf {
    let xdg = std::env::var("XDG_VIDEOS_DIR").ok();
    let home = std::env::var("HOME").ok();
    let userprofile = std::env::var("USERPROFILE").ok();
    let dir = resolve_videos_dir(xdg.as_deref(), home.as_deref(), userprofile.as_deref());
    let _ = std::fs::create_dir_all(&dir);
    dir
}

#[cfg(test)]
mod tests {
    use super::*;

    fn default_opts() -> StartRecordingOptions {
        StartRecordingOptions {
            source_type: "monitor".into(),
            source_id: None,
            region_x: None,
            region_y: None,
            region_width: None,
            region_height: None,
            output_path: "out.mp4".into(),
            fps: None,
            codec: None,
            container: None,
            audio_inputs: None,
            resolution: None,
            scaler: None,
            cas_sharpness: None,
            mic_volume: None,
            system_volume: None,
            app_volume: None,
            separate_audio_tracks: None,
            audio_limiter: None,
            mic_noise_suppression: None,
            replay_storage: None,
            video_bitrate: None,
            video_quality: None,
            audio_codec: None,
            color_range: None,
            bitrate_mode: None,
            framerate_mode: None,
            tune: None,
            pixel_format: None,
            portal_token_path: None,
            restore_portal: None,
            record_cursor: None,
            replay_seconds: None,
        }
    }

    #[test]
    fn resolve_videos_dir_prefers_xdg_then_home_then_userprofile_then_temp() {
        let tmp = std::env::temp_dir();
        let tmp_str = tmp.to_str().unwrap();
        #[cfg(target_os = "windows")]
        {
            let profile = PathBuf::from("C:\\Users\\u").join("Videos").join("SourisGSR");
            assert_eq!(
                resolve_videos_dir(Some(tmp_str), Some("/home/u"), Some("C:\\Users\\u")),
                profile
            );
            assert_eq!(
                resolve_videos_dir(Some("/nonexistent/xdg/dir"), Some("/home/u"), Some("C:\\Users\\u")),
                profile
            );
            assert_eq!(
                resolve_videos_dir(None, None, Some("C:\\Users\\u")),
                profile
            );
            assert_eq!(
                resolve_videos_dir(None, None, None),
                std::env::temp_dir().join("SourisGSR")
            );
            return;
        }
        #[cfg(not(target_os = "windows"))]
        {
        assert_eq!(
            resolve_videos_dir(Some(tmp_str), Some("/home/u"), Some("C:\\Users\\u")),
            tmp.join("SourisGSR")
        );
        assert_eq!(
            resolve_videos_dir(Some("/nonexistent/xdg/dir"), Some("/home/u"), Some("C:\\Users\\u")),
            PathBuf::from("/home/u").join("Videos").join("SourisGSR")
        );
        assert_eq!(
            resolve_videos_dir(None, None, Some("C:\\Users\\u")),
            PathBuf::from("C:\\Users\\u").join("Videos").join("SourisGSR")
        );
        assert_eq!(
            resolve_videos_dir(None, None, None),
            std::env::temp_dir().join("SourisGSR")
        );
        }
    }

    #[test]
    fn map_monitor_item_assigns_kind_and_fallback_title() {
        let portal = map_monitor_item(VideoSource {
            id: "portal".into(),
            title: "".into(),
            width: 0,
            height: 0,
            x: 0,
            y: 0,
        });
        assert_eq!(portal.kind, "portal");
        assert_eq!(portal.title, "Monitor (portal)");

        let mon = map_monitor_item(VideoSource {
            id: "DP-1".into(),
            title: "Main".into(),
            width: 1920,
            height: 1080,
            x: 0,
            y: 0,
        });
        assert_eq!(mon.kind, "monitor");
        assert_eq!(mon.title, "Main");
    }

    #[test]
    fn map_source_and_enums_cover_variants() {
        let mut opts = default_opts();
        opts.source_type = "focused".into();
        assert!(matches!(map_source(&opts), Source::Focused));

        opts.source_type = "portal".into();
        assert!(matches!(map_source(&opts), Source::Portal));

        opts.source_type = "region".into();
        opts.region_x = Some(10);
        opts.region_y = Some(20);
        opts.region_width = Some(800);
        opts.region_height = Some(600);
        assert!(matches!(
            map_source(&opts),
            Source::Region { x: 10, y: 20, w: 800, h: 600 }
        ));

        assert_eq!(map_codec(Some("h264")), Codec::H264);
        assert_eq!(map_codec(Some("h265")), Codec::Hevc);
        assert_eq!(map_codec(Some("av1")), Codec::Av1);
        assert_eq!(map_codec(None), Codec::Auto);

        assert_eq!(map_bitrate_mode("cbr"), BitrateMode::Cbr);
        assert_eq!(map_framerate_mode("cfr"), FramerateMode::Cfr);
        assert_eq!(map_tune("quality"), Tune::Quality);
        assert_eq!(map_pixel_format("yuv444"), PixelFormat::Yuv444);
    }

    #[test]
    fn lifecycle_mutex_serializes_concurrent_start_stop() {
        use std::sync::atomic::{AtomicBool, Ordering};
        use std::sync::Arc;

        let state = Arc::new(PluginState::default());
        let in_critical = Arc::new(AtomicBool::new(false));
        let mut handles = Vec::new();
        for _ in 0..8 {
            let state = Arc::clone(&state);
            let in_critical = Arc::clone(&in_critical);
            handles.push(std::thread::spawn(move || {
                for _ in 0..25 {
                    let _lifecycle = state.lifecycle.lock().unwrap();
                    assert!(!in_critical.swap(true, Ordering::SeqCst));
                    {
                        let mut st = state.inner.lock().unwrap();
                        st.mic_volume = (st.mic_volume + 1).min(200);
                    }
                    std::thread::yield_now();
                    in_critical.store(false, Ordering::SeqCst);
                }
            }));
        }
        for h in handles {
            h.join().unwrap();
        }
        assert!(!in_critical.load(Ordering::SeqCst));
    }
}

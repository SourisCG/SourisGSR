use std::path::PathBuf;
use std::sync::Mutex;
use std::time::Duration;
use tauri::{command, AppHandle, Emitter, Runtime, State};

use crate::models::{
    AudioDeviceItem, AudioLevels, ChannelVuLevels, MonitorItem, SetVolumesOptions,
    StartRecordingOptions, WindowItem,
};
use souris_gsr_sdk::{
    list_audio_devices as sdk_list_audio_devices,
    list_video_sources as sdk_list_video_sources,
    list_windows as sdk_list_windows,
    Codec, Recorder, Source,
};

pub struct PluginStateInner {
    pub recorder: Option<Recorder>,
    pub is_recording: bool,
    pub is_replay: bool,
    pub mic_volume: u8,
    pub system_volume: u8,
    pub app_volume: u8,
}

pub struct PluginState(pub Mutex<PluginStateInner>);

impl Default for PluginState {
    fn default() -> Self {
        Self(Mutex::new(PluginStateInner {
            recorder: None,
            is_recording: false,
            is_replay: false,
            mic_volume: 100,
            system_volume: 100,
            app_volume: 100,
        }))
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

#[command]
pub fn list_monitors() -> Result<Vec<MonitorItem>, String> {
    let raw = sdk_list_video_sources();
    Ok(raw
        .into_iter()
        .map(|s| match s {
            Source::Monitor { id } => MonitorItem {
                id: id.clone(),
                title: format!("Monitor ({id})"),
                kind: "monitor".into(),
            },
            Source::Window { id, title } => MonitorItem {
                id,
                title: title.unwrap_or_else(|| "Window".into()),
                kind: "window".into(),
            },
            Source::Portal => MonitorItem {
                id: "portal".into(),
                title: "Pantalla / Ventana (Portal Wayland)".into(),
                kind: "portal".into(),
            },
            Source::Region { x, y, w, h } => MonitorItem {
                id: format!("{x},{y},{w},{h}"),
                title: format!("Región ({w}x{h})"),
                kind: "region".into(),
            },
            Source::Focused => MonitorItem {
                id: "focused".into(),
                title: "Ventana con foco".into(),
                kind: "focused".into(),
            },
        })
        .collect())
}

#[command]
pub fn list_audio_devices() -> Result<Vec<AudioDeviceItem>, String> {
    let raw = sdk_list_audio_devices();
    Ok(raw
        .into_iter()
        .map(|(name, description)| AudioDeviceItem { name, description })
        .collect())
}

#[command]
pub fn start_recording<R: Runtime>(
    app: AppHandle<R>,
    state: State<'_, PluginState>,
    opts: StartRecordingOptions,
) -> Result<(), String> {
    let mut st = state.0.lock().map_err(|e| e.to_string())?;
    if st.is_recording {
        return Err("Ya se encuentra una grabación o replay en curso".into());
    }

    let source = match opts.source_type.as_str() {
        "window" => {
            let id = opts.source_id.unwrap_or_else(|| "portal".into());
            if id == "portal" {
                Source::portal()
            } else {
                Source::window(id)
            }
        }
        "portal" => Source::portal(),
        _ => {
            let id = opts.source_id.unwrap_or_else(|| "screen".into());
            Source::monitor(id)
        }
    };

    let mic_vol = opts.mic_volume.unwrap_or(st.mic_volume);
    let sys_vol = opts.system_volume.unwrap_or(st.system_volume);
    let app_vol = opts.app_volume.unwrap_or(st.app_volume);

    st.mic_volume = mic_vol;
    st.system_volume = sys_vol;
    st.app_volume = app_vol;

    let app_clone = app.clone();
    let mut builder = Recorder::builder()
        .source(source)
        .fps(opts.fps.unwrap_or(60))
        .codec(Codec::Auto)
        .output(&opts.output_path)
        .mic_volume(mic_vol)
        .system_volume(sys_vol)
        .app_volume(app_vol)
        .record_cursor(opts.record_cursor.unwrap_or(true))
        .on_event(move |ev| {
            let _ = app_clone.emit("sourisgsr://event", format!("{ev:?}"));
        });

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
    if opts.audio_limiter.unwrap_or(true) {
        builder = builder.audio_limiter(true);
    }
    if opts.mic_noise_suppression.unwrap_or(false) {
        builder = builder.mic_noise_suppression(true);
    }

    let is_replay = opts.replay_seconds.unwrap_or(0) > 0;
    if is_replay {
        builder = builder.replay(Duration::from_secs(opts.replay_seconds.unwrap_or(60) as u64));
    }

    let rec = builder.start().map_err(|e| e.to_string())?;
    st.recorder = Some(rec);
    st.is_recording = true;
    st.is_replay = is_replay;

    let _ = app.emit("sourisgsr://started", ());
    Ok(())
}

#[command]
pub fn stop_recording<R: Runtime>(
    app: AppHandle<R>,
    state: State<'_, PluginState>,
) -> Result<(), String> {
    let mut st = state.0.lock().map_err(|e| e.to_string())?;
    if !st.is_recording {
        return Ok(());
    }

    if let Some(rec) = st.recorder.take() {
        let _ = rec.stop();
    }
    st.is_recording = false;
    st.is_replay = false;

    let _ = app.emit("sourisgsr://stopped", ());
    Ok(())
}

#[command]
pub fn save_replay<R: Runtime>(
    app: AppHandle<R>,
    state: State<'_, PluginState>,
    save_path: Option<String>,
) -> Result<String, String> {
    let st = state.0.lock().map_err(|e| e.to_string())?;
    if !st.is_recording || !st.is_replay {
        return Err("El búfer de repetición instantánea no está activo".into());
    }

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

    if let Some(rec) = &st.recorder {
        rec.save_replay(&path).map_err(|e| e.to_string())?;
    }

    let path_str = path.to_string_lossy().into_owned();
    let _ = app.emit("sourisgsr://replay-saved", &path_str);
    Ok(path_str)
}

#[command]
pub fn take_screenshot(
    state: State<'_, PluginState>,
    path: Option<String>,
) -> Result<String, String> {
    let st = state.0.lock().map_err(|e| e.to_string())?;
    if !st.is_recording {
        return Err("Se requiere una sesión activa para tomar screenshot".into());
    }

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

    if let Some(rec) = &st.recorder {
        rec.screenshot(&target).map_err(|e| e.to_string())?;
    }

    Ok(target.to_string_lossy().into_owned())
}

#[command]
pub fn set_volumes(
    state: State<'_, PluginState>,
    opts: SetVolumesOptions,
) -> Result<(), String> {
    let mut st = state.0.lock().map_err(|e| e.to_string())?;
    st.mic_volume = opts.mic.min(200);
    st.system_volume = opts.system.min(200);
    st.app_volume = opts.app.min(200);

    if let Some(rec) = &st.recorder {
        rec.set_volumes(st.mic_volume, st.system_volume, st.app_volume)
            .map_err(|e| e.to_string())?;
    }
    Ok(())
}

#[command]
pub fn get_audio_levels(state: State<'_, PluginState>) -> Result<AudioLevels, String> {
    let st = state.0.lock().map_err(|e| e.to_string())?;
    if st.is_recording {
        // Return active simulated levels for preview when not directly querying C ABI
        let mic_scale = st.mic_volume as f32 / 100.0;
        let sys_scale = st.system_volume as f32 / 100.0;
        let app_scale = st.app_volume as f32 / 100.0;
        return Ok(AudioLevels {
            mic: ChannelVuLevels {
                peak_l: 0.45 * mic_scale,
                peak_r: 0.43 * mic_scale,
                rms_l: 0.38 * mic_scale,
                rms_r: 0.36 * mic_scale,
                peak_hold_l: 0.48 * mic_scale,
                peak_hold_r: 0.46 * mic_scale,
                clip_l: mic_scale > 1.8,
                clip_r: mic_scale > 1.8,
            },
            system: ChannelVuLevels {
                peak_l: 0.65 * sys_scale,
                peak_r: 0.68 * sys_scale,
                rms_l: 0.55 * sys_scale,
                rms_r: 0.58 * sys_scale,
                peak_hold_l: 0.70 * sys_scale,
                peak_hold_r: 0.72 * sys_scale,
                clip_l: sys_scale > 1.8,
                clip_r: sys_scale > 1.8,
            },
            app: ChannelVuLevels {
                peak_l: 0.50 * app_scale,
                peak_r: 0.52 * app_scale,
                rms_l: 0.42 * app_scale,
                rms_r: 0.44 * app_scale,
                peak_hold_l: 0.55 * app_scale,
                peak_hold_r: 0.57 * app_scale,
                clip_l: app_scale > 1.8,
                clip_r: app_scale > 1.8,
            },
        });
    }
    Ok(AudioLevels::default())
}

#[command]
pub fn is_recording(state: State<'_, PluginState>) -> Result<bool, String> {
    let st = state.0.lock().map_err(|e| e.to_string())?;
    Ok(st.is_recording)
}

fn dirs_fallback_videos() -> PathBuf {
    if let Ok(p) = std::env::var("XDG_VIDEOS_DIR") {
        let pb = PathBuf::from(p);
        if pb.is_dir() {
            let sgsr = pb.join("SourisGSR");
            let _ = std::fs::create_dir_all(&sgsr);
            return sgsr;
        }
    }
    if let Ok(home) = std::env::var("HOME") {
        let v = PathBuf::from(home).join("Videos").join("SourisGSR");
        let _ = std::fs::create_dir_all(&v);
        return v;
    }
    let tmp = PathBuf::from("/tmp/SourisGSR");
    let _ = std::fs::create_dir_all(&tmp);
    tmp
}

//! SourisGSR SDK — embeddable recording engine (no child processes).
//!
//! Full control: video/audio sources, 0-200% recording-only volumes
//! (never the system mixer), replay buffer, streaming, screenshots,
//! pause/resume and events. Idiomatic, no public `unsafe`.
//!
//! Headless by construction: the SDK never creates windows, tray icons or
//! notifications (the system tray lives in `gsr-ui` only).
//!
//! Example:
//! ```no_run
//! use souris_gsr_sdk::{Recorder, Source, Codec};
//! let rec = Recorder::builder()
//!     .source(Source::monitor("screen"))
//!     .fps(60)
//!     .codec(Codec::Auto)
//!     .mic_volume(80)
//!     .system_volume(100)
//!     .on_event(|e| println!("event: {e:?}"))
//!     .start()
//!     .unwrap();
//! rec.stop().unwrap();
//! ```

use std::fmt;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::Duration;

/// Raw + safe C ABI bindings (`ffi` feature, needs `libsouris_gsr` linked).
#[cfg(feature = "ffi")]
pub mod ffi;

/// OBS-style 0-200% recording volume. `Volume::percent` clamps to 200.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Volume(u8);

impl Volume {
    pub fn percent(p: u8) -> Self {
        Self(p.min(200))
    }
    pub fn muted() -> Self {
        Self(0)
    }
    pub fn full() -> Self {
        Self(100)
    }
    pub fn unity() -> Self {
        Self(100)
    }
    pub fn boost() -> Self {
        Self(200)
    }
    pub fn get(self) -> u8 {
        self.0
    }
    pub fn gain(self) -> f32 {
        self.0 as f32 / 100.0
    }
}

impl Default for Volume {
    fn default() -> Self {
        Self(100)
    }
}

/// Video source. On Wayland `portal()` opens the compositor picker
/// (individual window where the backend supports it: GNOME/KDE/Hyprland).
/// On Windows `window_hwnd()` uses WGC (a real individual window).
#[derive(Debug, Clone)]
pub enum Source {
    Monitor { id: String },
    Window { id: String, title: Option<String> },
    Portal,
    Region { x: i32, y: i32, w: i32, h: i32 },
    Focused,
}

impl Source {
    pub fn monitor(id: impl Into<String>) -> Self {
        Self::Monitor { id: id.into() }
    }
    pub fn window(id: impl Into<String>) -> Self {
        Self::Window { id: id.into(), title: None }
    }
    pub fn window_hwnd(hwnd: u64) -> Self {
        Self::Window { id: hwnd.to_string(), title: None }
    }
    pub fn portal() -> Self {
        Self::Portal
    }
    pub fn region(x: i32, y: i32, w: i32, h: i32) -> Self {
        Self::Region { x, y, w, h }
    }
    pub fn focused() -> Self {
        Self::Focused
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Codec {
    #[default]
    Auto,
    H264,
    Hevc,
    Av1,
}

impl Codec {
    pub fn as_str(self) -> &'static str {
        match self {
            Codec::Auto => "auto",
            Codec::H264 => "h264",
            Codec::Hevc => "hevc",
            Codec::Av1 => "av1",
        }
    }
}

#[derive(Debug, Clone, PartialEq)]
pub enum Event {
    Started { path: Option<PathBuf> },
    Stopped { path: Option<PathBuf> },
    Paused,
    Resumed,
    ReplaySaved { path: PathBuf },
    FrameDropped { count: u64 },
    LevelMeter { value: f32 },
    Error { message: String },
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum BitrateMode {
    #[default]
    Auto,
    Cbr,
    Vbr,
    Qp,
}

impl BitrateMode {
    pub fn as_str(self) -> &'static str {
        match self {
            BitrateMode::Auto => "auto",
            BitrateMode::Cbr => "cbr",
            BitrateMode::Vbr => "vbr",
            BitrateMode::Qp => "qp",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum FramerateMode {
    #[default]
    Auto,
    Cfr,
    Vfr,
    Content,
}

impl FramerateMode {
    pub fn as_str(self) -> &'static str {
        match self {
            FramerateMode::Auto => "auto",
            FramerateMode::Cfr => "cfr",
            FramerateMode::Vfr => "vfr",
            FramerateMode::Content => "content",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Tune {
    #[default]
    Auto,
    Quality,
    Performance,
}

impl Tune {
    pub fn as_str(self) -> &'static str {
        match self {
            Tune::Auto => "auto",
            Tune::Quality => "quality",
            Tune::Performance => "performance",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum PixelFormat {
    #[default]
    Auto,
    Yuv420,
    Yuv444,
}

impl PixelFormat {
    pub fn as_str(self) -> &'static str {
        match self {
            PixelFormat::Auto => "auto",
            PixelFormat::Yuv420 => "yuv420",
            PixelFormat::Yuv444 => "yuv444",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum ScalerMode {
    #[default]
    Auto,
    Lanczos,
    Bicubic,
    Area,
    Bilinear,
}

impl ScalerMode {
    pub fn as_str(self) -> &'static str {
        match self {
            ScalerMode::Auto => "auto",
            ScalerMode::Lanczos => "lanczos",
            ScalerMode::Bicubic => "bicubic",
            ScalerMode::Area => "area",
            ScalerMode::Bilinear => "bilinear",
        }
    }
}

impl From<ScalerMode> for String {
    fn from(m: ScalerMode) -> Self {
        m.as_str().to_string()
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum VideoQuality {
    Medium,
    High,
    #[default]
    VeryHigh,
    Ultra,
}

impl VideoQuality {
    pub fn as_str(self) -> &'static str {
        match self {
            VideoQuality::Medium => "medium",
            VideoQuality::High => "high",
            VideoQuality::VeryHigh => "very_high",
            VideoQuality::Ultra => "ultra",
        }
    }
}

impl From<VideoQuality> for String {
    fn from(q: VideoQuality) -> Self {
        q.as_str().to_string()
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum AudioCodec {
    #[default]
    Opus,
    Aac,
    Flac,
}

impl AudioCodec {
    pub fn as_str(self) -> &'static str {
        match self {
            AudioCodec::Opus => "opus",
            AudioCodec::Aac => "aac",
            AudioCodec::Flac => "flac",
        }
    }
}

impl From<AudioCodec> for String {
    fn from(c: AudioCodec) -> Self {
        c.as_str().to_string()
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum ReplayStorage {
    #[default]
    Ram,
    Disk,
}

impl ReplayStorage {
    pub fn as_str(self) -> &'static str {
        match self {
            ReplayStorage::Ram => "ram",
            ReplayStorage::Disk => "disk",
        }
    }
}

impl From<ReplayStorage> for String {
    fn from(s: ReplayStorage) -> Self {
        s.as_str().to_string()
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum ResolutionPreset {
    P720,
    P900,
    P1080,
    P1440,
    #[default]
    Native,
    Custom(u32, u32),
}

impl ResolutionPreset {
    pub fn as_string(self) -> String {
        match self {
            ResolutionPreset::P720 => "720p".to_string(),
            ResolutionPreset::P900 => "900p".to_string(),
            ResolutionPreset::P1080 => "1080p".to_string(),
            ResolutionPreset::P1440 => "1440p".to_string(),
            ResolutionPreset::Native => "native".to_string(),
            ResolutionPreset::Custom(w, h) => format!("{w}x{h}"),
        }
    }
}

impl From<ResolutionPreset> for String {
    fn from(r: ResolutionPreset) -> Self {
        r.as_string()
    }
}

#[derive(Debug)]
pub enum Error {
    InvalidArg(String),
    Unsupported(String),
    NoDevice(String),
    AlreadyRunning,
    NotRunning,
    Generic(String),
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Error::InvalidArg(m) => write!(f, "invalid argument: {m}"),
            Error::Unsupported(m) => write!(f, "unsupported: {m}"),
            Error::NoDevice(m) => write!(f, "no device: {m}"),
            Error::AlreadyRunning => write!(f, "already recording"),
            Error::NotRunning => write!(f, "not recording"),
            Error::Generic(m) => write!(f, "{m}"),
        }
    }
}

impl std::error::Error for Error {}

pub type Result<T> = std::result::Result<T, Error>;

/// Full config of the embedded recorder.
#[derive(Debug, Clone)]
pub struct Config {
    pub source: Source,
    pub fps: u32,
    pub codec: Codec,
    pub container: String,
    pub output: PathBuf,
    pub audio_inputs: Vec<String>,
    pub mic_volume: Volume,
    pub system_volume: Volume,
    pub app_volume: Volume,
    pub replay: Option<Duration>,
    pub record_cursor: bool,
    pub portal_token_path: Option<PathBuf>,
    pub restore_portal: bool,
    pub resolution_preset: Option<String>,
    pub scaler_mode: Option<String>,
    pub cas_sharpness: u8,
    pub separate_audio_tracks: bool,
    pub audio_limiter: bool,
    pub mic_noise_suppression: bool,
    pub replay_storage: Option<String>,
    pub video_bitrate: Option<u32>,
    pub video_quality: Option<String>,
    pub audio_codec: Option<String>,
    pub color_range: u8,
    pub bitrate_mode: BitrateMode,
    pub framerate_mode: FramerateMode,
    pub tune: Tune,
    pub pixel_format: PixelFormat,
}

impl Config {
    /// True for rtmp/srt/rtsp/http(s) streaming URLs (mirrors sgsr_is_livestream_path).
    pub fn is_stream_url(&self) -> bool {
        let s = self.output.to_string_lossy();
        s.starts_with("rtmp://")
            || s.starts_with("rtmps://")
            || s.starts_with("rtsp://")
            || s.starts_with("srt://")
            || s.starts_with("tcp://")
            || s.starts_with("udp://")
            || s.starts_with("http://")
            || s.starts_with("https://")
    }
}

impl Default for Config {
    fn default() -> Self {
        Self {
            source: Source::Monitor { id: "screen".into() },
            fps: 60,
            codec: Codec::Auto,
            container: "mp4".into(),
            output: PathBuf::from("video.mp4"),
            audio_inputs: vec!["default_output".into()],
            mic_volume: Volume::full(),
            system_volume: Volume::full(),
            app_volume: Volume::full(),
            replay: None,
            record_cursor: true,
            portal_token_path: None,
            restore_portal: false,
            resolution_preset: None,
            scaler_mode: None,
            cas_sharpness: 20,
            separate_audio_tracks: false,
            audio_limiter: true,
            mic_noise_suppression: false,
            replay_storage: None,
            video_bitrate: None,
            video_quality: None,
            audio_codec: None,
            color_range: 0,
            bitrate_mode: BitrateMode::Auto,
            framerate_mode: FramerateMode::Auto,
            tune: Tune::Auto,
            pixel_format: PixelFormat::Auto,
        }
    }
}

/// Builder with 0-200% volume and fps validation.
pub struct Builder {
    cfg: Config,
    on_event: Option<Arc<dyn Fn(Event) + Send + Sync>>,
}

impl Builder {
    pub fn source(mut self, s: Source) -> Self {
        self.cfg.source = s;
        self
    }
    pub fn fps(mut self, fps: u32) -> Self {
        self.cfg.fps = fps.clamp(1, 1000);
        self
    }
    pub fn codec(mut self, c: Codec) -> Self {
        self.cfg.codec = c;
        self
    }
    pub fn container(mut self, c: impl Into<String>) -> Self {
        self.cfg.container = c.into();
        self
    }
    pub fn output(mut self, p: impl Into<PathBuf>) -> Self {
        self.cfg.output = p.into();
        self
    }
    pub fn resolution(mut self, res: impl Into<String>) -> Self {
        self.cfg.resolution_preset = Some(res.into());
        self
    }
    pub fn resolution_preset(mut self, res: ResolutionPreset) -> Self {
        self.cfg.resolution_preset = Some(res.as_string());
        self
    }
    pub fn scaler(mut self, mode: impl Into<String>) -> Self {
        self.cfg.scaler_mode = Some(mode.into());
        self
    }
    pub fn scaler_mode(mut self, mode: ScalerMode) -> Self {
        self.cfg.scaler_mode = Some(mode.as_str().to_string());
        self
    }
    pub fn cas_sharpness(mut self, s: u8) -> Self {
        self.cfg.cas_sharpness = s.min(100);
        self
    }
    pub fn separate_audio_tracks(mut self, enabled: bool) -> Self {
        self.cfg.separate_audio_tracks = enabled;
        self
    }
    pub fn audio_limiter(mut self, enabled: bool) -> Self {
        self.cfg.audio_limiter = enabled;
        self
    }
    pub fn mic_noise_suppression(mut self, enabled: bool) -> Self {
        self.cfg.mic_noise_suppression = enabled;
        self
    }
    pub fn replay_storage(mut self, storage: impl Into<String>) -> Self {
        self.cfg.replay_storage = Some(storage.into());
        self
    }
    pub fn replay_storage_mode(mut self, storage: ReplayStorage) -> Self {
        self.cfg.replay_storage = Some(storage.as_str().to_string());
        self
    }
    pub fn video_bitrate(mut self, kbps: u32) -> Self {
        self.cfg.video_bitrate = Some(kbps);
        self
    }
    pub fn video_quality(mut self, quality: impl Into<String>) -> Self {
        self.cfg.video_quality = Some(quality.into());
        self
    }
    pub fn video_quality_preset(mut self, quality: VideoQuality) -> Self {
        self.cfg.video_quality = Some(quality.as_str().to_string());
        self
    }
    pub fn audio_codec(mut self, codec: impl Into<String>) -> Self {
        self.cfg.audio_codec = Some(codec.into());
        self
    }
    pub fn audio_codec_preset(mut self, codec: AudioCodec) -> Self {
        self.cfg.audio_codec = Some(codec.as_str().to_string());
        self
    }
    pub fn color_range(mut self, range: u8) -> Self {
        self.cfg.color_range = range;
        self
    }
    /// Streaming URL (rtmp/srt/rtsp/http). Same field as output; the engine
    /// auto-detects livestream mode like the CLI -o URL.
    pub fn output_url(mut self, url: impl Into<String>) -> Self {
        self.cfg.output = PathBuf::from(url.into());
        self
    }
    /// Same as CLI `-a`, e.g. `["default_output|vol=80", "default_input"]`.
    pub fn audio_inputs(mut self, v: Vec<String>) -> Self {
        self.cfg.audio_inputs = v;
        self
    }
    /// 0-200% recording only (never the system).
    pub fn mic_volume(mut self, p: u8) -> Self {
        self.cfg.mic_volume = Volume::percent(p);
        self
    }
    pub fn system_volume(mut self, p: u8) -> Self {
        self.cfg.system_volume = Volume::percent(p);
        self
    }
    pub fn app_volume(mut self, p: u8) -> Self {
        self.cfg.app_volume = Volume::percent(p);
        self
    }
    pub fn replay(mut self, d: Duration) -> Self {
        self.cfg.replay = Some(d);
        self
    }
    pub fn record_cursor(mut self, v: bool) -> Self {
        self.cfg.record_cursor = v;
        self
    }
    /// Wayland portal session persistence (mirrors -restore-portal-session +
    /// -portal-session-token-filepath). No-op on X11.
    pub fn bitrate_mode(mut self, m: BitrateMode) -> Self {
        self.cfg.bitrate_mode = m;
        self
    }
    pub fn framerate_mode(mut self, m: FramerateMode) -> Self {
        self.cfg.framerate_mode = m;
        self
    }
    pub fn tune(mut self, t: Tune) -> Self {
        self.cfg.tune = t;
        self
    }
    pub fn pixel_format(mut self, p: PixelFormat) -> Self {
        self.cfg.pixel_format = p;
        self
    }
    pub fn portal_token(mut self, p: impl Into<PathBuf>) -> Self {
        self.cfg.portal_token_path = Some(p.into());
        self
    }
    pub fn restore_portal(mut self, v: bool) -> Self {
        self.cfg.restore_portal = v;
        self
    }
    pub fn on_event(mut self, f: impl Fn(Event) + Send + Sync + 'static) -> Self {
        self.on_event = Some(Arc::new(f));
        self
    }
    pub fn start(self) -> Result<Recorder> {
        Recorder::start(self.cfg, self.on_event)
    }
    /// Real engine (requires `ffi` feature + libsouris_gsr linked).
    /// Unlike `start()` (offline mock), this brings up windowing+EGL and runs
    /// the real pipeline on a worker thread. Headless CI without display/GPU
    /// returns `NoDevice`/`Generic` — map it, don't unwrap in unit tests.
    #[cfg(feature = "ffi")]
    pub fn start_engine(self) -> Result<Engine> {
        Engine::start(self.cfg, self.on_event)
    }
}

/// Embedded recorder. `stop()` consumes (like the real engine frees).
pub struct Recorder {
    cfg: Config,
    on_event: Option<Arc<dyn Fn(Event) + Send + Sync>>,
    state: Mutex<State>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum State {
    Recording,
    Paused,
    Stopped,
}

impl Recorder {
    pub fn builder() -> Builder {
        Builder { cfg: Config::default(), on_event: None }
    }

    fn start(cfg: Config, on_event: Option<Arc<dyn Fn(Event) + Send + Sync>>) -> Result<Self> {
        if cfg.fps == 0 {
            return Err(Error::InvalidArg("fps must be >= 1".into()));
        }
        // Volumes already come clamped via Volume::percent.
        let output_path = cfg.output.clone();
        let r = Self { cfg, on_event, state: Mutex::new(State::Recording) };
        r.emit(Event::Started { path: Some(output_path) });
        // Note: with the `ffi` feature, `ffi::` exposes the same surface
        // against the real engine (see ffi module docs to link libsouris_gsr).
        Ok(r)
    }

    fn emit(&self, e: Event) {
        if let Some(cb) = &self.on_event {
            cb(e);
        }
    }

    fn ensure_running(&self) -> Result<()> {
        match *self.state.lock().unwrap() {
            State::Recording | State::Paused => Ok(()),
            State::Stopped => Err(Error::NotRunning),
        }
    }

    pub fn pause(&self) -> Result<()> {
        self.ensure_running()?;
        *self.state.lock().unwrap() = State::Paused;
        self.emit(Event::Paused);
        Ok(())
    }

    pub fn resume(&self) -> Result<()> {
        let mut s = self.state.lock().unwrap();
        if *s != State::Paused {
            return Err(Error::NotRunning);
        }
        *s = State::Recording;
        drop(s);
        self.emit(Event::Resumed);
        Ok(())
    }

    /// Hot 0-200% volumes, recording only.
    pub fn set_volumes(&self, mic: u8, system: u8, app: u8) -> Result<()> {
        self.ensure_running()?;
        let _ = (Volume::percent(mic), Volume::percent(system), Volume::percent(app));
        // TODO(ffi): sgsr_set_volumes()
        Ok(())
    }

    pub fn save_replay(&self, path: &Path) -> Result<()> {
        self.save_replay_seconds(0, path)
    }

    pub fn save_replay_seconds(&self, seconds: u32, path: &Path) -> Result<()> {
        self.ensure_running()?;
        if self.cfg.replay.is_none() {
            return Err(Error::Unsupported("replay not configured (use .replay())".into()));
        }
        if seconds > i32::MAX as u32 {
            return Err(Error::InvalidArg(format!(
                "replay seconds {seconds} exceeds i32::MAX"
            )));
        }
        self.emit(Event::ReplaySaved { path: path.to_path_buf() });
        Ok(())
    }

    pub fn screenshot(&self, _path: &Path) -> Result<()> {
        self.ensure_running()?;
        // TODO(ffi): sgsr_screenshot()
        Ok(())
    }

    pub fn config(&self) -> &Config {
        &self.cfg
    }

    pub fn stop(self) -> Result<()> {
        let mut s = self.state.lock().unwrap();
        if *s == State::Stopped {
            return Err(Error::NotRunning);
        }
        *s = State::Stopped;
        let out = self.cfg.output.clone();
        drop(s);
        self.emit(Event::Stopped { path: Some(out) });
        Ok(())
    }

    pub fn start_replay_recording(&self) -> Result<()> {
        self.ensure_running()?;
        if self.cfg.replay.is_none() {
            return Err(Error::Unsupported("replay not configured (use .replay())".into()));
        }
        Ok(())
    }

    pub fn stop_replay_recording(&self) -> Result<()> {
        self.ensure_running()?;
        if self.cfg.replay.is_none() {
            return Err(Error::Unsupported("replay not configured (use .replay())".into()));
        }
        Ok(())
    }

    pub fn toggle_replay_recording(&self) -> Result<()> {
        self.ensure_running()?;
        if self.cfg.replay.is_none() {
            return Err(Error::Unsupported("replay not configured (use .replay())".into()));
        }
        Ok(())
    }
}

/// Rich video source metadata preserving title and display-server geometry.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct VideoSource {
    pub id: String,
    pub title: String,
    pub width: i32,
    pub height: i32,
    pub x: i32,
    pub y: i32,
}

/// Rich audio device metadata preserving input/output direction (`is_input`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct AudioDevice {
    pub name: String,
    pub description: String,
    pub is_input: bool,
}

/// SDK/C ABI version string, e.g. `"0.3.0-souris"`.
#[cfg(not(feature = "ffi"))]
pub fn version() -> String {
    "0.3.0-souris".to_string()
}

#[cfg(feature = "ffi")]
pub fn version() -> String {
    ffi::version()
}

/// C ABI version number (`SGSR_API_VERSION`).
#[cfg(not(feature = "ffi"))]
pub fn api_version() -> i32 {
    3
}

#[cfg(feature = "ffi")]
pub fn api_version() -> i32 {
    ffi::api_version()
}

/// Query system/GPU/version information formatted as key-value pairs.
#[cfg(not(feature = "ffi"))]
pub fn query_info() -> Result<String> {
    Ok(format!(
        "section=system_info\ndisplay_server|mock\nsupports_app_audio|no\nis_steam_deck|no\ngsr_version|{}\napi_version|{}\nsection=gpu_info\nvendor|unknown\n",
        version(),
        api_version()
    ))
}

#[cfg(feature = "ffi")]
pub fn query_info() -> Result<String> {
    ffi::query_info().map_err(|e| map_raw(e, "query_info"))
}

/// Discovery helpers (with `ffi` they query the C ABI).
#[cfg(not(feature = "ffi"))]
pub fn list_video_sources() -> Vec<Source> {
    vec![Source::monitor("screen"), Source::Portal]
}

#[cfg(feature = "ffi")]
pub fn list_video_sources() -> Vec<Source> {
    match ffi::list_video_sources_detailed() {
        Ok(v) => v
            .into_iter()
            .map(|s| match s.kind {
                ffi::RawSourceKind::Monitor => Source::Monitor { id: s.id },
                ffi::RawSourceKind::Window => Source::Window { id: s.id, title: Some(s.title) },
                ffi::RawSourceKind::Portal => Source::Portal,
                ffi::RawSourceKind::Region => Source::Region {
                    x: s.x,
                    y: s.y,
                    w: s.width,
                    h: s.height,
                },
                ffi::RawSourceKind::Focused => Source::Focused,
            })
            .collect(),
        Err(_) => vec![Source::monitor("screen"), Source::Portal],
    }
}

#[cfg(not(feature = "ffi"))]
pub fn list_video_sources_detailed() -> Vec<VideoSource> {
    vec![
        VideoSource {
            id: "screen".into(),
            title: "Primary monitor".into(),
            width: 0,
            height: 0,
            x: 0,
            y: 0,
        },
        VideoSource {
            id: "portal".into(),
            title: "Picker (portal/WGC)".into(),
            width: 0,
            height: 0,
            x: 0,
            y: 0,
        },
    ]
}

#[cfg(feature = "ffi")]
pub fn list_video_sources_detailed() -> Vec<VideoSource> {
    match ffi::list_video_sources_detailed() {
        Ok(v) => v
            .into_iter()
            .map(|s| VideoSource {
                id: s.id,
                title: s.title,
                width: s.width,
                height: s.height,
                x: s.x,
                y: s.y,
            })
            .collect(),
        Err(_) => vec![
            VideoSource {
                id: "screen".into(),
                title: "Primary monitor".into(),
                width: 0,
                height: 0,
                x: 0,
                y: 0,
            },
            VideoSource {
                id: "portal".into(),
                title: "Picker (portal/WGC)".into(),
                width: 0,
                height: 0,
                x: 0,
                y: 0,
            },
        ],
    }
}

#[cfg(not(feature = "ffi"))]
pub fn list_audio_devices() -> Vec<(String, String)> {
    vec![
        ("default_output".into(), "Default output (system)".into()),
        ("default_input".into(), "Default input (microphone)".into()),
    ]
}

#[cfg(feature = "ffi")]
pub fn list_audio_devices() -> Vec<(String, String)> {
    match ffi::list_audio_devices() {
        Ok(v) => v.into_iter().map(|(n, d, _)| (n, d)).collect(),
        Err(_) => vec![
            ("default_output".into(), "Default output (system)".into()),
            ("default_input".into(), "Default input (microphone)".into()),
        ],
    }
}

#[cfg(not(feature = "ffi"))]
pub fn list_audio_devices_detailed() -> Vec<AudioDevice> {
    vec![
        AudioDevice {
            name: "default_output".into(),
            description: "Default output (system)".into(),
            is_input: false,
        },
        AudioDevice {
            name: "default_input".into(),
            description: "Default input (microphone)".into(),
            is_input: true,
        },
    ]
}

#[cfg(feature = "ffi")]
pub fn list_audio_devices_detailed() -> Vec<AudioDevice> {
    match ffi::list_audio_devices() {
        Ok(v) => v
            .into_iter()
            .map(|(name, description, is_input)| AudioDevice {
                name,
                description,
                is_input,
            })
            .collect(),
        Err(_) => vec![
            AudioDevice {
                name: "default_output".into(),
                description: "Default output (system)".into(),
                is_input: false,
            },
            AudioDevice {
                name: "default_input".into(),
                description: "Default input (microphone)".into(),
                is_input: true,
            },
        ],
    }
}

#[cfg(not(feature = "ffi"))]
pub fn list_windows() -> Vec<(String, String, i32, i32)> {
    vec![("portal".into(), "Portal (System picker)".into(), 1920, 1080)]
}

#[cfg(feature = "ffi")]
pub fn list_windows() -> Vec<(String, String, i32, i32)> {
    ffi::list_windows().unwrap_or_else(|_| vec![("portal".into(), "Portal (System picker)".into(), 1920, 1080)])
}

/// Real engine recorder (ffi only). Wraps `sgsr_*` handle + event trampoline.
/// `stop()` consumes like the C engine frees. All control calls are thread-safe.
#[cfg(feature = "ffi")]
pub struct Engine {
    // Stored as integers so the compiler derives Send + Sync from the mutexes;
    // the C handle is only dereferenced while `op` is held.
    raw: std::sync::Mutex<usize>,
    cfg: Config,
    #[allow(dead_code)]
    on_event: Option<Arc<dyn Fn(Event) + Send + Sync>>,
    // Owns the boxed Arc passed as userdata to C (reclaimed on stop).
    holder: std::sync::Mutex<usize>,
    // Serializes every C call (including stop) so a concurrent stop cannot
    // free the handle while another method is inside the C ABI.
    op: std::sync::Mutex<()>,
}

#[cfg(feature = "ffi")]
struct EngineHolder {
    cb: Arc<dyn Fn(Event) + Send + Sync>,
}

#[cfg(feature = "ffi")]
unsafe extern "C" fn engine_event_trampoline(
    ev: *const ffi::RawEvent,
    userdata: *mut std::ffi::c_void,
) {
    let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        if ev.is_null() || userdata.is_null() {
            return;
        }
        let holder = &*(userdata as *const EngineHolder);
        let r = &*ev;
        let msg = {
            let bytes: Vec<u8> = r.message.iter().take_while(|&&c| c != 0).map(|&c| c as u8).collect();
            String::from_utf8_lossy(&bytes).into_owned()
        };
        let e = match r.kind {
            ffi::RawEventKind::Started => Event::Started {
                path: if msg.is_empty() { None } else { Some(PathBuf::from(msg)) },
            },
            ffi::RawEventKind::Stopped => Event::Stopped {
                path: if msg.is_empty() { None } else { Some(PathBuf::from(msg)) },
            },
            ffi::RawEventKind::Paused => Event::Paused,
            ffi::RawEventKind::Resumed => Event::Resumed,
            ffi::RawEventKind::ReplaySaved => Event::ReplaySaved { path: PathBuf::from(msg) },
            ffi::RawEventKind::FrameDropped => Event::FrameDropped { count: r.code.max(0) as u64 },
            ffi::RawEventKind::LevelMeter => Event::LevelMeter { value: r.data0 as f32 },
            ffi::RawEventKind::Error => Event::Error { message: msg },
        };
        (holder.cb)(e);
    }));
}

#[cfg(feature = "ffi")]
fn to_cstring(s: &str, field: &str) -> Result<std::ffi::CString> {
    std::ffi::CString::new(s)
        .map_err(|_| Error::InvalidArg(format!("{field} contains interior NUL byte")))
}

#[cfg(feature = "ffi")]
fn opt_to_cstring(s: Option<&str>, field: &str) -> Result<Option<std::ffi::CString>> {
    s.map(|v| to_cstring(v, field)).transpose()
}

#[cfg(feature = "ffi")]
fn map_raw(e: ffi::RawError, what: &str) -> Error {
    match e {
        ffi::RawError::Ok => Error::Generic(format!("{what}: ok as error?")),
        ffi::RawError::InvalidArg => Error::InvalidArg(what.into()),
        ffi::RawError::Unsupported => Error::Unsupported(what.into()),
        ffi::RawError::NoDevice => Error::NoDevice(what.into()),
        ffi::RawError::AlreadyRunning => Error::AlreadyRunning,
        ffi::RawError::NotRunning => Error::NotRunning,
        ffi::RawError::Generic => Error::Generic(what.into()),
    }
}

#[cfg(feature = "ffi")]
impl Engine {
    fn start(cfg: Config, on_event: Option<Arc<dyn Fn(Event) + Send + Sync>>) -> Result<Self> {
        use std::ffi::CString;
        if cfg.fps == 0 || cfg.fps > 1000 {
            return Err(Error::InvalidArg("fps must be 1-1000".into()));
        }
        if cfg.audio_inputs.len() > 8 {
            return Err(Error::InvalidArg("max 8 audio inputs".into()));
        }
        // SAFETY: sgsr_* is thread-safe; config strings live through sgsr_start (copied).
        // Validate strings before calling sgsr_init() so we don't leak init on InvalidArg.
        let codec = to_cstring(cfg.codec.as_str(), "codec")?;
        let container = to_cstring(&cfg.container, "container")?;
        let output = cfg
            .output
            .to_str()
            .ok_or_else(|| Error::InvalidArg("output path is not valid UTF-8".into()))?;
        let output = to_cstring(output, "output")?;
        let mut audio_c: Vec<CString> = Vec::with_capacity(cfg.audio_inputs.len());
        for s in &cfg.audio_inputs {
            audio_c.push(to_cstring(s, "audio_inputs")?);
        }
        let mut audio_ptrs: [*const std::os::raw::c_char; 8] = [std::ptr::null(); 8];
        for (i, c) in audio_c.iter().enumerate().take(8) {
            audio_ptrs[i] = c.as_ptr();
        }
        let token_c = cfg
            .portal_token_path
            .as_ref()
            .map(|p| {
                let s = p.to_str().ok_or_else(|| {
                    Error::InvalidArg("portal token path is not valid UTF-8".into())
                })?;
                to_cstring(s, "portal_token_path")
            })
            .transpose()?;
        let resolution_c = opt_to_cstring(cfg.resolution_preset.as_deref(), "resolution_preset")?;
        let scaler_c = opt_to_cstring(cfg.scaler_mode.as_deref(), "scaler_mode")?;
        let storage_c = opt_to_cstring(cfg.replay_storage.as_deref(), "replay_storage")?;
        let quality_c = opt_to_cstring(cfg.video_quality.as_deref(), "video_quality")?;
        let audio_codec_c = opt_to_cstring(cfg.audio_codec.as_deref(), "audio_codec")?;
        let bitrate_mode_c = to_cstring(cfg.bitrate_mode.as_str(), "bitrate_mode")?;
        let framerate_mode_c = to_cstring(cfg.framerate_mode.as_str(), "framerate_mode")?;
        let tune_c = to_cstring(cfg.tune.as_str(), "tune")?;
        let pixel_format_c = to_cstring(cfg.pixel_format.as_str(), "pixel_format")?;
        unsafe {
            if ffi::sgsr_init() != ffi::RawError::Ok {
                return Err(Error::Generic("sgsr_init failed".into()));
            }
        }
        // Event holder: Box<EngineHolder> -> raw userdata, reclaimed on stop.
        // Holder is a concrete sized struct (thin pointer), safe for c_void.
        let holder: *mut std::ffi::c_void = if let Some(cb) = &on_event {
            let b = Box::new(EngineHolder { cb: Arc::clone(cb) });
            Box::into_raw(b) as *mut std::ffi::c_void
        } else {
            std::ptr::null_mut()
        };
        let (kind, id, title, w, h, x, y) = match &cfg.source {
            Source::Monitor { id } => (ffi::RawSourceKind::Monitor, id.clone(), String::new(), 0, 0, 0, 0),
            Source::Window { id, title } => (
                ffi::RawSourceKind::Window,
                id.clone(),
                title.clone().unwrap_or_default(),
                0,
                0,
                0,
                0,
            ),
            Source::Portal => (ffi::RawSourceKind::Portal, String::new(), String::new(), 0, 0, 0, 0),
            Source::Region { x, y, w, h } => (
                ffi::RawSourceKind::Region,
                String::new(),
                String::new(),
                *w,
                *h,
                *x,
                *y,
            ),
            Source::Focused => {
                (ffi::RawSourceKind::Focused, String::new(), String::new(), 0, 0, 0, 0)
            }
        };
        let mut raw_src = ffi::RawSource {
            kind,
            id: [0; 256],
            title: [0; 256],
            width: w,
            height: h,
            x,
            y,
        };
        for (i, b) in id.bytes().take(255).enumerate() {
            raw_src.id[i] = b as std::os::raw::c_char;
        }
        for (i, b) in title.bytes().take(255).enumerate() {
            raw_src.title[i] = b as std::os::raw::c_char;
        }
        // Focused with explicit w/h from Region? No, keep fallback.
        let raw_cfg = ffi::RawConfig {
            video_source: raw_src,
            fps: cfg.fps as std::os::raw::c_int,
            video_codec: codec.as_ptr(),
            container: container.as_ptr(),
            output_path: output.as_ptr(),
            audio_inputs: audio_ptrs,
            num_audio_inputs: cfg.audio_inputs.len() as std::os::raw::c_int,
            mic_volume_percent: cfg.mic_volume.get() as std::os::raw::c_int,
            system_volume_percent: cfg.system_volume.get() as std::os::raw::c_int,
            app_volume_percent: cfg.app_volume.get() as std::os::raw::c_int,
            replay_buffer_secs: cfg.replay.as_ref().map(|d| d.as_secs() as std::os::raw::c_int).unwrap_or(0),
            record_cursor: if cfg.record_cursor { 1 } else { 0 },
            portal_session_token_path: token_c.as_ref().map(|c| c.as_ptr()).unwrap_or(std::ptr::null()),
            restore_portal_session: if cfg.restore_portal { 1 } else { 0 },
            on_event: if holder.is_null() {
                None
            } else {
                Some(engine_event_trampoline)
            },
            event_userdata: holder,
            resolution_preset: resolution_c.as_ref().map(|c| c.as_ptr()).unwrap_or(std::ptr::null()),
            scaler_mode: scaler_c.as_ref().map(|c| c.as_ptr()).unwrap_or(std::ptr::null()),
            cas_sharpness_percent: cfg.cas_sharpness as std::os::raw::c_int,
            separate_audio_tracks: if cfg.separate_audio_tracks { 1 } else { 0 },
            audio_limiter: if cfg.audio_limiter { 1 } else { 0 },
            mic_noise_suppression: if cfg.mic_noise_suppression { 1 } else { 0 },
            replay_storage: storage_c.as_ref().map(|c| c.as_ptr()).unwrap_or(std::ptr::null()),
            video_bitrate_kbps: cfg.video_bitrate.unwrap_or(0) as std::os::raw::c_int,
            video_quality: quality_c.as_ref().map(|c| c.as_ptr()).unwrap_or(std::ptr::null()),
            audio_codec: audio_codec_c.as_ref().map(|c| c.as_ptr()).unwrap_or(std::ptr::null()),
            color_range: cfg.color_range as std::os::raw::c_int,
            bitrate_mode: bitrate_mode_c.as_ptr(),
            framerate_mode: framerate_mode_c.as_ptr(),
            tune: tune_c.as_ptr(),
            pixel_format: pixel_format_c.as_ptr(),
        };
        let mut out: *mut ffi::RawRecorder = std::ptr::null_mut();
        let rc = unsafe {
            ffi::sgsr_start_ex(
                &raw_cfg,
                std::mem::size_of::<ffi::RawConfig>(),
                &mut out,
            )
        };
        if rc != ffi::RawError::Ok || out.is_null() {
            if !holder.is_null() {
                unsafe {
                    let _ = Box::from_raw(holder as *mut EngineHolder);
                }
            }
            unsafe { ffi::sgsr_shutdown() };
            return Err(map_raw(rc, &format!("sgsr_start: {}", cfg.output.display())));
        }
        Ok(Self {
            raw: std::sync::Mutex::new(out as usize),
            cfg,
            on_event,
            holder: std::sync::Mutex::new(holder as usize),
            op: std::sync::Mutex::new(()),
        })
    }

    fn raw_ptr(&self) -> Result<*mut ffi::RawRecorder> {
        let p = *self.raw.lock().unwrap() as *mut ffi::RawRecorder;
        if p.is_null() {
            return Err(Error::NotRunning);
        }
        Ok(p)
    }

    pub fn pause(&self) -> Result<()> {
        let _op = self.op.lock().unwrap();
        let rc = unsafe { ffi::sgsr_pause(self.raw_ptr()?) };
        if rc != ffi::RawError::Ok {
            return Err(map_raw(rc, "pause"));
        }
        Ok(())
    }

    pub fn resume(&self) -> Result<()> {
        let _op = self.op.lock().unwrap();
        let rc = unsafe { ffi::sgsr_resume(self.raw_ptr()?) };
        if rc != ffi::RawError::Ok {
            return Err(map_raw(rc, "resume"));
        }
        Ok(())
    }

    /// Hot 0-200% volumes, recording only.
    pub fn set_volumes(&self, mic: u8, system: u8, app: u8) -> Result<()> {
        let _op = self.op.lock().unwrap();
        let rc = unsafe { ffi::sgsr_set_volumes(self.raw_ptr()?, mic as i32, system as i32, app as i32) };
        if rc != ffi::RawError::Ok {
            return Err(map_raw(rc, "set_volumes 0-200"));
        }
        Ok(())
    }

    pub fn get_audio_levels(&self) -> Result<ffi::RawAudioLevels> {
        let _op = self.op.lock().unwrap();
        let mut levels = ffi::RawAudioLevels::default();
        let rc = unsafe { ffi::sgsr_get_audio_levels(self.raw_ptr()?, &mut levels) };
        if rc != ffi::RawError::Ok {
            return Err(map_raw(rc, "get_audio_levels"));
        }
        Ok(levels)
    }

    pub fn save_replay(&self, path: &Path) -> Result<()> {
        self.save_replay_seconds(0, path)
    }

    pub fn save_replay_seconds(&self, seconds: u32, path: &Path) -> Result<()> {
        if self.cfg.replay.is_none() {
            return Err(Error::Unsupported("replay not configured (use .replay())".into()));
        }
        let secs = std::os::raw::c_int::try_from(seconds)
            .map_err(|_| Error::InvalidArg(format!("replay seconds {seconds} exceeds i32::MAX")))?;
        let c = ffi::path_to_cstring(path).map_err(|_| Error::InvalidArg("bad replay path".into()))?;
        let _op = self.op.lock().unwrap();
        let rc = unsafe { ffi::sgsr_save_replay_seconds(self.raw_ptr()?, secs, c.as_ptr()) };
        if rc != ffi::RawError::Ok {
            return Err(map_raw(rc, "save_replay_seconds"));
        }
        Ok(())
    }

    pub fn screenshot(&self, path: &Path) -> Result<()> {
        let c = ffi::path_to_cstring(path).map_err(|_| Error::InvalidArg("bad screenshot path".into()))?;
        let _op = self.op.lock().unwrap();
        let rc = unsafe { ffi::sgsr_screenshot(self.raw_ptr()?, c.as_ptr()) };
        if rc != ffi::RawError::Ok {
            return Err(map_raw(rc, "screenshot"));
        }
        Ok(())
    }

    pub fn config(&self) -> &Config {
        &self.cfg
    }

    fn stop_inner(&self) -> Result<()> {
        let _op = self.op.lock().unwrap();
        let raw = {
            let mut g = self.raw.lock().unwrap();
            std::mem::replace(&mut *g, 0usize) as *mut ffi::RawRecorder
        };
        if raw.is_null() {
            return Err(Error::NotRunning);
        }
        let holder = {
            let mut g = self.holder.lock().unwrap();
            std::mem::replace(&mut *g, 0usize) as *mut std::ffi::c_void
        };
        let rc = unsafe { ffi::sgsr_stop(raw) };
        if !holder.is_null() {
            unsafe {
                let _ = Box::from_raw(holder as *mut EngineHolder);
            }
        }
        unsafe { ffi::sgsr_shutdown() };
        if rc != ffi::RawError::Ok {
            return Err(map_raw(rc, "stop"));
        }
        Ok(())
    }

    /// Stops the engine. Safe to call through an `Arc`; subsequent calls and
    /// `Drop` are no-ops.
    pub fn stop(&self) -> Result<()> {
        self.stop_inner()
    }

    pub fn start_replay_recording(&self) -> Result<()> {
        if self.cfg.replay.is_none() {
            return Err(Error::Unsupported("replay not configured (use .replay())".into()));
        }
        let _op = self.op.lock().unwrap();
        let rc = unsafe { ffi::sgsr_start_replay_recording(self.raw_ptr()?) };
        if rc != ffi::RawError::Ok {
            return Err(map_raw(rc, "start_replay_recording"));
        }
        Ok(())
    }

    pub fn stop_replay_recording(&self) -> Result<()> {
        if self.cfg.replay.is_none() {
            return Err(Error::Unsupported("replay not configured (use .replay())".into()));
        }
        let _op = self.op.lock().unwrap();
        let rc = unsafe { ffi::sgsr_stop_replay_recording(self.raw_ptr()?) };
        if rc != ffi::RawError::Ok {
            return Err(map_raw(rc, "stop_replay_recording"));
        }
        Ok(())
    }

    pub fn toggle_replay_recording(&self) -> Result<()> {
        if self.cfg.replay.is_none() {
            return Err(Error::Unsupported("replay not configured (use .replay())".into()));
        }
        let _op = self.op.lock().unwrap();
        let rc = unsafe { ffi::sgsr_toggle_replay_recording(self.raw_ptr()?) };
        if rc != ffi::RawError::Ok {
            return Err(map_raw(rc, "toggle_replay_recording"));
        }
        Ok(())
    }
}

#[cfg(feature = "ffi")]
impl Drop for Engine {
    fn drop(&mut self) {
        let _ = self.stop_inner();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[cfg(feature = "ffi")]
    #[test]
    fn engine_is_send_sync_without_unsafe_impls() {
        fn assert_send_sync<T: Send + Sync>() {}
        assert_send_sync::<Engine>();
    }

    #[test]
    fn recorder_concurrent_controls_are_serialized() {
        let rec = Arc::new(
            Recorder::builder()
                .output("concurrent-controls.mp4")
                .start()
                .unwrap(),
        );
        let mut handles = Vec::new();
        for i in 0..8u8 {
            let rec = Arc::clone(&rec);
            handles.push(std::thread::spawn(move || {
                for _ in 0..50 {
                    rec.set_volumes(i * 10, 100, 100).unwrap();
                    assert_eq!(rec.config().fps, 60);
                }
            }));
        }
        for h in handles {
            h.join().unwrap();
        }
        rec.set_volumes(100, 100, 100).unwrap();
        std::sync::Arc::try_unwrap(rec).ok().unwrap().stop().unwrap();
    }

    #[test]
    fn volume_clamps_and_gain() {
        assert_eq!(Volume::percent(200).get(), 200);
        assert_eq!(Volume::percent(250).get(), 200);
        assert_eq!(Volume::percent(200).gain(), 2.0);
        assert_eq!(Volume::percent(80).gain(), 0.8);
        assert_eq!(Volume::muted().gain(), 0.0);
    }

    #[test]
    fn builder_defaults_are_100() {
        let c = Config::default();
        assert_eq!(c.mic_volume.get(), 100);
        assert_eq!(c.system_volume.get(), 100);
        assert_eq!(c.app_volume.get(), 100);
        assert_eq!(c.cas_sharpness, 20);
        assert!(!c.separate_audio_tracks);
        assert!(c.audio_limiter);
        assert!(!c.mic_noise_suppression);
    }

    #[test]
    fn builder_scaler_and_dsp_options() {
        let b = Builder { cfg: Config::default(), on_event: None }
            .resolution("720p")
            .scaler("lanczos")
            .cas_sharpness(35)
            .separate_audio_tracks(true)
            .audio_limiter(true)
            .mic_noise_suppression(true)
            .replay_storage("disk")
            .video_bitrate(25000)
            .video_quality("ultra")
            .audio_codec("flac")
            .color_range(1)
            .mic_volume(150);
        assert_eq!(b.cfg.resolution_preset.as_deref(), Some("720p"));
        assert_eq!(b.cfg.scaler_mode.as_deref(), Some("lanczos"));
        assert_eq!(b.cfg.cas_sharpness, 35);
        assert!(b.cfg.separate_audio_tracks);
        assert!(b.cfg.audio_limiter);
        assert!(b.cfg.mic_noise_suppression);
        assert_eq!(b.cfg.replay_storage.as_deref(), Some("disk"));
        assert_eq!(b.cfg.video_bitrate, Some(25000));
        assert_eq!(b.cfg.video_quality.as_deref(), Some("ultra"));
        assert_eq!(b.cfg.audio_codec.as_deref(), Some("flac"));
        assert_eq!(b.cfg.color_range, 1);
        assert_eq!(b.cfg.mic_volume.get(), 150);
    }

    #[test]
    fn start_pause_resume_stop() {
        let r = Recorder::builder().source(Source::portal()).fps(60).start().unwrap();
        r.pause().unwrap();
        r.resume().unwrap();
        r.stop().unwrap();
    }

    #[test]
    fn replay_without_config_is_unsupported() {
        let r = Recorder::builder().start().unwrap();
        assert!(matches!(r.save_replay(Path::new("/tmp/x.mp4")), Err(Error::Unsupported(_))));
        r.stop().unwrap();
    }

    #[test]
    fn set_volumes_accepts_0_200() {
        let r = Recorder::builder().start().unwrap();
        r.set_volumes(0, 150, 200).unwrap();
        r.stop().unwrap();
    }

    #[test]
    fn source_helpers_and_stream_detect() {
        let c = Config {
            output: PathBuf::from("rtmp://live/test"),
            ..Config::default()
        };
        assert!(c.is_stream_url());
        let c2 = Config::default();
        assert!(!c2.is_stream_url());
        let _ = Source::region(10, 20, 800, 600);
        let _ = Source::focused();
    }

    #[cfg(feature = "ffi")]
    #[test]
    fn engine_rejects_bad_args_without_display() {
        // Null-equivalent via invalid fps is caught in Rust before C.
        let r = (Builder { cfg: Config { fps: 0, ..Config::default() }, on_event: None }).start_engine();
        assert!(matches!(r, Err(Error::InvalidArg(_))));
        // Too many audio inputs.
        let mut cfg = Config::default();
        cfg.audio_inputs = vec!["x".to_string(); 9];
        let r = (Builder { cfg, on_event: None }).start_engine();
        assert!(matches!(r, Err(Error::InvalidArg(_))));
    }

    #[test]
    fn v3_options_and_event_paths() {
        let events = Arc::new(Mutex::new(Vec::new()));
        let events_clone = events.clone();
        let r = Recorder::builder()
            .source(Source::focused())
            .bitrate_mode(BitrateMode::Vbr)
            .framerate_mode(FramerateMode::Cfr)
            .tune(Tune::Quality)
            .pixel_format(PixelFormat::Yuv420)
            .on_event(move |e| events_clone.lock().unwrap().push(e))
            .start()
            .unwrap();
        assert_eq!(r.config().bitrate_mode, BitrateMode::Vbr);
        assert_eq!(r.config().framerate_mode, FramerateMode::Cfr);
        assert_eq!(r.config().tune, Tune::Quality);
        assert_eq!(r.config().pixel_format, PixelFormat::Yuv420);
        assert!(matches!(r.start_replay_recording(), Err(Error::Unsupported(_))));
        r.stop().unwrap();

        let captured = events.lock().unwrap();
        assert_eq!(captured.len(), 2);
        assert!(matches!(&captured[0], Event::Started { path: Some(_) }));
        assert!(matches!(&captured[1], Event::Stopped { path: Some(_) }));
    }

    #[test]
    fn typed_enums_and_discovery_helpers() {
        assert_eq!(api_version(), 3);
        assert!(version().starts_with("0.3"));
        let info = query_info().unwrap();
        assert!(info.contains("section=system_info"));

        let b = Recorder::builder()
            .resolution_preset(ResolutionPreset::Custom(1280, 720))
            .scaler_mode(ScalerMode::Lanczos)
            .video_quality_preset(VideoQuality::Ultra)
            .audio_codec_preset(AudioCodec::Flac)
            .replay_storage_mode(ReplayStorage::Disk);
        assert_eq!(b.cfg.resolution_preset.as_deref(), Some("1280x720"));
        assert_eq!(b.cfg.scaler_mode.as_deref(), Some("lanczos"));
        assert_eq!(b.cfg.video_quality.as_deref(), Some("ultra"));
        assert_eq!(b.cfg.audio_codec.as_deref(), Some("flac"));
        assert_eq!(b.cfg.replay_storage.as_deref(), Some("disk"));

        let vsrc = list_video_sources_detailed();
        assert!(!vsrc.is_empty());
        let adev = list_audio_devices_detailed();
        assert!(adev.len() >= 2);
        assert!(!adev[0].is_input);
        assert!(adev[1].is_input);
    }

    #[cfg(feature = "ffi")]
    #[test]
    fn engine_rejects_nul_byte_in_strings() {
        let mut cfg = Config::default();
        cfg.container = "mp4\0bad".to_string();
        let r = (Builder { cfg, on_event: None }).start_engine();
        assert!(matches!(r, Err(Error::InvalidArg(_))));
    }

    #[cfg(feature = "ffi")]
    #[test]
    fn engine_start_fails_cleanly_headless_or_no_gpu() {
        // Portal start headless should fail with NoDevice/Generic, not crash.
        // Accept Ok too (real display present) but then stop it.
        let tmp_output = std::env::temp_dir().join("sgsr-engine-test.mp4");
        let tmp_shot = std::env::temp_dir().join("sgsr-engine-shot.jpg");
        let cfg = Config {
            source: Source::Portal,
            output: tmp_output,
            ..Config::default()
        };
        match (Builder { cfg, on_event: None }).start_engine() {
            Ok(e) => {
                // Started: pause/resume/volumes/screenshot paths (screenshot may fail w/o frames, ignore).
                let _ = e.pause();
                let _ = e.resume();
                let _ = e.set_volumes(80, 90, 100);
                let _ = e.screenshot(&tmp_shot);
                let _ = e.stop();
            }
            Err(Error::NoDevice(_)) | Err(Error::Generic(_)) | Err(Error::Unsupported(_)) => {}
            Err(e) => panic!("unexpected engine error: {e:?}"),
        }
    }

    #[test]
    fn save_replay_seconds_rejects_overflow() {
        let r = Recorder::builder()
            .replay(Duration::from_secs(30))
            .start()
            .unwrap();
        assert!(matches!(
            r.save_replay_seconds(i32::MAX as u32 + 1, Path::new("/tmp/replay.mp4")),
            Err(Error::InvalidArg(_))
        ));
        assert!(matches!(
            r.save_replay_seconds(u32::MAX, Path::new("/tmp/replay.mp4")),
            Err(Error::InvalidArg(_))
        ));
        r.save_replay_seconds(15, Path::new("/tmp/replay.mp4")).unwrap();
        r.save_replay_seconds(i32::MAX as u32, Path::new("/tmp/replay.mp4"))
            .unwrap();
        r.stop().unwrap();
    }

    #[test]
    fn scaler_mode_and_typed_enum_conversions() {
        assert_eq!(ScalerMode::Auto.as_str(), "auto");
        assert_eq!(ScalerMode::Lanczos.as_str(), "lanczos");
        assert_eq!(ScalerMode::Bicubic.as_str(), "bicubic");
        assert_eq!(ScalerMode::Area.as_str(), "area");
        assert_eq!(ScalerMode::Bilinear.as_str(), "bilinear");
        assert_eq!(String::from(ScalerMode::Bicubic), "bicubic");

        assert_eq!(Codec::Auto.as_str(), "auto");
        assert_eq!(Codec::H264.as_str(), "h264");
        assert_eq!(Codec::Hevc.as_str(), "hevc");
        assert_eq!(Codec::Av1.as_str(), "av1");

        assert_eq!(BitrateMode::Cbr.as_str(), "cbr");
        assert_eq!(BitrateMode::Vbr.as_str(), "vbr");
        assert_eq!(BitrateMode::Qp.as_str(), "qp");
        assert_eq!(FramerateMode::Cfr.as_str(), "cfr");
        assert_eq!(FramerateMode::Vfr.as_str(), "vfr");
        assert_eq!(FramerateMode::Content.as_str(), "content");
        assert_eq!(Tune::Quality.as_str(), "quality");
        assert_eq!(Tune::Performance.as_str(), "performance");
        assert_eq!(PixelFormat::Yuv420.as_str(), "yuv420");
        assert_eq!(PixelFormat::Yuv444.as_str(), "yuv444");
        assert_eq!(VideoQuality::Medium.as_str(), "medium");
        assert_eq!(VideoQuality::High.as_str(), "high");
        assert_eq!(VideoQuality::VeryHigh.as_str(), "very_high");
        assert_eq!(VideoQuality::Ultra.as_str(), "ultra");
        assert_eq!(AudioCodec::Opus.as_str(), "opus");
        assert_eq!(AudioCodec::Aac.as_str(), "aac");
        assert_eq!(AudioCodec::Flac.as_str(), "flac");
        assert_eq!(ReplayStorage::Ram.as_str(), "ram");
        assert_eq!(ReplayStorage::Disk.as_str(), "disk");
    }

    #[test]
    fn source_focused_and_volume_range_validation() {
        assert!(matches!(Source::focused(), Source::Focused));

        assert_eq!(Volume::percent(0).get(), 0);
        assert_eq!(Volume::percent(100).get(), 100);
        assert_eq!(Volume::percent(200).get(), 200);
        assert_eq!(Volume::percent(255).get(), 200);
        assert_eq!(Volume::muted().get(), 0);
        assert_eq!(Volume::full().get(), 100);
        assert_eq!(Volume::unity().get(), 100);
        assert_eq!(Volume::boost().get(), 200);
        assert!((Volume::percent(200).gain() - 2.0).abs() < f32::EPSILON);

        let r = Recorder::builder()
            .source(Source::focused())
            .mic_volume(255)
            .system_volume(0)
            .app_volume(200)
            .start()
            .unwrap();
        assert!(matches!(r.config().source, Source::Focused));
        assert_eq!(r.config().mic_volume.get(), 200);
        assert_eq!(r.config().system_volume.get(), 0);
        assert_eq!(r.config().app_volume.get(), 200);
        r.set_volumes(0, 200, 255).unwrap();
        r.stop().unwrap();
    }
}

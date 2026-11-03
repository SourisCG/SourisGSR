use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct WindowItem {
    pub id: String,
    pub title: String,
    pub width: i32,
    pub height: i32,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct MonitorItem {
    pub id: String,
    pub title: String,
    pub kind: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct AudioDeviceItem {
    pub name: String,
    pub description: String,
}

#[derive(Debug, Clone, Copy, Serialize, Deserialize, Default)]
#[serde(rename_all = "camelCase")]
pub struct ChannelVuLevels {
    pub peak_l: f32,
    pub peak_r: f32,
    pub rms_l: f32,
    pub rms_r: f32,
    pub peak_hold_l: f32,
    pub peak_hold_r: f32,
    pub clip_l: bool,
    pub clip_r: bool,
}

#[derive(Debug, Clone, Copy, Serialize, Deserialize, Default)]
#[serde(rename_all = "camelCase")]
pub struct AudioLevels {
    pub mic: ChannelVuLevels,
    pub system: ChannelVuLevels,
    pub app: ChannelVuLevels,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct StartRecordingOptions {
    pub source_type: String, // "monitor", "window", "portal"
    pub source_id: Option<String>,
    pub output_path: String,
    pub fps: Option<u32>,
    pub resolution: Option<String>, // "720p", "900p", "1080p", "1440p", "native", "WxH"
    pub scaler: Option<String>,     // "auto", "lanczos", "bicubic", "area", "bilinear"
    pub cas_sharpness: Option<u8>,  // 0..100
    pub mic_volume: Option<u8>,     // 0..200
    pub system_volume: Option<u8>,  // 0..200
    pub app_volume: Option<u8>,     // 0..200
    pub separate_audio_tracks: Option<bool>,
    pub audio_limiter: Option<bool>,
    pub mic_noise_suppression: Option<bool>,
    pub record_cursor: Option<bool>,
    pub replay_seconds: Option<u32>, // 0 for standard recording, >0 for replay buffer
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SetVolumesOptions {
    pub mic: u8,
    pub system: u8,
    pub app: u8,
}


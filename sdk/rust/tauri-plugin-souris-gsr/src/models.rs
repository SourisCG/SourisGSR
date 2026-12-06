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
    pub width: i32,
    pub height: i32,
    pub x: i32,
    pub y: i32,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct AudioDeviceItem {
    pub name: String,
    pub description: String,
    pub is_input: bool,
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
    pub source_type: String, // "monitor", "window", "portal", "region", "focused"
    pub source_id: Option<String>,
    pub region_x: Option<i32>,
    pub region_y: Option<i32>,
    pub region_width: Option<i32>,
    pub region_height: Option<i32>,
    pub output_path: String,
    pub fps: Option<u32>,
    pub codec: Option<String>,      // "auto", "h264", "hevc", "av1"
    pub container: Option<String>,  // "mp4", "mkv", "mov"
    pub audio_inputs: Option<Vec<String>>,
    pub resolution: Option<String>, // "720p", "900p", "1080p", "1440p", "native", "WxH"
    pub scaler: Option<String>,     // "auto", "lanczos", "bicubic", "area", "bilinear"
    pub cas_sharpness: Option<u8>,  // 0..100
    pub mic_volume: Option<u8>,     // 0..200
    pub system_volume: Option<u8>,  // 0..200
    pub app_volume: Option<u8>,     // 0..200
    pub separate_audio_tracks: Option<bool>,
    pub audio_limiter: Option<bool>,
    pub mic_noise_suppression: Option<bool>,
    pub replay_storage: Option<String>, // "ram", "disk"
    pub video_bitrate: Option<u32>,
    pub video_quality: Option<String>,  // "medium", "high", "very_high", "ultra"
    pub audio_codec: Option<String>,    // "opus", "aac", "flac"
    pub color_range: Option<u8>,        // 0 limited, 1 full
    pub bitrate_mode: Option<String>,   // "auto", "cbr", "vbr", "qp"
    pub framerate_mode: Option<String>, // "auto", "cfr", "vfr", "content"
    pub tune: Option<String>,           // "auto", "quality", "performance"
    pub pixel_format: Option<String>,   // "auto", "yuv420", "yuv444"
    pub portal_token_path: Option<String>,
    pub restore_portal: Option<bool>,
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


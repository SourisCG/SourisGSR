//! Discovery example: video sources, windows + audio devices via C ABI (ffi).
use souris_gsr_sdk::{list_audio_devices, list_video_sources, list_windows};

fn main() {
    println!("video sources:");
    for s in list_video_sources() {
        println!("  {s:?}");
    }
    println!("windows:");
    for (id, title, w, h) in list_windows() {
        println!("  [{id}] \"{title}\" ({w}x{h})");
    }
    println!("audio devices:");
    for (name, desc) in list_audio_devices() {
        println!("  {name} | {desc}");
    }
}

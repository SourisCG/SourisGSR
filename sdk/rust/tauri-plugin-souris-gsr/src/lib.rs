pub mod commands;
pub mod models;

use tauri::{
    plugin::{Builder, TauriPlugin},
    Manager, Runtime,
};

pub use commands::PluginState;
pub use models::*;

pub fn init<R: Runtime>() -> TauriPlugin<R> {
    Builder::new("souris-gsr")
        .invoke_handler(tauri::generate_handler![
            commands::list_windows,
            commands::list_monitors,
            commands::list_audio_devices,
            commands::start_recording,
            commands::stop_recording,
            commands::pause_recording,
            commands::resume_recording,
            commands::save_replay,
            commands::start_replay_recording,
            commands::stop_replay_recording,
            commands::toggle_replay_recording,
            commands::take_screenshot,
            commands::set_volumes,
            commands::get_audio_levels,
            commands::is_recording,
            commands::query_info,
        ])
        .setup(|app, _api| {
            app.manage(PluginState::default());
            log::info!("Plugin SourisGSR initialized on app: {}", app.package_info().name);
            Ok(())
        })
        .build()
}

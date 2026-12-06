import { invoke } from '@tauri-apps/api/core';
import { listen, UnlistenFn } from '@tauri-apps/api/event';

export interface WindowItem {
  id: string;
  title: string;
  width: number;
  height: number;
}

export interface MonitorItem {
  id: string;
  title: string;
  kind: 'monitor' | 'window' | 'portal' | 'region' | 'focused';
  width: number;
  height: number;
  x: number;
  y: number;
}

export interface AudioDeviceItem {
  name: string;
  description: string;
  isInput: boolean;
}

export interface ChannelVuLevels {
  peakL: number;
  peakR: number;
  rmsL: number;
  rmsR: number;
  peakHoldL: number;
  peakHoldR: number;
  clipL: boolean;
  clipR: boolean;
}

export interface AudioLevels {
  mic: ChannelVuLevels;
  system: ChannelVuLevels;
  app: ChannelVuLevels;
}

export interface StartRecordingOptions {
  sourceType: 'monitor' | 'window' | 'portal' | 'region' | 'focused';
  sourceId?: string;
  regionX?: number;
  regionY?: number;
  regionWidth?: number;
  regionHeight?: number;
  outputPath: string;
  fps?: number;
  codec?: 'auto' | 'h264' | 'hevc' | 'av1';
  container?: 'mp4' | 'mkv' | 'mov' | string;
  audioInputs?: string[];
  resolution?: '720p' | '900p' | '1080p' | '1440p' | 'native' | string;
  scaler?: 'auto' | 'lanczos' | 'bicubic' | 'area' | 'bilinear';
  casSharpness?: number; // 0..100
  micVolume?: number;    // 0..200
  systemVolume?: number; // 0..200
  appVolume?: number;    // 0..200
  separateAudioTracks?: boolean;
  audioLimiter?: boolean;
  micNoiseSuppression?: boolean;
  replayStorage?: 'ram' | 'disk';
  videoBitrate?: number;
  videoQuality?: 'medium' | 'high' | 'very_high' | 'ultra';
  audioCodec?: 'opus' | 'aac' | 'flac';
  colorRange?: number;
  bitrateMode?: 'auto' | 'cbr' | 'vbr' | 'qp';
  framerateMode?: 'auto' | 'cfr' | 'vfr' | 'content';
  tune?: 'auto' | 'quality' | 'performance';
  pixelFormat?: 'auto' | 'yuv420' | 'yuv444';
  portalTokenPath?: string;
  restorePortal?: boolean;
  recordCursor?: boolean;
  replaySeconds?: number;
}

export async function listWindows(): Promise<WindowItem[]> {
  return await invoke('plugin:souris-gsr|list_windows');
}

export async function listMonitors(): Promise<MonitorItem[]> {
  return await invoke('plugin:souris-gsr|list_monitors');
}

export async function listAudioDevices(): Promise<AudioDeviceItem[]> {
  return await invoke('plugin:souris-gsr|list_audio_devices');
}

export async function startRecording(opts: StartRecordingOptions): Promise<void> {
  return await invoke('plugin:souris-gsr|start_recording', { opts });
}

export async function stopRecording(): Promise<void> {
  return await invoke('plugin:souris-gsr|stop_recording');
}

export async function pauseRecording(): Promise<void> {
  return await invoke('plugin:souris-gsr|pause_recording');
}

export async function resumeRecording(): Promise<void> {
  return await invoke('plugin:souris-gsr|resume_recording');
}

export async function startReplayRecording(): Promise<void> {
  return await invoke('plugin:souris-gsr|start_replay_recording');
}

export async function stopReplayRecording(): Promise<void> {
  return await invoke('plugin:souris-gsr|stop_replay_recording');
}

export async function toggleReplayRecording(): Promise<void> {
  return await invoke('plugin:souris-gsr|toggle_replay_recording');
}

export async function queryInfo(): Promise<string> {
  return await invoke('plugin:souris-gsr|query_info');
}

export async function saveReplay(savePath?: string): Promise<string> {
  return await invoke('plugin:souris-gsr|save_replay', { savePath });
}

export async function takeScreenshot(path?: string): Promise<string> {
  return await invoke('plugin:souris-gsr|take_screenshot', { path });
}

export async function setVolumes(mic: number, system: number, app: number): Promise<void> {
  return await invoke('plugin:souris-gsr|set_volumes', { opts: { mic, system, app } });
}

export async function getAudioLevels(): Promise<AudioLevels> {
  return await invoke('plugin:souris-gsr|get_audio_levels');
}

export async function isRecording(): Promise<boolean> {
  return await invoke('plugin:souris-gsr|is_recording');
}

export async function onReplaySaved(callback: (path: string) => void): Promise<UnlistenFn> {
  return await listen<string>('sourisgsr://replay-saved', (event) => callback(event.payload));
}

export async function onStarted(callback: () => void): Promise<UnlistenFn> {
  return await listen('sourisgsr://started', () => callback());
}

export async function onStopped(callback: () => void): Promise<UnlistenFn> {
  return await listen('sourisgsr://stopped', () => callback());
}


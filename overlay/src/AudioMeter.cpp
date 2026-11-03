#include "../include/AudioMeter.hpp"

#include <pulse/simple.h>
#include <pulse/error.h>
#include <cmath>
#include <chrono>
#include <algorithm>
#include <vector>
#include <iostream>

namespace gsr {

static double get_time_sec() {
    using namespace std::chrono;
    return duration_cast<duration<double>>(steady_clock::now().time_since_epoch()).count();
}

static float amp_to_obs_level(float amp) {
    if (amp <= 1e-5f) return 0.0f;
    float db = 20.0f * std::log10(amp);
    if (db <= -60.0f) return 0.0f;
    if (db >= 0.0f) return 1.0f;
    // Map -60 dB .. 0 dB to 0.0 .. 1.0 with smooth OBS-like non-linear taper
    float norm = (db + 60.0f) / 60.0f;
    return std::pow(norm, 1.4f);
}

AudioMeterManager& AudioMeterManager::get_instance() {
    static AudioMeterManager instance;
    return instance;
}

AudioMeterManager::AudioMeterManager() {
    start();
}

AudioMeterManager::~AudioMeterManager() {
    stop();
}

void AudioMeterManager::start() {
    if (running) return;
    running = true;
    thread = std::thread(&AudioMeterManager::monitor_loop, this);
}

void AudioMeterManager::stop() {
    if (!running) return;
    running = false;
    if (thread.joinable()) {
        thread.join();
    }
}

void AudioMeterManager::set_active(bool is_active) {
    active = is_active;
}

AudioMeterLevel AudioMeterManager::get_levels(MeterSourceType type, float fader_gain) {
    std::lock_guard<std::mutex> lock(mutex);
    AudioMeterLevel lvl = (type == MeterSourceType::OUTPUT) ? output_level : input_level;
    
    // Scale post-fader
    lvl.left = std::min(1.0f, lvl.left * fader_gain);
    lvl.right = std::min(1.0f, lvl.right * fader_gain);
    lvl.peak_left = std::min(1.0f, lvl.peak_left * fader_gain);
    lvl.peak_right = std::min(1.0f, lvl.peak_right * fader_gain);
    lvl.clipping = (lvl.left >= 0.99f || lvl.right >= 0.99f);
    return lvl;
}

void AudioMeterManager::monitor_loop() {
    pa_sample_spec ss;
    ss.format = PA_SAMPLE_S16LE;
    ss.rate = 44100;
    ss.channels = 2;

    pa_buffer_attr buf_attr;
    buf_attr.maxlength = (uint32_t)-1;
    buf_attr.tlength = (uint32_t)-1;
    buf_attr.prebuf = (uint32_t)-1;
    buf_attr.minreq = (uint32_t)-1;
    buf_attr.fragsize = 1024; // Low-latency small buffer for fast response

    pa_simple *out_stream = nullptr;
    pa_simple *in_stream = nullptr;
    int error = 0;

    double last_time = get_time_sec();
    std::vector<int16_t> sample_buf(512);

    while (running) {
        if (!active) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            last_time = get_time_sec();
            continue;
        }

        // Open streams lazily when active
        if (!out_stream) {
            out_stream = pa_simple_new(NULL, "sgsr-meter-out", PA_STREAM_RECORD, NULL, "monitor", &ss, NULL, &buf_attr, &error);
        }
        if (!in_stream) {
            in_stream = pa_simple_new(NULL, "sgsr-meter-in", PA_STREAM_RECORD, "@DEFAULT_SOURCE@", "mic-monitor", &ss, NULL, &buf_attr, &error);
        }

        double now = get_time_sec();
        float dt = (float)(now - last_time);
        last_time = now;
        if (dt <= 0.0f || dt > 0.5f) dt = 0.03f;

        // Process Output (System / Game)
        float out_amp_l = 0.0f, out_amp_r = 0.0f;
        if (out_stream) {
            if (pa_simple_read(out_stream, sample_buf.data(), sample_buf.size() * sizeof(int16_t), &error) == 0) {
                int max_l = 0, max_r = 0;
                for (size_t i = 0; i < sample_buf.size(); i += 2) {
                    int val_l = std::abs((int)sample_buf[i]);
                    int val_r = std::abs((int)sample_buf[i + 1]);
                    if (val_l > max_l) max_l = val_l;
                    if (val_r > max_r) max_r = val_r;
                }
                out_amp_l = (float)max_l / 32768.0f;
                out_amp_r = (float)max_r / 32768.0f;
            } else {
                pa_simple_free(out_stream);
                out_stream = nullptr;
            }
        }

        // Process Input (Mic)
        float in_amp_l = 0.0f, in_amp_r = 0.0f;
        if (in_stream) {
            if (pa_simple_read(in_stream, sample_buf.data(), sample_buf.size() * sizeof(int16_t), &error) == 0) {
                int max_l = 0, max_r = 0;
                for (size_t i = 0; i < sample_buf.size(); i += 2) {
                    int val_l = std::abs((int)sample_buf[i]);
                    int val_r = std::abs((int)sample_buf[i + 1]);
                    if (val_l > max_l) max_l = val_l;
                    if (val_r > max_r) max_r = val_r;
                }
                in_amp_l = (float)max_l / 32768.0f;
                in_amp_r = (float)max_r / 32768.0f;
            } else {
                pa_simple_free(in_stream);
                in_stream = nullptr;
            }
        }

        float out_raw_l = amp_to_obs_level(out_amp_l);
        float out_raw_r = amp_to_obs_level(out_amp_r);
        float in_raw_l = amp_to_obs_level(in_amp_l);
        float in_raw_r = amp_to_obs_level(in_amp_r);

        // Update with ballistic release decay
        {
            std::lock_guard<std::mutex> lock(mutex);

            // Output ballistics
            if (out_raw_l >= output_level.left) output_level.left = out_raw_l;
            else output_level.left = std::max(0.0f, output_level.left - 2.5f * dt);

            if (out_raw_r >= output_level.right) output_level.right = out_raw_r;
            else output_level.right = std::max(0.0f, output_level.right - 2.5f * dt);

            if (output_level.left >= output_level.peak_left || (now - last_output_peak_time) > 1.2) {
                output_level.peak_left = output_level.left;
                last_output_peak_time = now;
            } else {
                output_level.peak_left = std::max(output_level.left, output_level.peak_left - 1.5f * dt);
            }

            if (output_level.right >= output_level.peak_right || (now - last_output_peak_time) > 1.2) {
                output_level.peak_right = output_level.right;
            } else {
                output_level.peak_right = std::max(output_level.right, output_level.peak_right - 1.5f * dt);
            }

            // Input ballistics
            if (in_raw_l >= input_level.left) input_level.left = in_raw_l;
            else input_level.left = std::max(0.0f, input_level.left - 2.5f * dt);

            if (in_raw_r >= input_level.right) input_level.right = in_raw_r;
            else input_level.right = std::max(0.0f, input_level.right - 2.5f * dt);

            if (input_level.left >= input_level.peak_left || (now - last_input_peak_time) > 1.2) {
                input_level.peak_left = input_level.left;
                last_input_peak_time = now;
            } else {
                input_level.peak_left = std::max(input_level.left, input_level.peak_left - 1.5f * dt);
            }

            if (input_level.right >= input_level.peak_right || (now - last_input_peak_time) > 1.2) {
                input_level.peak_right = input_level.right;
            } else {
                input_level.peak_right = std::max(input_level.right, input_level.peak_right - 1.5f * dt);
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }

    if (out_stream) pa_simple_free(out_stream);
    if (in_stream) pa_simple_free(in_stream);
}

} // namespace gsr


#include "../include/AudioMeter.hpp"

#include <cmath>
#include <chrono>
#include <algorithm>
#include <vector>

#ifdef _WIN32

#include "../include/Win32Compat.hpp"
#include <objbase.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>

#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

namespace gsr {
    namespace {
        double get_time_sec() {
            using namespace std::chrono;
            return duration_cast<duration<double>>(steady_clock::now().time_since_epoch()).count();
        }

        std::wstring widen_utf8(const std::string &str) {
            if(str.empty())
                return std::wstring();
            const int size = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), nullptr, 0);
            if(size <= 0)
                return std::wstring();
            std::wstring result((size_t)size, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), result.data(), size);
            return result;
        }

        float amp_to_obs_level(float amp) {
            if(amp <= 1e-5f) return 0.0f;
            const float db = 20.0f * std::log10(amp);
            if(db <= -60.0f) return 0.0f;
            if(db >= 0.0f) return 1.0f;
            const float norm = (db + 60.0f) / 60.0f;
            return std::pow(norm, 1.4f);
        }

        template <typename T>
        static void release_com(T *&ptr) {
            if(ptr) {
                ptr->Release();
                ptr = nullptr;
            }
        }

        class WasapiCapture {
        public:
            WasapiCapture(bool loopback, std::string id = std::string())
                : loopback(loopback), device_id(std::move(id)) {}
            ~WasapiCapture() { stop(); }

            bool start() {
                if(client)
                    return true;

                IMMDeviceEnumerator *enumerator = nullptr;
                IMMDevice *device = nullptr;
                IAudioClient *audio_client = nullptr;
                WAVEFORMATEX *mix_format = nullptr;
                std::wstring wide_device_id;

                HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&enumerator);
                if(FAILED(hr))
                    goto fail;

                if(!device_id.empty()) {
                    wide_device_id = widen_utf8(device_id);
                    if(wide_device_id.empty())
                        goto fail;
                    hr = enumerator->GetDevice(wide_device_id.c_str(), &device);
                } else {
                    hr = enumerator->GetDefaultAudioEndpoint(loopback ? eRender : eCapture, eConsole, &device);
                }
                if(FAILED(hr))
                    goto fail;

                hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&audio_client);
                if(FAILED(hr))
                    goto fail;

                hr = audio_client->GetMixFormat(&mix_format);
                if(FAILED(hr))
                    goto fail;

                {
                    const DWORD flags = loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0;
                    const REFERENCE_TIME duration = 10000000; // 1 second
                    hr = audio_client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, duration, 0, mix_format, nullptr);
                    if(FAILED(hr))
                        goto fail;
                }

                hr = audio_client->GetService(__uuidof(IAudioCaptureClient), (void**)&capture_client);
                if(FAILED(hr))
                    goto fail;

                hr = audio_client->Start();
                if(FAILED(hr))
                    goto fail;

                channels = mix_format->nChannels;
                bits_per_sample = mix_format->wBitsPerSample;
                is_float = mix_format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
                    (mix_format->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
                     reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mix_format)->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
                is_pcm = mix_format->wFormatTag == WAVE_FORMAT_PCM ||
                    (mix_format->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
                     reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mix_format)->SubFormat == KSDATAFORMAT_SUBTYPE_PCM);

                client = audio_client;
                audio_client = nullptr;
                CoTaskMemFree(mix_format);
                mix_format = nullptr;
                release_com(device);
                release_com(enumerator);
                return true;

            fail:
                if(mix_format)
                    CoTaskMemFree(mix_format);
                release_com(capture_client);
                release_com(audio_client);
                release_com(device);
                release_com(enumerator);
                return false;
            }

            void stop() {
                if(client) {
                    client->Stop();
                    release_com(capture_client);
                    release_com(client);
                }
            }

            // Reads all queued packets and returns the maximum absolute
            // amplitude for the left and right channels.
            void read_levels(float &left, float &right) {
                left = 0.0f;
                right = 0.0f;
                if(!capture_client)
                    return;

                UINT32 packet_size = 0;
                while(SUCCEEDED(capture_client->GetNextPacketSize(&packet_size)) && packet_size > 0) {
                    BYTE *data = nullptr;
                    UINT32 num_frames = 0;
                    DWORD flags = 0;
                    if(FAILED(capture_client->GetBuffer(&data, &num_frames, &flags, nullptr, nullptr)))
                        break;

                    if(num_frames > 0 && data && !(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
                        for(UINT32 frame = 0; frame < num_frames; ++frame) {
                            float l = 0.0f;
                            float r = 0.0f;
                            if(is_float && bits_per_sample == 32) {
                                const float *samples = reinterpret_cast<const float*>(data) + (size_t)frame * channels;
                                l = std::abs(samples[0]);
                                r = std::abs(samples[channels > 1 ? 1 : 0]);
                            } else if(is_pcm && bits_per_sample == 16) {
                                const int16_t *samples = reinterpret_cast<const int16_t*>(data) + (size_t)frame * channels;
                                l = std::abs((float)samples[0]) / 32768.0f;
                                r = std::abs((float)samples[channels > 1 ? 1 : 0]) / 32768.0f;
                            } else if(is_pcm && bits_per_sample == 32) {
                                const int32_t *samples = reinterpret_cast<const int32_t*>(data) + (size_t)frame * channels;
                                l = std::abs((float)(samples[0] / 2147483648.0));
                                r = std::abs((float)(samples[channels > 1 ? 1 : 0] / 2147483648.0));
                            }
                            if(l > left) left = l;
                            if(r > right) right = r;
                        }
                    }

                    capture_client->ReleaseBuffer(num_frames);
                }
            }

        private:
            bool loopback = false;
            std::string device_id;
            IAudioClient *client = nullptr;
            IAudioCaptureClient *capture_client = nullptr;
            UINT32 channels = 2;
            UINT32 bits_per_sample = 16;
            bool is_float = false;
            bool is_pcm = false;
        };

        constexpr size_t MAX_DEVICE_METERS = 16;
        constexpr double DEVICE_METER_STALE_SECONDS = 3.0;

        struct DeviceMeterState {
            std::unique_ptr<WasapiCapture> capture;
            AudioMeterLevel level;
            double last_request_time = 0.0;
            double last_peak_time = 0.0;
        };

        std::mutex device_meters_mutex;
        std::unordered_map<std::string, std::unique_ptr<DeviceMeterState>> device_meters;

        bool is_wasapi_device_id(std::string_view id) {
            return id.compare(0, 5, "{0.0.") == 0;
        }

        bool wasapi_device_id_is_loopback(std::string_view id) {
            return id.compare(0, 7, "{0.0.0.") == 0;
        }

        void update_meter_level(AudioMeterLevel &level, float raw_l, float raw_r, float dt, double now, double &last_peak_time) {
            if(raw_l >= level.left) level.left = raw_l;
            else level.left = std::max(0.0f, level.left - 2.5f * dt);

            if(raw_r >= level.right) level.right = raw_r;
            else level.right = std::max(0.0f, level.right - 2.5f * dt);

            if(level.left >= level.peak_left || (now - last_peak_time) > 1.2) {
                level.peak_left = level.left;
                last_peak_time = now;
            } else {
                level.peak_left = std::max(level.left, level.peak_left - 1.5f * dt);
            }

            if(level.right >= level.peak_right || (now - last_peak_time) > 1.2) {
                level.peak_right = level.right;
            } else {
                level.peak_right = std::max(level.right, level.peak_right - 1.5f * dt);
            }
        }

        void prune_device_meters_locked(double now) {
            for(auto it = device_meters.begin(); it != device_meters.end();) {
                if(now - it->second->last_request_time > DEVICE_METER_STALE_SECONDS)
                    it = device_meters.erase(it);
                else
                    ++it;
            }
        }

        DeviceMeterState *get_or_create_device_meter_locked(const std::string &device_id, double now) {
            auto it = device_meters.find(device_id);
            if(it != device_meters.end()) {
                it->second->last_request_time = now;
                return it->second.get();
            }

            // Do not prune here: captures must be created/destroyed on the
            // monitor thread where COM is initialized. The monitor loop prunes
            // stale entries; if the cache is still full, fall back to defaults.
            if(device_meters.size() >= MAX_DEVICE_METERS)
                return nullptr;

            std::unique_ptr<DeviceMeterState> &state = device_meters[device_id];
            state = std::make_unique<DeviceMeterState>();
            state->last_request_time = now;
            return state.get();
        }
    } // namespace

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
        if(running) return;
        running = true;
        thread = std::thread(&AudioMeterManager::monitor_loop, this);
    }

    void AudioMeterManager::stop() {
        if(!running) return;
        running = false;
        if(thread.joinable())
            thread.join();
    }

    void AudioMeterManager::set_active(bool is_active) {
        active = is_active;
    }

    AudioMeterLevel AudioMeterManager::get_levels(MeterSourceType type, float fader_gain, std::string_view device_id) {
        AudioMeterLevel lvl;
        bool have_device_level = false;

        if(is_wasapi_device_id(device_id)) {
            const double now = get_time_sec();
            std::lock_guard<std::mutex> device_lock(device_meters_mutex);
            DeviceMeterState *state = get_or_create_device_meter_locked(std::string(device_id), now);
            if(state) {
                lvl = state->level;
                have_device_level = true;
            }
        }

        if(!have_device_level) {
            std::lock_guard<std::mutex> lock(mutex);
            lvl = (type == MeterSourceType::OUTPUT) ? output_level : input_level;
        }

        lvl.left = std::min(1.0f, lvl.left * fader_gain);
        lvl.right = std::min(1.0f, lvl.right * fader_gain);
        lvl.peak_left = std::min(1.0f, lvl.peak_left * fader_gain);
        lvl.peak_right = std::min(1.0f, lvl.peak_right * fader_gain);
        lvl.clipping = (lvl.left >= 0.99f || lvl.right >= 0.99f);
        return lvl;
    }

    void AudioMeterManager::monitor_loop() {
        const HRESULT com_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool owns_com = SUCCEEDED(com_result);

        WasapiCapture output_capture(true);
        WasapiCapture input_capture(false);
        bool output_initialized = false;
        bool input_initialized = false;

        double last_time = get_time_sec();

        while(running) {
            if(!active) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                last_time = get_time_sec();
                continue;
            }

            if(!output_initialized) {
                output_initialized = output_capture.start();
                if(!output_initialized)
                    std::this_thread::sleep_for(std::chrono::milliseconds(500));
            }
            if(!input_initialized) {
                input_initialized = input_capture.start();
                if(!input_initialized)
                    std::this_thread::sleep_for(std::chrono::milliseconds(500));
            }

            const double now = get_time_sec();
            float dt = (float)(now - last_time);
            last_time = now;
            if(dt <= 0.0f || dt > 0.5f) dt = 0.03f;

            float out_amp_l = 0.0f, out_amp_r = 0.0f;
            if(output_initialized)
                output_capture.read_levels(out_amp_l, out_amp_r);

            float in_amp_l = 0.0f, in_amp_r = 0.0f;
            if(input_initialized)
                input_capture.read_levels(in_amp_l, in_amp_r);

            const float out_raw_l = amp_to_obs_level(out_amp_l);
            const float out_raw_r = amp_to_obs_level(out_amp_r);
            const float in_raw_l = amp_to_obs_level(in_amp_l);
            const float in_raw_r = amp_to_obs_level(in_amp_r);

            {
                std::lock_guard<std::mutex> lock(mutex);

                if(out_raw_l >= output_level.left) output_level.left = out_raw_l;
                else output_level.left = std::max(0.0f, output_level.left - 2.5f * dt);

                if(out_raw_r >= output_level.right) output_level.right = out_raw_r;
                else output_level.right = std::max(0.0f, output_level.right - 2.5f * dt);

                if(output_level.left >= output_level.peak_left || (now - last_output_peak_time) > 1.2) {
                    output_level.peak_left = output_level.left;
                    last_output_peak_time = now;
                } else {
                    output_level.peak_left = std::max(output_level.left, output_level.peak_left - 1.5f * dt);
                }

                if(output_level.right >= output_level.peak_right || (now - last_output_peak_time) > 1.2) {
                    output_level.peak_right = output_level.right;
                } else {
                    output_level.peak_right = std::max(output_level.right, output_level.peak_right - 1.5f * dt);
                }

                if(in_raw_l >= input_level.left) input_level.left = in_raw_l;
                else input_level.left = std::max(0.0f, input_level.left - 2.5f * dt);

                if(in_raw_r >= input_level.right) input_level.right = in_raw_r;
                else input_level.right = std::max(0.0f, input_level.right - 2.5f * dt);

                if(input_level.left >= input_level.peak_left || (now - last_input_peak_time) > 1.2) {
                    input_level.peak_left = input_level.left;
                    last_input_peak_time = now;
                } else {
                    input_level.peak_left = std::max(input_level.left, input_level.peak_left - 1.5f * dt);
                }

                if(input_level.right >= input_level.peak_right || (now - last_input_peak_time) > 1.2) {
                    input_level.peak_right = input_level.right;
                } else {
                    input_level.peak_right = std::max(input_level.right, input_level.peak_right - 1.5f * dt);
                }
            }

            // Per-endpoint meters requested through get_levels(device_id).
            {
                std::lock_guard<std::mutex> device_lock(device_meters_mutex);
                prune_device_meters_locked(now);

                for(auto &pair : device_meters) {
                    DeviceMeterState &state = *pair.second;
                    if(!state.capture) {
                        const bool loopback = wasapi_device_id_is_loopback(pair.first);
                        state.capture = std::make_unique<WasapiCapture>(loopback, pair.first);
                    }

                    float dev_amp_l = 0.0f, dev_amp_r = 0.0f;
                    if(state.capture->start())
                        state.capture->read_levels(dev_amp_l, dev_amp_r);

                    update_meter_level(state.level, amp_to_obs_level(dev_amp_l), amp_to_obs_level(dev_amp_r), dt, now, state.last_peak_time);
                }
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }

        {
            // Release per-endpoint captures on this thread while COM is live.
            std::lock_guard<std::mutex> device_lock(device_meters_mutex);
            device_meters.clear();
        }

        output_capture.stop();
        input_capture.stop();
        if(owns_com)
            CoUninitialize();
    }
}

#else // !_WIN32

#include <pulse/simple.h>
#include <pulse/error.h>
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

AudioMeterLevel AudioMeterManager::get_levels(MeterSourceType type, float fader_gain, std::string_view device_id) {
    (void)device_id;
    std::lock_guard<std::mutex> lock(mutex);
    AudioMeterLevel lvl = (type == MeterSourceType::OUTPUT) ? output_level : input_level;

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
    buf_attr.fragsize = 1024;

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

        if (!out_stream)
            out_stream = pa_simple_new(NULL, "sgsr-meter-out", PA_STREAM_RECORD, NULL, "monitor", &ss, NULL, &buf_attr, &error);
        if (!in_stream)
            in_stream = pa_simple_new(NULL, "sgsr-meter-in", PA_STREAM_RECORD, "@DEFAULT_SOURCE@", "mic-monitor", &ss, NULL, &buf_attr, &error);

        double now = get_time_sec();
        float dt = (float)(now - last_time);
        last_time = now;
        if (dt <= 0.0f || dt > 0.5f) dt = 0.03f;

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

        {
            std::lock_guard<std::mutex> lock(mutex);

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

}

#endif

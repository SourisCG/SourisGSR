#pragma once

#include <string>
#include <string_view>
#include <atomic>
#include <thread>
#include <mutex>

namespace gsr {

enum class MeterSourceType {
    OUTPUT, /* Desktop / Game Audio */
    INPUT   /* Microphone / Audio Input */
};

struct AudioMeterLevel {
    float left = 0.0f;       /* Current level 0.0f .. 1.0f (OBS scale) */
    float right = 0.0f;      /* Current level 0.0f .. 1.0f */
    float peak_left = 0.0f;  /* Peak hold 0.0f .. 1.0f */
    float peak_right = 0.0f; /* Peak hold 0.0f .. 1.0f */
    bool clipping = false;
};

class AudioMeterManager {
public:
    static AudioMeterManager& get_instance();

    void start();
    void stop();
    void set_active(bool active);

    /* Get instantaneous smoothed levels scaled by fader linear gain.
       |device_id| selects a specific endpoint; empty/"default_output"/
       "default_input" keeps monitoring the system default. */
    AudioMeterLevel get_levels(MeterSourceType type, float fader_gain = 1.0f, std::string_view device_id = {});

private:
    AudioMeterManager();
    ~AudioMeterManager();

    void monitor_loop();

    std::atomic<bool> running{false};
    std::atomic<bool> active{false};
    std::thread thread;

    std::mutex mutex;
    AudioMeterLevel output_level;
    AudioMeterLevel input_level;
    double last_output_peak_time = 0.0;
    double last_input_peak_time = 0.0;
};

} // namespace gsr


#pragma once

#include "GlobalHotkeys.hpp"
#include "ControllerHotkeys.hpp"
#include "../Hotplug.hpp"
#include <unordered_map>
#include <thread>
#include <vector> // std::vector
#include <mutex>
#include <condition_variable>
#include <poll.h>
#include <linux/input.h>

namespace gsr {
    static constexpr int max_js_poll_fd = 16;

    class GlobalHotkeysJoystick : public GlobalHotkeys {
        class GlobalHotkeysJoystickHotplugDelegate;
    public:
        GlobalHotkeysJoystick() = default;
        GlobalHotkeysJoystick(const GlobalHotkeysJoystick&) = delete;
        GlobalHotkeysJoystick& operator=(const GlobalHotkeysJoystick&) = delete;
        ~GlobalHotkeysJoystick() override;

        bool start();
        void unbind_all_keys() override;
        // The action ids are the ids set with |set_bindings|
        bool bind_action(const std::string &id, GlobalHotkeyCallback callback) override;
        // Sets which buttons trigger which action (by action id)
        void set_bindings(std::vector<ControllerHotkeyBinding> bindings);
        void poll_events() override;

        // While capturing no actions are triggered. Capturing stops automatically when a hotkey has been captured.
        void start_capture();
        void stop_capture();
        // The buttons of the hotkey that is currently being captured
        uint32_t get_capture_buttons();
        ControllerCaptureResult take_capture_result();
    private:
        void close_fds();
        void read_events();
        void process_input_event(int poll_fd_index, input_event &event, double time_seconds);
        void on_button(int poll_fd_index, ControllerButton button, bool pressed, double time_seconds);
        void add_all_joystick_devices();
        bool add_device(const char *dev_input_filepath, bool print_error = true);
        bool remove_device(const char *dev_input_filepath);
        bool remove_poll_fd(int index);
        // Returns -1 if not found
        int get_poll_fd_index_by_dev_input_id(int dev_input_id) const;
    private:
        struct TriggerAxis {
            bool enabled = false; // False if the controller reports the trigger as a button instead
            int press_threshold = 0;
            int release_threshold = 0;
        };

        struct ExtraData {
            int dev_input_id = 0;
            bool xbox_x_y_buttons = false; // True if the X/Y buttons are reported as BTN_NORTH/BTN_WEST
            int hat_x = 0;
            int hat_y = 0;
            bool left_trigger_button = false;
            bool right_trigger_button = false;
            bool left_trigger_axis = false;
            bool right_trigger_axis = false;
            TriggerAxis left_trigger;
            TriggerAxis right_trigger;
        };

        std::unordered_map<std::string, GlobalHotkeyCallback> bound_actions_by_id;

        // Everything below that is accessed by both the read thread and the main thread is protected by |matcher_mutex|
        std::mutex matcher_mutex;
        ControllerHotkeyMatcher matcher;
        std::vector<std::string> triggered_actions;
        ControllerCaptureResult capture_result;

        std::thread read_thread;

        std::thread close_fd_thread;
        std::vector<int> fds_to_close;
        std::mutex close_fd_mutex;
        std::condition_variable close_fd_cv;

        pollfd poll_fd[max_js_poll_fd];
        ExtraData extra_data[max_js_poll_fd];
        int num_poll_fd = 0;
        int event_fd = -1;
        int event_index = -1;

        int hotplug_poll_index = -1;
        Hotplug hotplug;
    };
}

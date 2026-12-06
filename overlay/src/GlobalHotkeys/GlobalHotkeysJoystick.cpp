#include "../../include/GlobalHotkeys/GlobalHotkeysJoystick.hpp"
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <limits.h>
#include <sys/eventfd.h>

namespace gsr {
    static double get_monotonic_time_seconds() {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return (double)ts.tv_sec + (double)ts.tv_nsec * 0.000000001;
    }

    // Returns ControllerButton::COUNT if the key is not a controller button that can be used in hotkeys
    static ControllerButton key_code_to_controller_button(uint16_t code) {
        switch(code) {
            case BTN_MODE:       return ControllerButton::GUIDE;
            case BTN_START:      return ControllerButton::MENU;
            case BTN_SELECT:     return ControllerButton::VIEW;
            case KEY_RECORD:     return ControllerButton::SHARE; // The share button on xbox series controllers
            case BTN_SOUTH:      return ControllerButton::A;
            case BTN_EAST:       return ControllerButton::B;
            case BTN_WEST:       return ControllerButton::X;
            case BTN_NORTH:      return ControllerButton::Y;
            case BTN_TL:         return ControllerButton::LEFT_BUMPER;
            case BTN_TR:         return ControllerButton::RIGHT_BUMPER;
            case BTN_THUMBL:     return ControllerButton::LEFT_STICK;
            case BTN_THUMBR:     return ControllerButton::RIGHT_STICK;
            case BTN_DPAD_UP:    return ControllerButton::DPAD_UP;
            case BTN_DPAD_DOWN:  return ControllerButton::DPAD_DOWN;
            case BTN_DPAD_LEFT:  return ControllerButton::DPAD_LEFT;
            case BTN_DPAD_RIGHT: return ControllerButton::DPAD_RIGHT;
            default:             return ControllerButton::COUNT;
        }
    }

    // Returns -1 on error
    static int get_dev_input_event_id_from_filepath(const char *dev_input_filepath) {
        if(strncmp(dev_input_filepath, "/dev/input/event", 16) != 0)
            return -1;

        int dev_input_id = -1;
        if(sscanf(dev_input_filepath + 16, "%d", &dev_input_id) == 1)
            return dev_input_id;
        return -1;
    }

    static inline bool supports_key(unsigned char *key_bits, unsigned int key) {
        return key_bits[key/8] & (1 << (key % 8));
    }

    static bool supports_joystick_keys(unsigned char *key_bits) {
        const int keys[7] = { BTN_A, BTN_B, BTN_X, BTN_Y, BTN_SELECT, BTN_START, BTN_SELECT };
        for(int i = 0; i < 7; ++i) {
            if(supports_key(key_bits, keys[i]))
                return true;
        }
        return false;
    }

    static bool device_supports_key(int input_fd, unsigned int key) {
        unsigned char key_bits[KEY_MAX/8 + 1];
        memset(key_bits, 0, sizeof(key_bits));
        ioctl(input_fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), &key_bits);
        return supports_key(key_bits, key);
    }

    static bool device_supports_abs(int input_fd, unsigned int abs) {
        unsigned char abs_bits[ABS_MAX/8 + 1];
        memset(abs_bits, 0, sizeof(abs_bits));
        ioctl(input_fd, EVIOCGBIT(EV_ABS, sizeof(abs_bits)), &abs_bits);
        return supports_key(abs_bits, abs);
    }

    // Xbox controller drivers (and controllers that emulate an xbox controller, such as the steam virtual gamepad) report
    // the X button as BTN_X and the Y button as BTN_Y. BTN_X is the same code as BTN_NORTH and BTN_Y is the same code as BTN_WEST,
    // so the buttons are swapped compared to other controllers (such as playstation controllers) that use BTN_NORTH for the top button.
    static bool device_reports_xbox_x_y_buttons(int dev_input_id, int input_fd) {
        char driver_link_path[256];
        snprintf(driver_link_path, sizeof(driver_link_path), "/sys/class/input/event%d/device/device/driver", dev_input_id);
        char driver_path[PATH_MAX];
        const ssize_t driver_path_len = readlink(driver_link_path, driver_path, sizeof(driver_path) - 1);
        if(driver_path_len > 0) {
            driver_path[driver_path_len] = '\0';
            const char *driver_name = strrchr(driver_path, '/');
            driver_name = driver_name ? driver_name + 1 : driver_path;
            if(strcmp(driver_name, "xpad") == 0 || strcmp(driver_name, "xone-gip-gamepad") == 0)
                return true;
        }

        struct input_id device_id;
        memset(&device_id, 0, sizeof(device_id));
        if(ioctl(input_fd, EVIOCGID, &device_id) == -1)
            return false;

        constexpr uint16_t vendor_microsoft = 0x045e;
        constexpr uint16_t vendor_valve = 0x28de;
        return device_id.vendor == vendor_microsoft || device_id.vendor == vendor_valve;
    }

    static bool is_input_device_joystick(int input_fd) {
        unsigned long evbit = 0;
        ioctl(input_fd, EVIOCGBIT(0, sizeof(evbit)), &evbit);
        if((evbit & (1 << EV_SYN)) && (evbit & (1 << EV_KEY))) {
            unsigned char key_bits[KEY_MAX/8 + 1];
            memset(key_bits, 0, sizeof(key_bits));
            ioctl(input_fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), &key_bits);
            return supports_joystick_keys(key_bits);
        }
        return false;
    }

    GlobalHotkeysJoystick::~GlobalHotkeysJoystick() {
        if(event_fd > 0) {
            const uint64_t exit = 1;
            write(event_fd, &exit, sizeof(exit));
        }

        if(read_thread.joinable())
            read_thread.join();

        if(event_fd > 0) {
            close(event_fd);
            event_fd = 0;
        }

        close_fd_cv.notify_one();
        if(close_fd_thread.joinable())
            close_fd_thread.join();

        for(int fd : fds_to_close) {
            close(fd);
        }

        for(int i = 0; i < num_poll_fd; ++i) {
            if(poll_fd[i].fd > 0)
                close(poll_fd[i].fd);
        }
    }

    bool GlobalHotkeysJoystick::start() {
        if(num_poll_fd > 0)
            return false;

        event_fd = eventfd(0, 0);
        if(event_fd <= 0)
            return false;

        event_index = num_poll_fd;
        poll_fd[num_poll_fd] = {
            event_fd,
            POLLIN,
            0
        };
        extra_data[num_poll_fd] = ExtraData{};
        extra_data[num_poll_fd].dev_input_id = -1;
        ++num_poll_fd;

        if(!hotplug.start()) {
            fprintf(stderr, "Warning: failed to setup joystick hotplugging\n");
        } else {
            hotplug_poll_index = num_poll_fd;
            poll_fd[num_poll_fd] = {
                hotplug.steal_fd(),
                POLLIN,
                0
            };
            extra_data[num_poll_fd] = ExtraData{};
            extra_data[num_poll_fd].dev_input_id = -1;
            ++num_poll_fd;
        }

        add_all_joystick_devices();

        read_thread = std::thread(&GlobalHotkeysJoystick::read_events, this);
        close_fd_thread = std::thread(&GlobalHotkeysJoystick::close_fds, this);
        return true;
    }

    void GlobalHotkeysJoystick::unbind_all_keys() {
        std::lock_guard<std::mutex> lock(matcher_mutex);
        matcher.set_bindings({});
    }

    bool GlobalHotkeysJoystick::bind_action(const std::string &id, GlobalHotkeyCallback callback) {
        if(num_poll_fd == 0)
            return false;
        return bound_actions_by_id.insert(std::make_pair(id, std::move(callback))).second;
    }

    void GlobalHotkeysJoystick::set_bindings(std::vector<ControllerHotkeyBinding> bindings) {
        std::lock_guard<std::mutex> lock(matcher_mutex);
        matcher.set_bindings(std::move(bindings));
    }

    void GlobalHotkeysJoystick::poll_events() {
        std::vector<std::string> current_triggered_actions;
        {
            std::lock_guard<std::mutex> lock(matcher_mutex);
            current_triggered_actions = std::move(triggered_actions);
            triggered_actions.clear();
        }

        for(const std::string &action_id : current_triggered_actions) {
            auto it = bound_actions_by_id.find(action_id);
            if(it != bound_actions_by_id.end())
                it->second(action_id);
        }
    }

    void GlobalHotkeysJoystick::start_capture() {
        std::lock_guard<std::mutex> lock(matcher_mutex);
        matcher.start_capture();
        triggered_actions.clear();
        capture_result = ControllerCaptureResult{};
    }

    void GlobalHotkeysJoystick::stop_capture() {
        std::lock_guard<std::mutex> lock(matcher_mutex);
        matcher.stop_capture();
        capture_result = ControllerCaptureResult{};
    }

    uint32_t GlobalHotkeysJoystick::get_capture_buttons() {
        std::lock_guard<std::mutex> lock(matcher_mutex);
        return matcher.get_capture_buttons();
    }

    ControllerCaptureResult GlobalHotkeysJoystick::take_capture_result() {
        std::lock_guard<std::mutex> lock(matcher_mutex);
        const ControllerCaptureResult result = capture_result;
        capture_result = ControllerCaptureResult{};
        return result;
    }

    // Retarded linux takes very long time to close /dev/input/eventN files, even though they are virtual and opened read-only
    void GlobalHotkeysJoystick::close_fds() {
        std::vector<int> current_fds_to_close;
        while(event_fd > 0) {
            {
                std::unique_lock<std::mutex> lock(close_fd_mutex);
                close_fd_cv.wait(lock, [this]{ return !fds_to_close.empty() || event_fd <= 0; });
            }

            {
                std::lock_guard<std::mutex> lock(close_fd_mutex);
                current_fds_to_close = std::move(fds_to_close);
                fds_to_close.clear();
            }

            for(int fd : current_fds_to_close) {
                close(fd);
            }
            current_fds_to_close.clear();
        }
    }

    void GlobalHotkeysJoystick::read_events() {
        input_event event;
        for(;;) {
            int timeout_ms = -1;
            {
                std::lock_guard<std::mutex> lock(matcher_mutex);
                const double seconds_until_next_update = matcher.get_seconds_until_next_update(get_monotonic_time_seconds());
                if(seconds_until_next_update >= 0.0)
                    timeout_ms = (int)(seconds_until_next_update * 1000.0) + 1;
            }

            const int poll_result = poll(poll_fd, num_poll_fd, timeout_ms);
            if(poll_result < 0) {
                if(errno == EINTR)
                    continue;
                break;
            }

            const double time_seconds = get_monotonic_time_seconds();
            {
                std::lock_guard<std::mutex> lock(matcher_mutex);
                matcher.update(time_seconds, triggered_actions);
            }

            if(poll_result == 0)
                continue;

            for(int i = 0; i < num_poll_fd; ++i) {
                if(poll_fd[i].revents & (POLLHUP|POLLERR|POLLNVAL)) {
                    if(i == event_index)
                        goto done;

                    char dev_input_filepath[256];
                    snprintf(dev_input_filepath, sizeof(dev_input_filepath), "/dev/input/event%d", extra_data[i].dev_input_id);
                    fprintf(stderr, "Info: removed joystick: %s\n", dev_input_filepath);
                    if(remove_poll_fd(i))
                        --i; // This item was removed so we want to repeat the same index to continue to the next item

                    continue;
                }

                if(!(poll_fd[i].revents & POLLIN)) {
                    poll_fd[i].revents = 0;
                    continue;
                }

                if(i == event_index) {
                    goto done;
                } else if(i == hotplug_poll_index) {
                    hotplug.process_event_data(poll_fd[i].fd, [&](HotplugAction hotplug_action, const char *devname) {
                        switch(hotplug_action) {
                            case HotplugAction::ADD: {
                                add_device(devname, false);
                                break;
                            }
                            case HotplugAction::REMOVE: {
                                if(remove_device(devname))
                                    --i; // This item was removed so we want to repeat the same index to continue to the next item
                                break;
                            }
                        }
                    });
                } else {
                    process_input_event(i, event, time_seconds);
                }

                poll_fd[i].revents = 0;
            }
        }

        done:
        ;
    }

    void GlobalHotkeysJoystick::on_button(int poll_fd_index, ControllerButton button, bool pressed, double time_seconds) {
        std::lock_guard<std::mutex> lock(matcher_mutex);
        matcher.on_button(extra_data[poll_fd_index].dev_input_id, button, pressed, time_seconds, triggered_actions);
        const ControllerCaptureResult result = matcher.take_capture_result();
        if(result.type != ControllerCaptureResultType::NONE)
            capture_result = result;
    }

    void GlobalHotkeysJoystick::process_input_event(int poll_fd_index, input_event &event, double time_seconds) {
        if(read(poll_fd[poll_fd_index].fd, &event, sizeof(event)) != sizeof(event))
            return;

        ExtraData &device = extra_data[poll_fd_index];
        if(event.type == EV_KEY) {
            // value 2 is key repeat, which doesn't change the pressed state
            if(event.value == 2)
                return;

            const bool pressed = event.value != 0;
            if(event.code == BTN_TL2 || event.code == BTN_TR2) {
                // Some controllers report the trigger as both a button and an axis
                const bool left = event.code == BTN_TL2;
                bool &trigger_button = left ? device.left_trigger_button : device.right_trigger_button;
                const bool trigger_axis = left ? device.left_trigger_axis : device.right_trigger_axis;
                const bool prev_pressed = trigger_button || trigger_axis;
                trigger_button = pressed;
                if((trigger_button || trigger_axis) != prev_pressed)
                    on_button(poll_fd_index, left ? ControllerButton::LEFT_TRIGGER : ControllerButton::RIGHT_TRIGGER, !prev_pressed, time_seconds);
                return;
            }

            ControllerButton button = key_code_to_controller_button(event.code);
            if(device.xbox_x_y_buttons) {
                if(button == ControllerButton::X)
                    button = ControllerButton::Y;
                else if(button == ControllerButton::Y)
                    button = ControllerButton::X;
            }

            if(button != ControllerButton::COUNT)
                on_button(poll_fd_index, button, pressed, time_seconds);
        } else if(event.type == EV_ABS) {
            if(event.code == ABS_HAT0X || event.code == ABS_HAT0Y) {
                const bool x_axis = event.code == ABS_HAT0X;
                int &hat_value = x_axis ? device.hat_x : device.hat_y;
                const int new_hat_value = event.value < 0 ? -1 : (event.value > 0 ? 1 : 0);
                if(new_hat_value == hat_value)
                    return;

                const ControllerButton negative_button = x_axis ? ControllerButton::DPAD_LEFT : ControllerButton::DPAD_UP;
                const ControllerButton positive_button = x_axis ? ControllerButton::DPAD_RIGHT : ControllerButton::DPAD_DOWN;
                // Release before press, so that rolling from one direction to the other doesn't look like both are held
                if(hat_value == -1)
                    on_button(poll_fd_index, negative_button, false, time_seconds);
                else if(hat_value == 1)
                    on_button(poll_fd_index, positive_button, false, time_seconds);

                hat_value = new_hat_value;
                if(hat_value == -1)
                    on_button(poll_fd_index, negative_button, true, time_seconds);
                else if(hat_value == 1)
                    on_button(poll_fd_index, positive_button, true, time_seconds);
            } else if(event.code == ABS_Z || event.code == ABS_RZ) {
                const bool left = event.code == ABS_Z;
                const TriggerAxis &trigger = left ? device.left_trigger : device.right_trigger;
                if(!trigger.enabled)
                    return;

                bool &trigger_axis = left ? device.left_trigger_axis : device.right_trigger_axis;
                const bool trigger_button = left ? device.left_trigger_button : device.right_trigger_button;
                const bool prev_pressed = trigger_button || trigger_axis;
                if(!trigger_axis && event.value >= trigger.press_threshold)
                    trigger_axis = true;
                else if(trigger_axis && event.value <= trigger.release_threshold)
                    trigger_axis = false;

                if((trigger_button || trigger_axis) != prev_pressed)
                    on_button(poll_fd_index, left ? ControllerButton::LEFT_TRIGGER : ControllerButton::RIGHT_TRIGGER, !prev_pressed, time_seconds);
            }
        }
    }

    void GlobalHotkeysJoystick::add_all_joystick_devices() {
        DIR *dir = opendir("/dev/input");
        if(!dir) {
            fprintf(stderr, "Error: failed to open /dev/input, error: %s\n", strerror(errno));
            return;
        }

        char dev_input_filepath[1024];
        for(;;) {
            struct dirent *entry = readdir(dir);
            if(!entry)
                break;

            if(strncmp(entry->d_name, "event", 5) != 0)
                continue;

            snprintf(dev_input_filepath, sizeof(dev_input_filepath), "/dev/input/%s", entry->d_name);
            add_device(dev_input_filepath, false);
        }

        closedir(dir);
    }

    bool GlobalHotkeysJoystick::add_device(const char *dev_input_filepath, bool print_error) {
        if(num_poll_fd >= max_js_poll_fd) {
            fprintf(stderr, "Warning: failed to add joystick device %s, too many joysticks have been added\n", dev_input_filepath);
            return false;
        }

        const int dev_input_id = get_dev_input_event_id_from_filepath(dev_input_filepath);
        if(dev_input_id == -1)
            return false;

        const int fd = open(dev_input_filepath, O_RDONLY);
        if(fd <= 0) {
            if(print_error)
                fprintf(stderr, "Error: failed to add joystick %s, error: %s\n", dev_input_filepath, strerror(errno));
            return false;
        }

        if(!is_input_device_joystick(fd)) {
            {
                std::lock_guard<std::mutex> lock(close_fd_mutex);
                fds_to_close.push_back(fd);
            }
            close_fd_cv.notify_one();
            return false;
        }

        poll_fd[num_poll_fd] = {
            fd,
            POLLIN,
            0
        };

        extra_data[num_poll_fd] = ExtraData{};
        extra_data[num_poll_fd].dev_input_id = dev_input_id;
        extra_data[num_poll_fd].xbox_x_y_buttons = device_reports_xbox_x_y_buttons(dev_input_id, fd);

        // Some controllers (such as xbox controllers) only report the triggers as an axis and not as a button.
        // Generic controllers can use ABS_Z/ABS_RZ for the right stick, but those controllers report the triggers as buttons
        // and don't use ABS_RX for the right stick, so the trigger axis is only used when there is no trigger button and ABS_RX exists.
        const bool has_right_stick_rx = device_supports_abs(fd, ABS_RX);
        auto get_trigger_axis = [&](unsigned int trigger_button, unsigned int trigger_abs) {
            TriggerAxis trigger_axis;
            if(!has_right_stick_rx || device_supports_key(fd, trigger_button) || !device_supports_abs(fd, trigger_abs))
                return trigger_axis;

            struct input_absinfo abs_info;
            memset(&abs_info, 0, sizeof(abs_info));
            if(ioctl(fd, EVIOCGABS(trigger_abs), &abs_info) == -1 || abs_info.maximum <= abs_info.minimum)
                return trigger_axis;

            const int range = abs_info.maximum - abs_info.minimum;
            trigger_axis.enabled = true;
            trigger_axis.press_threshold = abs_info.minimum + range / 2;
            trigger_axis.release_threshold = abs_info.minimum + range * 3 / 10;
            return trigger_axis;
        };
        extra_data[num_poll_fd].left_trigger = get_trigger_axis(BTN_TL2, ABS_Z);
        extra_data[num_poll_fd].right_trigger = get_trigger_axis(BTN_TR2, ABS_RZ);

        //const DeviceId device_id = joystick_get_device_id(dev_input_filepath);

        ++num_poll_fd;
        fprintf(stderr, "Info: added joystick: %s\n", dev_input_filepath);
        return true;
    }

    bool GlobalHotkeysJoystick::remove_device(const char *dev_input_filepath) {
        const int dev_input_id = get_dev_input_event_id_from_filepath(dev_input_filepath);
        if(dev_input_id == -1)
            return false;

        const int poll_fd_index = get_poll_fd_index_by_dev_input_id(dev_input_id);
        if(poll_fd_index == -1)
            return false;

        fprintf(stderr, "Info: removed joystick: %s\n", dev_input_filepath);
        return remove_poll_fd(poll_fd_index);
    }

    bool GlobalHotkeysJoystick::remove_poll_fd(int index) {
        if(index < 0 || index >= num_poll_fd)
            return false;

        if(poll_fd[index].fd > 0) {
            {
                std::lock_guard<std::mutex> lock(close_fd_mutex);
                fds_to_close.push_back(poll_fd[index].fd);
            }
            close_fd_cv.notify_one();
        }

        {
            std::lock_guard<std::mutex> lock(matcher_mutex);
            matcher.on_device_removed(extra_data[index].dev_input_id);
        }

        for(int i = index + 1; i < num_poll_fd; ++i) {
            poll_fd[i - 1] = poll_fd[i];
            extra_data[i - 1] = extra_data[i];
        }
        --num_poll_fd;
        return true;
    }

    int GlobalHotkeysJoystick::get_poll_fd_index_by_dev_input_id(int dev_input_id) const {
        for(int i = 0; i < num_poll_fd; ++i) {
            if(dev_input_id == extra_data[i].dev_input_id)
                return i;
        }
        return -1;
    }
}

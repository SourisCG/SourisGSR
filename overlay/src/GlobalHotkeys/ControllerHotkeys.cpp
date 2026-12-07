#include "../../include/GlobalHotkeys/ControllerHotkeys.hpp"

#ifdef _MSC_VER
#include <intrin.h>
static inline int souris_popcount32(uint32_t v) { return (int)__popcnt(v); }
static inline int souris_ctz32(uint32_t v) {
    unsigned long idx = 0;
    return _BitScanForward(&idx, v) ? (int)idx : 32;
}
#else
static inline int souris_popcount32(uint32_t v) { return __builtin_popcount(v); }
static inline int souris_ctz32(uint32_t v) { return __builtin_ctz(v); }
#endif
#include <algorithm>

namespace gsr {
    static const char *controller_button_names[(int)ControllerButton::COUNT] = {
        "guide",
        "menu",
        "view",
        "share",
        "a",
        "b",
        "x",
        "y",
        "left_bumper",
        "right_bumper",
        "left_trigger",
        "right_trigger",
        "left_stick",
        "right_stick",
        "dpad_up",
        "dpad_down",
        "dpad_left",
        "dpad_right"
    };

    const char* controller_button_to_string(ControllerButton button) {
        if(button >= ControllerButton::COUNT)
            return "";
        return controller_button_names[(int)button];
    }

    ControllerButton controller_button_from_string(std::string_view str) {
        for(int i = 0; i < (int)ControllerButton::COUNT; ++i) {
            if(str == controller_button_names[i])
                return (ControllerButton)i;
        }
        return ControllerButton::COUNT;
    }

    bool controller_button_can_be_used_alone(ControllerButton button) {
        switch(button) {
            case ControllerButton::GUIDE:
            case ControllerButton::VIEW:
            case ControllerButton::SHARE:
                return true;
            default:
                return false;
        }
    }

    int controller_buttons_count(uint32_t buttons) {
        return souris_popcount32(buttons);
    }

    bool controller_buttons_is_valid_hotkey(uint32_t buttons) {
        if(buttons & ~(controller_button_mask(ControllerButton::COUNT) - 1))
            return false;

        const int num_buttons = controller_buttons_count(buttons);
        if(num_buttons == 1)
            return controller_button_can_be_used_alone((ControllerButton)souris_ctz32(buttons));
        return num_buttons >= 1 && num_buttons <= controller_hotkey_max_buttons;
    }

    bool controller_hotkeys_conflict(uint32_t buttons_a, bool hold_a, uint32_t buttons_b, bool hold_b) {
        if(buttons_a == 0 || buttons_b == 0)
            return false;

        if(buttons_a == buttons_b)
            return hold_a == hold_b;

        const uint32_t common_buttons = buttons_a & buttons_b;
        return common_buttons == buttons_a || common_buttons == buttons_b;
    }

    std::string controller_buttons_to_string(uint32_t buttons) {
        std::string result;
        controller_buttons_for_each(buttons, [&](ControllerButton button) {
            if(!result.empty())
                result += "+";
            result += controller_button_to_string(button);
        });
        return result;
    }

    uint32_t controller_buttons_from_string(std::string_view str) {
        uint32_t buttons = 0;
        while(!str.empty()) {
            const size_t plus_index = str.find('+');
            const std::string_view button_str = str.substr(0, plus_index);
            const ControllerButton button = controller_button_from_string(button_str);
            if(button == ControllerButton::COUNT || (buttons & controller_button_mask(button)))
                return 0;

            buttons |= controller_button_mask(button);
            if(plus_index == std::string_view::npos)
                break;

            str.remove_prefix(plus_index + 1);
            // Trailing +
            if(str.empty())
                return 0;
        }
        return controller_buttons_is_valid_hotkey(buttons) ? buttons : 0;
    }

    void ControllerHotkeyMatcher::set_bindings(std::vector<ControllerHotkeyBinding> bindings) {
        this->bindings = std::move(bindings);
        last_triggers.clear();
        last_triggers.resize(this->bindings.size());
        pending_holds.clear();
        pending_presses.clear();

        trigger_on_release.assign(this->bindings.size(), false);
        for(size_t i = 0; i < this->bindings.size(); ++i) {
            const ControllerHotkeyBinding &binding = this->bindings[i];
            if(binding.hold || binding.buttons == 0)
                continue;

            trigger_on_release[i] = std::any_of(this->bindings.begin(), this->bindings.end(), [&](const ControllerHotkeyBinding &other_binding) {
                return other_binding.hold && other_binding.buttons == binding.buttons;
            });
        }
    }

    void ControllerHotkeyMatcher::on_button(int device_id, ControllerButton button, bool pressed, double time_seconds, std::vector<std::string> &triggered_actions) {
        if(button >= ControllerButton::COUNT)
            return;

        // Hold hotkeys whose hold duration has passed are triggered first, so that releasing the buttons after the hold duration
        // doesn't trigger the press hotkey with the same buttons even if update wasn't called in time
        update(time_seconds, triggered_actions);

        DeviceState &device = get_device_state(device_id);
        const uint32_t button_mask = controller_button_mask(button);

        if(pressed) {
            if(device.held_buttons & button_mask)
                return;

            device.held_buttons |= button_mask;
            if(capturing) {
                on_capture_button(device, button, pressed);
                return;
            }

            for(size_t i = 0; i < bindings.size(); ++i) {
                const ControllerHotkeyBinding &binding = bindings[i];
                if(binding.buttons == 0 || !(binding.buttons & button_mask) || (binding.buttons & ~device.held_buttons) != 0)
                    continue;

                if(binding.hold)
                    pending_holds.push_back({device_id, i, time_seconds + controller_hotkey_hold_duration_seconds});
                else if(trigger_on_release[i])
                    pending_presses.push_back({device_id, i});
                else
                    trigger_binding(i, device_id, time_seconds, triggered_actions);
            }
        } else {
            if(!(device.held_buttons & button_mask))
                return;

            device.held_buttons &= ~button_mask;
            pending_presses.erase(std::remove_if(pending_presses.begin(), pending_presses.end(), [&](const PendingPress &pending_press) {
                if(pending_press.device_id != device_id || !(bindings[pending_press.binding_index].buttons & button_mask))
                    return false;

                trigger_binding(pending_press.binding_index, device_id, time_seconds, triggered_actions);
                return true;
            }), pending_presses.end());

            pending_holds.erase(std::remove_if(pending_holds.begin(), pending_holds.end(), [&](const PendingHold &pending_hold) {
                return pending_hold.device_id == device_id && (bindings[pending_hold.binding_index].buttons & button_mask);
            }), pending_holds.end());

            if(capturing)
                on_capture_button(device, button, pressed);
        }
    }

    void ControllerHotkeyMatcher::on_device_removed(int device_id) {
        devices.erase(std::remove_if(devices.begin(), devices.end(), [&](const DeviceState &device) {
            return device.device_id == device_id;
        }), devices.end());

        pending_holds.erase(std::remove_if(pending_holds.begin(), pending_holds.end(), [&](const PendingHold &pending_hold) {
            return pending_hold.device_id == device_id;
        }), pending_holds.end());

        pending_presses.erase(std::remove_if(pending_presses.begin(), pending_presses.end(), [&](const PendingPress &pending_press) {
            return pending_press.device_id == device_id;
        }), pending_presses.end());
    }

    void ControllerHotkeyMatcher::update(double time_seconds, std::vector<std::string> &triggered_actions) {
        pending_holds.erase(std::remove_if(pending_holds.begin(), pending_holds.end(), [&](const PendingHold &pending_hold) {
            if(time_seconds < pending_hold.trigger_time_seconds)
                return false;

            trigger_binding(pending_hold.binding_index, pending_hold.device_id, time_seconds, triggered_actions);
            // The buttons were held, so the press hotkey with the same buttons is not triggered when they are released
            const uint32_t hold_buttons = bindings[pending_hold.binding_index].buttons;
            pending_presses.erase(std::remove_if(pending_presses.begin(), pending_presses.end(), [&](const PendingPress &pending_press) {
                return pending_press.device_id == pending_hold.device_id && bindings[pending_press.binding_index].buttons == hold_buttons;
            }), pending_presses.end());
            return true;
        }), pending_holds.end());
    }

    double ControllerHotkeyMatcher::get_seconds_until_next_update(double time_seconds) const {
        double result = -1.0;
        for(const PendingHold &pending_hold : pending_holds) {
            const double seconds_left = std::max(0.0, pending_hold.trigger_time_seconds - time_seconds);
            if(result < 0.0 || seconds_left < result)
                result = seconds_left;
        }
        return result;
    }

    void ControllerHotkeyMatcher::start_capture() {
        capturing = true;
        last_capture_buttons = 0;
        capture_result = ControllerCaptureResult{};
        pending_holds.clear();
        pending_presses.clear();
        for(DeviceState &device : devices) {
            device.capture_buttons = 0;
            device.capture_ignored_buttons = device.held_buttons;
        }
    }

    void ControllerHotkeyMatcher::stop_capture() {
        capturing = false;
        last_capture_buttons = 0;
        for(DeviceState &device : devices) {
            device.capture_buttons = 0;
            device.capture_ignored_buttons = 0;
        }
    }

    bool ControllerHotkeyMatcher::is_capturing() const {
        return capturing;
    }

    uint32_t ControllerHotkeyMatcher::get_capture_buttons() const {
        return last_capture_buttons;
    }

    ControllerCaptureResult ControllerHotkeyMatcher::take_capture_result() {
        ControllerCaptureResult result = capture_result;
        capture_result = ControllerCaptureResult{};
        return result;
    }

    ControllerHotkeyMatcher::DeviceState& ControllerHotkeyMatcher::get_device_state(int device_id) {
        for(DeviceState &device : devices) {
            if(device.device_id == device_id)
                return device;
        }

        DeviceState device;
        device.device_id = device_id;
        devices.push_back(device);
        return devices.back();
    }

    void ControllerHotkeyMatcher::trigger_binding(size_t binding_index, int device_id, double time_seconds, std::vector<std::string> &triggered_actions) {
        LastTrigger &last_trigger = last_triggers[binding_index];
        const bool triggered_by_another_device = last_trigger.device_id != device_id && time_seconds - last_trigger.time_seconds < controller_hotkey_duplicate_device_seconds;
        if(triggered_by_another_device)
            return;

        triggered_actions.push_back(bindings[binding_index].action_id);
        last_trigger.device_id = device_id;
        last_trigger.time_seconds = time_seconds;
    }

    void ControllerHotkeyMatcher::on_capture_button(DeviceState &device, ControllerButton button, bool pressed) {
        if(pressed) {
            if(controller_buttons_count(device.capture_buttons) < controller_hotkey_max_buttons) {
                device.capture_buttons |= controller_button_mask(button);
                last_capture_buttons = device.capture_buttons;
            }
            return;
        }

        device.capture_ignored_buttons &= ~controller_button_mask(button);

        // The hotkey is finished when all buttons on the controller have been released.
        // Buttons that were held before capturing started are ignored, in case their release event was missed
        if((device.held_buttons & ~device.capture_ignored_buttons) != 0 || device.capture_buttons == 0)
            return;

        const uint32_t captured_buttons = device.capture_buttons;
        device.capture_buttons = 0;

        if(controller_buttons_is_valid_hotkey(captured_buttons)) {
            capture_result = ControllerCaptureResult{ControllerCaptureResultType::CAPTURED, captured_buttons};
            stop_capture();
        } else {
            capture_result = ControllerCaptureResult{ControllerCaptureResultType::NEEDS_SECOND_BUTTON, captured_buttons};
            last_capture_buttons = 0;
        }
    }
}

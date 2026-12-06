#pragma once

#include <stdint.h>
#include <string>
#include <string_view>
#include <vector>

namespace gsr {
    // Buttons are named by their position on an xbox controller (like SDL), independent of the icons that are displayed.
    // The values are bit indices in a ControllerHotkey button mask, do not reorder.
    enum class ControllerButton : uint8_t {
        GUIDE,
        MENU,
        VIEW,
        SHARE,
        A,
        B,
        X,
        Y,
        LEFT_BUMPER,
        RIGHT_BUMPER,
        LEFT_TRIGGER,
        RIGHT_TRIGGER,
        LEFT_STICK,
        RIGHT_STICK,
        DPAD_UP,
        DPAD_DOWN,
        DPAD_LEFT,
        DPAD_RIGHT,
        COUNT
    };

    static constexpr int controller_hotkey_max_buttons = 2;
    static constexpr double controller_hotkey_hold_duration_seconds = 1.0;
    // The same controller can show up as multiple devices, for example when steam creates a virtual gamepad for it.
    // A hotkey that was triggered by another device within this time is ignored, so that the action doesn't happen twice
    static constexpr double controller_hotkey_duplicate_device_seconds = 0.3;

    const char* controller_button_to_string(ControllerButton button);
    // Returns ControllerButton::COUNT if the string is not a valid button
    ControllerButton controller_button_from_string(std::string_view str);
    // Only "system" buttons can be used without a second button, to prevent hotkeys from triggering during normal gameplay
    bool controller_button_can_be_used_alone(ControllerButton button);

    constexpr uint32_t controller_button_mask(ControllerButton button) {
        return (uint32_t)1 << (uint32_t)button;
    }

    // Calls |callback| for each button in |buttons|, in ControllerButton order
    template <typename Callback>
    void controller_buttons_for_each(uint32_t buttons, Callback &&callback) {
        for(int i = 0; i < (int)ControllerButton::COUNT; ++i) {
            if(buttons & controller_button_mask((ControllerButton)i))
                callback((ControllerButton)i);
        }
    }

    int controller_buttons_count(uint32_t buttons);
    // A valid hotkey has 1-2 buttons. A single button has to be one that can be used alone
    bool controller_buttons_is_valid_hotkey(uint32_t buttons);
    // Two hotkeys conflict if one of them contains all the buttons of the other one, since the smaller hotkey would always trigger before the bigger hotkey.
    // The same buttons can be used for two hotkeys if one of them is a hold hotkey and the other one isn't
    bool controller_hotkeys_conflict(uint32_t buttons_a, bool hold_a, uint32_t buttons_b, bool hold_b);
    // Canonical form, for example "guide+dpad_up". Returns an empty string if |buttons| is 0
    std::string controller_buttons_to_string(uint32_t buttons);
    // Returns 0 if the string is empty or not a valid hotkey
    uint32_t controller_buttons_from_string(std::string_view str);

    struct ControllerHotkeyBinding {
        std::string action_id;
        uint32_t buttons = 0;
        bool hold = false;
    };

    enum class ControllerCaptureResultType {
        NONE,
        // |buttons| contains the captured hotkey
        CAPTURED,
        // A single button was pressed that can't be used alone. Capture continues
        NEEDS_SECOND_BUTTON
    };

    struct ControllerCaptureResult {
        ControllerCaptureResultType type = ControllerCaptureResultType::NONE;
        uint32_t buttons = 0;
    };

    // Matches controller button presses against hotkey bindings and records hotkeys when capturing.
    // This doesn't read any input itself and doesn't use any clock, the caller provides normalized button events and the time.
    // Buttons from different devices are never combined.
    // A hotkey is triggered when the last of its buttons is pressed (in any order) while the other buttons are held.
    // A hotkey with |hold| set is triggered once after all of its buttons have been held for controller_hotkey_hold_duration_seconds.
    // If there is both a hold hotkey and a hotkey without hold for the same buttons, then the hotkey without hold is instead triggered
    // when one of the buttons is released before the hold hotkey has been triggered.
    class ControllerHotkeyMatcher {
    public:
        void set_bindings(std::vector<ControllerHotkeyBinding> bindings);

        // |time_seconds| should be a monotonic time. Triggered action ids are appended to |triggered_actions|
        void on_button(int device_id, ControllerButton button, bool pressed, double time_seconds, std::vector<std::string> &triggered_actions);
        void on_device_removed(int device_id);
        // Triggers held hotkeys whose hold duration has passed
        void update(double time_seconds, std::vector<std::string> &triggered_actions);
        // Returns the number of seconds until update should be called next, or a negative value if there is nothing to wait for
        double get_seconds_until_next_update(double time_seconds) const;

        // No actions are triggered while capturing
        void start_capture();
        void stop_capture();
        bool is_capturing() const;
        // The buttons of the hotkey that is currently being captured
        uint32_t get_capture_buttons() const;
        // Returns the capture result (and clears it) if there is one
        ControllerCaptureResult take_capture_result();
    private:
        struct DeviceState {
            int device_id = 0;
            uint32_t held_buttons = 0;
            uint32_t capture_buttons = 0;
            // Buttons that were held when capturing started. They are not part of the captured hotkey
            uint32_t capture_ignored_buttons = 0;
        };

        struct LastTrigger {
            int device_id = 0;
            double time_seconds = -1000.0;
        };

        struct PendingHold {
            int device_id = 0;
            size_t binding_index = 0;
            double trigger_time_seconds = 0.0;
        };

        // A hotkey without hold that is triggered when it's released, because there is also a hold hotkey with the same buttons
        struct PendingPress {
            int device_id = 0;
            size_t binding_index = 0;
        };

        DeviceState& get_device_state(int device_id);
        void on_capture_button(DeviceState &device, ControllerButton button, bool pressed);
        void trigger_binding(size_t binding_index, int device_id, double time_seconds, std::vector<std::string> &triggered_actions);
    private:
        std::vector<ControllerHotkeyBinding> bindings;
        std::vector<LastTrigger> last_triggers; // Same size as |bindings|
        std::vector<bool> trigger_on_release; // Same size as |bindings|
        std::vector<DeviceState> devices;
        std::vector<PendingHold> pending_holds;
        std::vector<PendingPress> pending_presses;
        bool capturing = false;
        uint32_t last_capture_buttons = 0;
        ControllerCaptureResult capture_result;
    };
}

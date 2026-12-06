#pragma once

#include "Widget.hpp"
#include "VolumeControl.hpp"

#include <mglpp/system/FloatRect.hpp>

#include <functional>

namespace gsr {
    class VolumeSlider : public Widget {
    public:
        VolumeSlider();
        VolumeSlider(const VolumeSlider&) = delete;
        VolumeSlider& operator=(const VolumeSlider&) = delete;

        bool on_event(mgl::Event &event, mgl::Window &window, mgl::vec2f offset) override;
        void draw(mgl::Window &window, mgl::vec2f offset) override;

        mgl::vec2f get_size() override;

        void set_volume(double volume);
        double get_volume() const;

        std::function<void(double volume)> on_changed;
    private:
        mgl::FloatRect get_rect(mgl::vec2f offset) const;
    private:
        mgl::vec2f size;
        VolumeControl volume_control;
    };
}

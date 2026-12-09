// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "input/luna_input_encoder.hpp"

#include <orbis/Pad.h>
#include <orbis/UserService.h>

namespace lunaone::ps4
{
// Call Open after the app initializes the PS4 user service.
class Controller
{
  public:
    Controller() = default;
    Controller(const Controller&) = delete;
    Controller& operator=(const Controller&) = delete;

    ~Controller()
    {
        if (handle_ >= 0) scePadClose(handle_);
    }

    int Open()
    {
        if (handle_ >= 0) return 0;
        int result = scePadInit();
        constexpr int already_initialized = static_cast<int>(0x80920002);
        if (result < 0 && result != already_initialized) return result;
        std::int32_t user = 0;
        result = sceUserServiceGetInitialUser(&user);
        if (result < 0) return result;
        handle_ = scePadOpen(user, ORBIS_PAD_PORT_TYPE_STANDARD, 0, nullptr);
        return handle_ < 0 ? handle_ : 0;
    }

    bool Read(lunanx::input::GamepadState& state) const
    {
        using namespace lunanx::input;
        state = {};
        OrbisPadData pad{};
        if (handle_ < 0 || scePadReadState(handle_, &pad) < 0 || !pad.connected) return false;

        constexpr struct Mapping
        {
            OrbisPadButton source;
            XInputButton target;
        } buttons[] = {
            {ORBIS_PAD_BUTTON_CROSS, kA}, {ORBIS_PAD_BUTTON_CIRCLE, kB},
            {ORBIS_PAD_BUTTON_SQUARE, kX}, {ORBIS_PAD_BUTTON_TRIANGLE, kY},
            {ORBIS_PAD_BUTTON_UP, kDpadUp}, {ORBIS_PAD_BUTTON_DOWN, kDpadDown},
            {ORBIS_PAD_BUTTON_LEFT, kDpadLeft}, {ORBIS_PAD_BUTTON_RIGHT, kDpadRight},
            {ORBIS_PAD_BUTTON_L1, kLeftShoulder}, {ORBIS_PAD_BUTTON_R1, kRightShoulder},
            {ORBIS_PAD_BUTTON_L3, kLeftThumb}, {ORBIS_PAD_BUTTON_R3, kRightThumb},
            {ORBIS_PAD_BUTTON_OPTIONS, kStart}, {ORBIS_PAD_BUTTON_TOUCH_PAD, kBack}
        };
        for (const auto& button : buttons)
            if (pad.buttons & button.source) state.buttons |= button.target;

        state.left_x = Axis(pad.leftStick.x);
        state.left_y = -Axis(pad.leftStick.y);
        state.right_x = Axis(pad.rightStick.x);
        state.right_y = -Axis(pad.rightStick.y);
        state.left_trigger = pad.analogButtons.l2;
        state.right_trigger = pad.analogButtons.r2;
        return true;
    }

  private:
    static constexpr int Axis(std::uint8_t raw)
    {
        const int offset = raw - 128;
        return offset * 32767 / (offset > 0 ? 127 : 128);
    }

    std::int32_t handle_ = -1;
};
}

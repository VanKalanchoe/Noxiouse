#include "InputDeviceState.h"

#include <cmath>

namespace Nox
{
    namespace
    {
        int AxisIndex(Key key)
        {
            const int index = static_cast<int>(key) - static_cast<int>(Key::GamepadLeftX);
            return index >= 0 && index < 6 ? index : -1;
        }
        bool IsStickY(Key key) { return key == Key::GamepadLeftY || key == Key::GamepadRightY; }
    }

    void InputDeviceState::KeySlot::Set(bool down)
    {
        if (down == Down)
            return; // (a repeat, or a release of a key never seen down)
        Down = down;
        if (down)
        {
            if (PendingPresses < 255)
                ++PendingPresses;
        }
        else if (PendingReleases < 255)
            ++PendingReleases;
    }

    void InputDeviceState::KeySlot::Advance()
    {
        Pressed = PendingPresses > 0;
        Released = PendingReleases > 0;
        PendingPresses = 0;
        PendingReleases = 0;
    }

    void InputDeviceState::OnKey(Key key, bool down)
    {
        const uint16_t value = static_cast<uint16_t>(key);
        if (key == Key::None || value >= kKeyboardMouseKeyCount)
            return;
        m_KeyboardMouse[value].Set(down);
    }

    void InputDeviceState::OnMouseMotion(float dx, float dy)
    {
        m_PendingMouse.X += dx;
        m_PendingMouse.Y += dy;
    }

    void InputDeviceState::OnMouseWheel(float notches) { m_PendingWheel += notches; }

    void InputDeviceState::OnGamepadConnected(int slot, uint32_t id)
    {
        if (slot < 0 || slot >= kMaxGamepads)
            return;
        Gamepad& pad = m_Gamepads[slot];
        pad = Gamepad{};
        pad.Connected = true;
        pad.Id = id;
    }

    void InputDeviceState::OnGamepadDisconnected(int slot)
    {
        if (slot < 0 || slot >= kMaxGamepads)
            return;
        Gamepad& pad = m_Gamepads[slot];
        for (KeySlot& button : pad.Buttons)
            button.Set(false);
        for (KeySlot& button : pad.AxisAsButton)
            button.Set(false);
        pad.Axes.fill(0.0f);
        pad.Connected = false; // (the releases still show in the next frame: Slot() reads a disconnected pad's buttons)
        pad.Id = 0;
    }

    void InputDeviceState::OnGamepadButton(int slot, Key button, bool down)
    {
        const int index = static_cast<int>(button) - kGamepadKeyFirst;
        if (slot < 0 || slot >= kMaxGamepads || !m_Gamepads[slot].Connected || index < 0 || index >= 0x40)
            return;
        m_Gamepads[slot].Buttons[index].Set(down);
    }

    void InputDeviceState::OnGamepadAxis(int slot, Key axis, float value)
    {
        const int index = AxisIndex(axis);
        if (slot < 0 || slot >= kMaxGamepads || !m_Gamepads[slot].Connected || index < 0)
            return;
        Gamepad& pad = m_Gamepads[slot];
        pad.Axes[index] = IsStickY(axis) ? -value : value; // SDL: down positive; here up positive (Unreal's convention)
        pad.AxisAsButton[index].Set(std::fabs(value) > 0.5f);
    }

    void InputDeviceState::BeginFrame()
    {
        for (KeySlot& slot : m_KeyboardMouse)
            slot.Advance();
        for (Gamepad& pad : m_Gamepads)
        {
            for (KeySlot& slot : pad.Buttons)
                slot.Advance();
            for (KeySlot& slot : pad.AxisAsButton)
                slot.Advance();
        }
        m_FrameMouse = m_PendingMouse;
        m_FrameWheel = m_PendingWheel;
        m_PendingMouse = {};
        m_PendingWheel = 0.0f;
    }

    void InputDeviceState::ReleaseAll()
    {
        for (KeySlot& slot : m_KeyboardMouse)
            slot.Set(false);
        for (Gamepad& pad : m_Gamepads)
        {
            for (KeySlot& slot : pad.Buttons)
                slot.Set(false);
            for (KeySlot& slot : pad.AxisAsButton)
                slot.Set(false);
            pad.Axes.fill(0.0f);
        }
        m_PendingMouse = {};
        m_PendingWheel = 0.0f;
    }

    const InputDeviceState::KeySlot* InputDeviceState::Slot(Key key, int gamepad) const
    {
        const uint16_t value = static_cast<uint16_t>(key);
        if (key == Key::None)
            return nullptr;
        if (value < kKeyboardMouseKeyCount)
            return &m_KeyboardMouse[value];
        if (gamepad < 0 || gamepad >= kMaxGamepads)
            return nullptr;
        const int index = value - kGamepadKeyFirst;
        if (index >= 0 && index < 0x40)
            return &m_Gamepads[gamepad].Buttons[index];
        if (const int axis = AxisIndex(key); axis >= 0)
            return &m_Gamepads[gamepad].AxisAsButton[axis];
        return nullptr;
    }

    template <typename Test>
    bool InputDeviceState::AnyPad(Key key, int gamepad, Test test) const
    {
        if (!IsGamepadKey(key) || gamepad != kAnyGamepad)
        {
            const KeySlot* slot = Slot(key, gamepad);
            return slot && test(*slot);
        }
        for (int pad = 0; pad < kMaxGamepads; ++pad)
        {
            const KeySlot* slot = Slot(key, pad);
            if (slot && test(*slot))
                return true;
        }
        return false;
    }

    bool InputDeviceState::IsDown(Key key, int gamepad) const
    {
        return AnyPad(key, gamepad, [](const KeySlot& slot) { return slot.Down || (slot.Pressed && slot.Released); });
    }

    bool InputDeviceState::WasPressed(Key key, int gamepad) const
    {
        return AnyPad(key, gamepad, [](const KeySlot& slot) { return slot.Pressed; });
    }

    bool InputDeviceState::WasReleased(Key key, int gamepad) const
    {
        return AnyPad(key, gamepad, [](const KeySlot& slot) { return slot.Released; });
    }

    InputVector InputDeviceState::GetValue(Key key, int gamepad) const
    {
        switch (key)
        {
        case Key::MouseX: return { m_FrameMouse.X, 0.0f, 0.0f };
        case Key::MouseY: return { -m_FrameMouse.Y, 0.0f, 0.0f };
        case Key::MouseWheel: return { m_FrameWheel, 0.0f, 0.0f };
        case Key::MouseXY: return { m_FrameMouse.X, -m_FrameMouse.Y, 0.0f };
        default: break;
        }
        if (!IsGamepadKey(key))
            return { IsDown(key) ? 1.0f : 0.0f, 0.0f, 0.0f };

        auto padValue = [&](int pad) -> InputVector
        {
            const Gamepad& state = m_Gamepads[pad];
            if (!state.Connected)
                return {};
            if (key == Key::GamepadLeftStick)
                return { state.Axes[0], state.Axes[1], 0.0f };
            if (key == Key::GamepadRightStick)
                return { state.Axes[2], state.Axes[3], 0.0f };
            if (const int axis = AxisIndex(key); axis >= 0)
                return { state.Axes[axis], 0.0f, 0.0f };
            return { IsDown(key, pad) ? 1.0f : 0.0f, 0.0f, 0.0f };
        };
        if (gamepad != kAnyGamepad)
            return gamepad >= 0 && gamepad < kMaxGamepads ? padValue(gamepad) : InputVector{};
        InputVector best;
        for (int pad = 0; pad < kMaxGamepads; ++pad)
        {
            const InputVector value = padValue(pad);
            if (value.LengthSquared() > best.LengthSquared())
                best = value;
        }
        return best;
    }

    Key InputDeviceState::FirstPressedKey() const
    {
        for (uint16_t value = 1; value < kKeyboardMouseKeyCount; ++value)
            if (m_KeyboardMouse[value].Pressed && IsKnownKey(static_cast<Key>(value)))
                return static_cast<Key>(value);
        for (const Gamepad& pad : m_Gamepads)
        {
            for (int index = 0; index < 0x40; ++index)
                if (pad.Buttons[index].Pressed && IsKnownKey(static_cast<Key>(kGamepadKeyFirst + index)))
                    return static_cast<Key>(kGamepadKeyFirst + index);
            for (int axis = 0; axis < 6; ++axis)
                if (pad.AxisAsButton[axis].Pressed)
                    return static_cast<Key>(static_cast<int>(Key::GamepadLeftX) + axis);
        }
        return Key::None;
    }

    void InputDeviceState::MergeFrame(const InputDeviceState& other, bool keyboard, bool mouse, bool gamepads)
    {
        auto merge = [](KeySlot& into, const KeySlot& from)
        {
            into.Down = into.Down || from.Down;
            into.Pressed = into.Pressed || from.Pressed;
            into.Released = into.Released || from.Released;
        };
        for (uint16_t value = 1; value < kKeyboardMouseKeyCount; ++value)
        {
            const bool isMouse = value >= 0x200;
            if (isMouse ? mouse : keyboard)
                merge(m_KeyboardMouse[value], other.m_KeyboardMouse[value]);
        }
        if (mouse)
        {
            m_FrameMouse.X += other.m_FrameMouse.X;
            m_FrameMouse.Y += other.m_FrameMouse.Y;
            m_FrameWheel += other.m_FrameWheel;
        }
        if (!gamepads)
            return;
        for (int slot = 0; slot < kMaxGamepads; ++slot)
        {
            Gamepad& into = m_Gamepads[slot];
            const Gamepad& from = other.m_Gamepads[slot];
            if (from.Connected && !into.Connected)
            {
                into.Connected = true;
                into.Id = from.Id;
            }
            for (int index = 0; index < kGamepadKeyCount; ++index)
                merge(into.Buttons[index], from.Buttons[index]);
            for (int axis = 0; axis < 6; ++axis)
            {
                merge(into.AxisAsButton[axis], from.AxisAsButton[axis]);
                if (std::fabs(from.Axes[axis]) > std::fabs(into.Axes[axis]))
                    into.Axes[axis] = from.Axes[axis];
            }
        }
    }

    int InputDeviceState::FindGamepadSlot(uint32_t id) const
    {
        for (int slot = 0; slot < kMaxGamepads; ++slot)
            if (m_Gamepads[slot].Connected && m_Gamepads[slot].Id == id)
                return slot;
        return -1;
    }

    int InputDeviceState::FreeGamepadSlot() const
    {
        for (int slot = 0; slot < kMaxGamepads; ++slot)
            if (!m_Gamepads[slot].Connected)
                return slot;
        return -1;
    }
}

#pragma once
#include "NoxCore/Input/Key.h"

#include <array>
#include <cstdint>

namespace Nox
{
    // Two or three values of an input (an axis, a stick, an action's value). Plain floats: the input code has no glm.
    struct InputVector
    {
        float X = 0.0f;
        float Y = 0.0f;
        float Z = 0.0f;
        float LengthSquared() const { return X * X + Y * Y + Z * Z; }
        bool IsZero() const { return X == 0.0f && Y == 0.0f && Z == 0.0f; }
        bool operator==(const InputVector&) const = default;
    };

    // What the keyboard, the mouse and the gamepads did, frame by frame (pure: SDL's events are fed in by Application). A key keeps
    // whether it is down now and whether it went down / up since the frame before: Unreal's IsInputKeyDown / WasInputKeyJustPressed /
    // WasInputKeyJustReleased. Edges come from the events, not from comparing two snapshots, so a key pressed and released between two
    // frames (a quick tap at a low frame rate) still reads as pressed and released in the next frame (and not as down).
    class InputDeviceState
    {
    public:
        static constexpr int kMaxGamepads = 8;
        static constexpr int kAnyGamepad = -1;

        // A keyboard key or mouse button (from the events); a gamepad key goes through OnGamepadButton.
        void OnKey(Key key, bool down);
        // Mouse motion in pixels (X right, Y down, as SDL reports it) and wheel notches (positive away from you).
        void OnMouseMotion(float dx, float dy);
        void OnMouseWheel(float notches);

        // A gamepad in a slot (0 = the first one plugged in, the first player's); its id is the backend's (SDL_JoystickID).
        void OnGamepadConnected(int slot, uint32_t id);
        void OnGamepadDisconnected(int slot); // its held buttons read as released in the next frame
        void OnGamepadButton(int slot, Key button, bool down);
        // An axis as SDL reports it, -1..1 (Y down positive for the sticks) or 0..1 (triggers); stored with up positive.
        void OnGamepadAxis(int slot, Key axis, float value);

        // Starts the next frame: the edges and the mouse motion gathered since the last call become this frame's.
        void BeginFrame();
        // Everything up (the window lost focus, Play stopped): held keys read as released in the next frame; mouse motion is dropped.
        void ReleaseAll();

        // Down now -- or pressed during this frame and already let go (a tap shorter than a frame). Gamepad keys: `gamepad` is a slot,
        // or kAnyGamepad (any connected pad).
        bool IsDown(Key key, int gamepad = kAnyGamepad) const;
        bool WasPressed(Key key, int gamepad = kAnyGamepad) const;
        bool WasReleased(Key key, int gamepad = kAnyGamepad) const;
        // The key's value: 1 / 0 for a button, the axis for an axis (gamepad sticks -1..1 with up and right positive, triggers 0..1,
        // MouseX / MouseY the pixels moved this frame with up positive, MouseWheel the notches), X and Y for MouseXY and the sticks.
        // With kAnyGamepad, the pad whose value is largest.
        InputVector GetValue(Key key, int gamepad = kAnyGamepad) const;

        // The first key pressed this frame (keyboard, mouse buttons, gamepad buttons; axes only past half way, > 0.5), Key::None if none:
        // what a "press a key" rebinding prompt waits for.
        Key FirstPressedKey() const;

        bool IsGamepadConnected(int slot) const { return slot >= 0 && slot < kMaxGamepads && m_Gamepads[slot].Connected; }
        uint32_t GamepadId(int slot) const { return IsGamepadConnected(slot) ? m_Gamepads[slot].Id : 0; }
        // The slot of the pad with this id, or a free slot (-1 when all are taken) -- for connecting.
        int FindGamepadSlot(uint32_t id) const;
        int FreeGamepadSlot() const;

        InputVector GetFrameMouseDelta() const { return { m_FrameMouse.X, m_FrameMouse.Y, 0.0f }; } // pixels, Y down

        // Adds another state's current frame to this one (call after both had BeginFrame): keys down / pressed / released if either
        // has them, gamepads connected if either has them, axes the larger, mouse motion summed. What the game sees is built so each
        // frame -- the real devices for what the game may have (the editor: keys while the viewport is focused, the mouse while the
        // cursor is over it) plus the injected input (MCP's inject_input).
        void MergeFrame(const InputDeviceState& other, bool keyboard, bool mouse, bool gamepads);
        float GetFrameWheel() const { return m_FrameWheel; }

    private:
        struct KeySlot
        {
            bool Down = false;
            uint8_t PendingPresses = 0;
            uint8_t PendingReleases = 0;
            bool Pressed = false;  // this frame
            bool Released = false; // this frame

            void Set(bool down);
            void Advance();
        };
        struct Gamepad
        {
            bool Connected = false;
            uint32_t Id = 0;
            std::array<KeySlot, kGamepadKeyCount> Buttons{};
            std::array<float, 6> Axes{}; // up positive for the sticks
            std::array<KeySlot, 6> AxisAsButton{}; // an axis past half way, for FirstPressedKey
        };

        const KeySlot* Slot(Key key, int gamepad) const;
        template <typename Test> bool AnyPad(Key key, int gamepad, Test test) const;

        std::array<KeySlot, kKeyboardMouseKeyCount> m_KeyboardMouse{};
        std::array<Gamepad, kMaxGamepads> m_Gamepads{};
        InputVector m_PendingMouse;
        InputVector m_FrameMouse;
        float m_PendingWheel = 0.0f;
        float m_FrameWheel = 0.0f;
    };
}

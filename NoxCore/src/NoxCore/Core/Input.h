#pragma once

#include <cstdint>
#include <string>
#include <utility>

#include <glm/glm.hpp>

#include "NoxCore/Input/InputDeviceState.h"
#include "NoxCore/Input/Key.h"

namespace Nox
{
    // The keyboard, the mouse and the gamepads (Input N4, 2026-12). Keys are Nox::Key (NoxCore/Input/Key.h: HID codes for the keyboard,
    // the mouse's and gamepads' keys after them) -- no SDL type in this API. Application feeds SDL's events into a device state
    // (NoxCore/Input/InputDeviceState.h) and starts each frame with BeginFrame, so a key has edges: pressed this frame, released this
    // frame, not only down.
    //
    // Two views:
    //   - the real devices (IsKeyDown, WasKeyPressed, ...): the editor's own camera, gizmos and shortcuts;
    //   - the game's (IsGameKeyDown, GetGameDevices, ...): the real devices while the game may have them (SetGameInputEnabled: the
    //     editor gives the keys while the viewport is focused, the mouse while the cursor is over it), plus injected input (MCP's
    //     inject_input). C# scripts and input actions (InputSystem) read this one.
    class Input
    {
    public:
        // ---- The real devices --------------------------------------------------------------------------------------------------
        // Gamepad keys: any connected pad.
        static bool IsKeyDown(Key key) { return s_Devices.IsDown(key); }
        static bool WasKeyPressed(Key key) { return s_Devices.WasPressed(key); }
        static bool WasKeyReleased(Key key) { return s_Devices.WasReleased(key); }
        static const InputDeviceState& GetDevices() { return s_Devices; }

        static glm::vec2 GetMousePosition();
        static float GetMouseX();
        static float GetMouseY();

        // Restores the cursor to a remembered position (the editor camera's fly mode: back to wherever it was hidden from, once
        // it's shown again). The hiding itself goes through ImGui's own cursor state (ImGui::SetMouseCursor(..._None)), not a raw
        // SDL call: ImGui's SDL backend re-asserts the cursor every frame in ImGui_ImplSDL3_NewFrame regardless, so telling it
        // what to do is the only way that doesn't race it.
        static void WarpMouseInWindow(float x, float y);

        // True relative mouse capture (SDL_SetWindowRelativeMouseMode): grabs the OS cursor to this window and stops it
        // moving at all, unlike the ImGui-cursor-hide trick above, which only hides the cursor's icon while the real OS
        // cursor keeps moving underneath -- letting it wander onto, and click, other panels while the camera flies. The
        // editor camera enables this only while actually flying (RMB + WASD), and reads motion through
        // GetRelativeMouseDelta while it is on, never through GetMousePosition (which SDL does not keep moving in this mode).
        // Leaving it puts the cursor back where it was when it was entered (Unreal's viewport too): SDL would leave it where its
        // virtual position had wandered to meanwhile.
        static void SetRelativeMouseMode(bool enabled);
        static bool IsRelativeMouseMode();
        static glm::vec2 GetRelativeMouseDelta();

        // ---- Fed by Application (SDL's events) ----------------------------------------------------------------------------------
        static void OnKeyEvent(Key key, bool down) { s_Devices.OnKey(key, down); }
        static void OnMouseButtonEvent(int button, bool down); // SDL's numbering: 1 left, 2 middle, 3 right, 4 X1, 5 X2
        static void AddMouseMotion(float dx, float dy)
        {
            s_PendingMouseDelta += glm::vec2(dx, dy);
            s_Devices.OnMouseMotion(dx, dy);
        }
        static void AddMouseWheel(float dy)
        {
            s_PendingScroll += dy;
            s_Devices.OnMouseWheel(dy);
        }
        // Gamepads (SDL_EVENT_GAMEPAD_*; ids are SDL_JoystickID): a pad takes the first free slot (slot 0 is the first player's).
        static void OnGamepadAdded(uint32_t id);
        static void OnGamepadRemoved(uint32_t id);
        static void OnGamepadButtonEvent(uint32_t id, int sdlButton, bool down);
        static void OnGamepadAxisEvent(uint32_t id, int sdlAxis, int16_t value);
        // The window lost focus: everything held is let go (released next frame).
        static void OnFocusLost();
        // Starts a frame: the edges and motion since the last frame become this frame's (both views).
        static void BeginFrame();

        // The game scripts' mouse (C# Input.MouseDelta / ScrollDelta): what the window's events moved during the last frame, in pixels
        // (the wheel in notches). A sum of its own, not SDL's relative state: the editor camera drains that one (GetRelativeMouseDelta),
        // and neither may take the other's motion.
        static glm::vec2 GetFrameMouseDelta() { return s_FrameMouseDelta; }
        static float GetFrameScroll() { return s_FrameScroll; }

        // ---- The game's view ---------------------------------------------------------------------------------------------------
        // What game scripts may read. The editor turns them off while the viewport is not the target (a click in another panel
        // must not shoot); a standalone game leaves them on. Gamepads count as keys.
        static void SetGameInputEnabled(bool keys, bool mouse) { s_GameKeysEnabled = keys; s_GameMouseEnabled = mouse; }
        static bool GameKeysEnabled() { return s_GameKeysEnabled; }
        static bool GameMouseEnabled() { return s_GameMouseEnabled; }

        // Automation input (the editor's MCP inject_input; Unreal's automation input): keys and mouse buttons held as if pressed, and
        // mouse motion / wheel notches, seen by the game only -- the editor's own camera, gizmos and panels read the real devices. Not
        // gated by SetGameInputEnabled: an agent drives the game while the editor window is not the one in front. Keys and buttons count
        // from the next frame (as a real key does); motion in this frame. Whoever injects releases what it holds (ClearInjected lets go
        // of everything: leaving Play, the MCP server stopping). Keyboard and mouse keys only (no virtual gamepad yet).
        static void SetInjectedKey(Key key, bool down);
        static void SetInjectedMouseButton(int button, bool down); // 1 left, 2 middle, 3 right, 4 X1, 5 X2 (C# MouseButton)
        // (motion and wheel: this frame for MouseDelta / ScrollDelta and the game's UI, the next one for input actions)
        static void AddInjectedMouseMotion(float dx, float dy)
        {
            s_InjectedFrameMouseDelta += glm::vec2(dx, dy);
            s_Injected.OnMouseMotion(dx, dy);
        }
        static void AddInjectedScroll(float dy)
        {
            s_InjectedFrameScroll += dy;
            s_Injected.OnMouseWheel(dy);
        }
        // An injected cursor: the game's view has its cursor there (0..1 from the top-left corner, as SetGameCursor) instead of where
        // the real mouse is -- for C# Input.MousePosition and the game's UI documents (GameUIManager::DispatchInjectedInput), whose
        // real pointer events are left out meanwhile. While held nothing else moves it; after ReleaseInjectedCursor it stays until
        // the real mouse moves over the view, so a click that comes later still lands there.
        static void SetInjectedCursor(const glm::vec2& normalized);
        static void ReleaseInjectedCursor() { s_InjectedCursorHeld = false; }
        static bool HasInjectedCursor() { return s_InjectedCursorActive; }
        // Typed text for the focused field of the game's UI documents (they take it at the start of the scene's update).
        static void AddInjectedText(const std::string& utf8) { s_InjectedText += utf8; }
        static std::string TakeInjectedText() { return std::exchange(s_InjectedText, std::string()); }
        static const InputDeviceState& GetInjectedDevices() { return s_Injected; }
        static float GetInjectedScroll() { return s_InjectedFrameScroll; }
        static void ClearInjected();

        // The game draws a cursor of its own (C# Input.CursorVisible = false): the system's is hidden over the game's view. The
        // runtime and the editor's Play ask each frame; the end of the game shows it again. Not a lock: the cursor keeps moving.
        static void SetGameCursorVisible(bool visible) { s_GameCursorVisible = visible; }
        static bool IsGameCursorVisible() { return s_GameCursorVisible; }

        // The game's devices this frame (what input actions evaluate): see the class comment.
        static const InputDeviceState& GetGameDevices() { return s_GameDevices; }
        static bool IsGameKeyDown(Key key) { return s_GameDevices.IsDown(key); }
        static bool WasGameKeyPressed(Key key) { return s_GameDevices.WasPressed(key); }
        static bool WasGameKeyReleased(Key key) { return s_GameDevices.WasReleased(key); }
        static bool IsGameMouseButtonDown(int button) { return IsGameKeyDown(MouseButtonKey(button)); }
        // The C# key from its number: Key::None for a number that names no key.
        static Key KeyFromCode(int32_t code)
        {
            const Key key = static_cast<Key>(static_cast<uint16_t>(code));
            return code > 0 && code < 0x10000 && IsKnownKey(key) ? key : Key::None;
        }
        static Key MouseButtonKey(int button) // 1..5 -> MouseLeft..MouseX2
        {
            return button >= 1 && button <= 5 ? static_cast<Key>(static_cast<int>(Key::MouseLeft) + button - 1) : Key::None;
        }

        // The game view's cursor (C# Input.MousePosition): where the mouse is over the view the game draws into -- 0..1 from its
        // top-left corner (the editor's viewport, NoxRuntime's window) -- and whether it is over it. Set every frame by whoever shows the
        // game (EditorLayer, RuntimeLayer). While the cursor is locked (relative mode) it stays where it was locked.
        static void SetGameCursor(const glm::vec2& normalized, bool inView);
        static glm::vec2 GetGameCursor() { return s_InjectedCursorActive ? s_InjectedCursor : s_GameCursor; }
        static bool GameCursorInView() { return s_InjectedCursorActive || (s_GameCursorInView && s_GameMouseEnabled); }
        static glm::vec2 GetGameMouseDelta() { return (s_GameMouseEnabled ? s_FrameMouseDelta : glm::vec2(0.0f)) + s_InjectedFrameMouseDelta; }
        static float GetGameScroll() { return (s_GameMouseEnabled ? s_FrameScroll : 0.0f) + s_InjectedFrameScroll; }

    private:
        static inline InputDeviceState s_Devices;     // the real devices
        static inline InputDeviceState s_Injected;    // MCP's held keys and buttons
        static inline InputDeviceState s_GameDevices; // the game's view, rebuilt in BeginFrame
        static inline bool s_GameKeysEnabled = true;
        static inline bool s_GameMouseEnabled = true;
        static inline bool s_GameCursorVisible = true;
        static inline glm::vec2 s_GameCursor{ 0.5f };
        static inline bool s_GameCursorInView = false;
        static inline bool s_InjectedCursorActive = false;
        static inline bool s_InjectedCursorHeld = false;
        static inline glm::vec2 s_InjectedCursor{ 0.5f };
        static inline glm::vec2 s_InjectedCursorRealMouse{ 0.5f }; // where the real mouse was while it was held
        static inline std::string s_InjectedText;
        static inline glm::vec2 s_RelativeModeStart{ 0.0f };
        static inline glm::vec2 s_PendingMouseDelta{ 0.0f };
        static inline glm::vec2 s_FrameMouseDelta{ 0.0f };
        static inline float s_PendingScroll = 0.0f;
        static inline float s_FrameScroll = 0.0f;
        static inline glm::vec2 s_InjectedFrameMouseDelta{ 0.0f };
        static inline float s_InjectedFrameScroll = 0.0f;
    };
}

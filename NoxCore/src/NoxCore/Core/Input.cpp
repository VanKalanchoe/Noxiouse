#include "Input.h"

#include <algorithm>
#include <array>

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include "NoxCore/Core/Application.h"
#include "NoxCore/Core/Log.h"

namespace Nox
{
    namespace
    {
        // The opened pads by slot (InputDeviceState's slots): closed when they are unplugged.
        std::array<SDL_Gamepad*, InputDeviceState::kMaxGamepads> s_Gamepads{};
    }

    void Input::OnMouseButtonEvent(int button, bool down)
    {
        const Key key = MouseButtonKey(button);
        if (key != Key::None)
            s_Devices.OnKey(key, down);
    }

    void Input::OnGamepadAdded(uint32_t id)
    {
        if (s_Devices.FindGamepadSlot(id) >= 0)
            return; // (SDL also reports the pads that were there at start)
        const int slot = s_Devices.FreeGamepadSlot();
        if (slot < 0)
        {
            NOX_CORE_WARN("Input: gamepad {} ignored -- {} are connected already", id, InputDeviceState::kMaxGamepads);
            return;
        }
        SDL_Gamepad* pad = SDL_OpenGamepad(static_cast<SDL_JoystickID>(id));
        if (!pad)
        {
            NOX_CORE_WARN("Input: gamepad {} could not be opened: {}", id, SDL_GetError());
            return;
        }
        s_Gamepads[slot] = pad;
        s_Devices.OnGamepadConnected(slot, id);
        const char* name = SDL_GetGamepadName(pad);
        NOX_CORE_INFO("Input: gamepad connected in slot {}: {}", slot, name ? name : "(no name)");
    }

    void Input::OnGamepadRemoved(uint32_t id)
    {
        const int slot = s_Devices.FindGamepadSlot(id);
        if (slot < 0)
            return;
        if (s_Gamepads[slot])
            SDL_CloseGamepad(s_Gamepads[slot]);
        s_Gamepads[slot] = nullptr;
        s_Devices.OnGamepadDisconnected(slot);
        NOX_CORE_INFO("Input: gamepad in slot {} disconnected", slot);
    }

    void Input::OnGamepadButtonEvent(uint32_t id, int sdlButton, bool down)
    {
        const int slot = s_Devices.FindGamepadSlot(id);
        if (slot >= 0 && sdlButton >= 0)
            s_Devices.OnGamepadButton(slot, static_cast<Key>(kGamepadKeyFirst + sdlButton), down);
    }

    void Input::OnGamepadAxisEvent(uint32_t id, int sdlAxis, int16_t value)
    {
        const int slot = s_Devices.FindGamepadSlot(id);
        if (slot < 0 || sdlAxis < 0 || sdlAxis >= 6)
            return;
        // Sticks -32768..32767, triggers 0..32767 (SDL3).
        const float normalized = std::clamp(static_cast<float>(value) / 32767.0f, -1.0f, 1.0f);
        s_Devices.OnGamepadAxis(slot, static_cast<Key>(static_cast<int>(Key::GamepadLeftX) + sdlAxis), normalized);
    }

    void Input::OnFocusLost()
    {
        s_Devices.ReleaseAll();
    }

    void Input::BeginFrame()
    {
        s_Devices.BeginFrame();
        s_Injected.BeginFrame();
        s_GameDevices = InputDeviceState{};
        s_GameDevices.MergeFrame(s_Devices, s_GameKeysEnabled, s_GameMouseEnabled, s_GameKeysEnabled);
        s_GameDevices.MergeFrame(s_Injected, true, true, true);

        s_FrameMouseDelta = s_PendingMouseDelta;
        s_FrameScroll = s_PendingScroll;
        s_PendingMouseDelta = glm::vec2(0.0f);
        s_PendingScroll = 0.0f;
        s_InjectedFrameMouseDelta = glm::vec2(0.0f);
        s_InjectedFrameScroll = 0.0f;
    }

    void Input::SetInjectedKey(Key key, bool down)
    {
        const KeyDevice device = GetKeyDevice(key);
        if (device == KeyDevice::Keyboard || device == KeyDevice::Mouse)
            s_Injected.OnKey(key, down);
    }

    void Input::SetInjectedMouseButton(int button, bool down)
    {
        const Key key = MouseButtonKey(button);
        if (key != Key::None)
            s_Injected.OnKey(key, down);
    }

    void Input::SetInjectedCursor(const glm::vec2& normalized)
    {
        s_InjectedCursor = normalized;
        s_InjectedCursorActive = true;
        s_InjectedCursorHeld = true;
        s_InjectedCursorRealMouse = s_GameCursor;
    }

    void Input::SetGameCursor(const glm::vec2& normalized, bool inView)
    {
        s_GameCursor = normalized;
        s_GameCursorInView = inView;
        if (!s_InjectedCursorActive)
            return;
        // The person at the machine takes the mouse back by moving it over the view: more than a jitter (about 5 pixels).
        if (s_InjectedCursorHeld || !inView)
            s_InjectedCursorRealMouse = normalized;
        else if (glm::length(normalized - s_InjectedCursorRealMouse) > 0.004f)
            s_InjectedCursorActive = false;
    }

    void Input::ClearInjected()
    {
        s_Injected.ReleaseAll();
        s_InjectedCursorActive = false;
        s_InjectedCursorHeld = false;
        s_InjectedText.clear();
        s_InjectedFrameMouseDelta = glm::vec2(0.0f);
        s_InjectedFrameScroll = 0.0f;
    }

    glm::vec2 Input::GetMousePosition()
    {
        float x = 0.0f, y = 0.0f;
        SDL_GetMouseState(&x, &y);
        return { x, y };
    }

    float Input::GetMouseX()
    {
        return GetMousePosition().x;
    }

    float Input::GetMouseY()
    {
        return GetMousePosition().y;
    }

    void Input::WarpMouseInWindow(float x, float y)
    {
        if (SDL_Window* window = SDL_GetMouseFocus())
            SDL_WarpMouseInWindow(window, x, y);
    }

    void Input::SetRelativeMouseMode(bool enabled)
    {
        // Not SDL_GetMouseFocus(): that returns null unless the OS considers this window "mouse-focused" right
        // now, which is not guaranteed true on the very frame a fly session starts (the frame of the RMB press
        // itself) -- silently no-opping the whole call. The app's own window handle is always valid.
        const std::shared_ptr<Window> appWindow = Application::Get().getWindow(); // (none on a headless server)
        SDL_Window* window = appWindow ? appWindow->getHandle() : nullptr;
        if (!window || SDL_GetWindowRelativeMouseMode(window) == enabled)
            return;
        if (enabled)
            s_RelativeModeStart = GetMousePosition();
        SDL_SetWindowRelativeMouseMode(window, enabled);
        if (!enabled && SDL_GetKeyboardFocus() == window) // (never moved while the person works in another window)
            SDL_WarpMouseInWindow(window, s_RelativeModeStart.x, s_RelativeModeStart.y);
    }

    bool Input::IsRelativeMouseMode()
    {
        const std::shared_ptr<Window> appWindow = Application::Get().getWindow();
        SDL_Window* window = appWindow ? appWindow->getHandle() : nullptr;
        return window && SDL_GetWindowRelativeMouseMode(window);
    }

    glm::vec2 Input::GetRelativeMouseDelta()
    {
        float dx = 0.0f, dy = 0.0f;
        SDL_GetRelativeMouseState(&dx, &dy);
        return { dx, dy };
    }
}

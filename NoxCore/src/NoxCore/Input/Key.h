#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace Nox
{
    // Every input the engine knows, keyboard, mouse and gamepad alike (Unreal's FKey): what Input asks about, what an input mapping
    // binds to an action and what a player rebinds. Keyboard keys are USB HID usage codes -- the key's place on the keyboard, not the
    // letter printed on it (W is the key left of E on QWERTY, AZERTY and QWERTZ alike) -- which are also SDL's scancodes; KeyDisplayName
    // gives the letter the player's layout prints on it. Mouse keys start at 0x200, gamepad buttons at 0x300 (SDL_GamepadButton + 0x300)
    // and gamepad axes at 0x340 (SDL_GamepadAxis + 0x340). The values are saved (input mapping contexts, player bindings) and are the C#
    // KeyCode's: never renumber one.
    //
    // NOX_KEY_LIST(NOX_KEY_X): NOX_KEY_X(Name, Value, Kind) -- Kind: Button (down / up), Axis1D (a value: a trigger, a stick's X, the wheel) or Axis2D.
#define NOX_KEY_LIST(NOX_KEY_X)                                                                                                                \
    NOX_KEY_X(None, 0, Button)                                                                                                                 \
    NOX_KEY_X(A, 4, Button) NOX_KEY_X(B, 5, Button) NOX_KEY_X(C, 6, Button) NOX_KEY_X(D, 7, Button) NOX_KEY_X(E, 8, Button) NOX_KEY_X(F, 9, Button) NOX_KEY_X(G, 10, Button)                  \
    NOX_KEY_X(H, 11, Button) NOX_KEY_X(I, 12, Button) NOX_KEY_X(J, 13, Button) NOX_KEY_X(K, 14, Button) NOX_KEY_X(L, 15, Button) NOX_KEY_X(M, 16, Button) NOX_KEY_X(N, 17, Button)            \
    NOX_KEY_X(O, 18, Button) NOX_KEY_X(P, 19, Button) NOX_KEY_X(Q, 20, Button) NOX_KEY_X(R, 21, Button) NOX_KEY_X(S, 22, Button) NOX_KEY_X(T, 23, Button) NOX_KEY_X(U, 24, Button)            \
    NOX_KEY_X(V, 25, Button) NOX_KEY_X(W, 26, Button) NOX_KEY_X(X, 27, Button) NOX_KEY_X(Y, 28, Button) NOX_KEY_X(Z, 29, Button)                                              \
    NOX_KEY_X(Alpha1, 30, Button) NOX_KEY_X(Alpha2, 31, Button) NOX_KEY_X(Alpha3, 32, Button) NOX_KEY_X(Alpha4, 33, Button) NOX_KEY_X(Alpha5, 34, Button)                     \
    NOX_KEY_X(Alpha6, 35, Button) NOX_KEY_X(Alpha7, 36, Button) NOX_KEY_X(Alpha8, 37, Button) NOX_KEY_X(Alpha9, 38, Button) NOX_KEY_X(Alpha0, 39, Button)                     \
    NOX_KEY_X(Return, 40, Button) NOX_KEY_X(Escape, 41, Button) NOX_KEY_X(Backspace, 42, Button) NOX_KEY_X(Tab, 43, Button) NOX_KEY_X(Space, 44, Button)                      \
    NOX_KEY_X(Minus, 45, Button) NOX_KEY_X(Equals, 46, Button) NOX_KEY_X(LeftBracket, 47, Button) NOX_KEY_X(RightBracket, 48, Button) NOX_KEY_X(Backslash, 49, Button)        \
    NOX_KEY_X(NonUSHash, 50, Button) NOX_KEY_X(Semicolon, 51, Button) NOX_KEY_X(Apostrophe, 52, Button) NOX_KEY_X(Grave, 53, Button) NOX_KEY_X(Comma, 54, Button)             \
    NOX_KEY_X(Period, 55, Button) NOX_KEY_X(Slash, 56, Button) NOX_KEY_X(CapsLock, 57, Button)                                                                 \
    NOX_KEY_X(F1, 58, Button) NOX_KEY_X(F2, 59, Button) NOX_KEY_X(F3, 60, Button) NOX_KEY_X(F4, 61, Button) NOX_KEY_X(F5, 62, Button) NOX_KEY_X(F6, 63, Button)                       \
    NOX_KEY_X(F7, 64, Button) NOX_KEY_X(F8, 65, Button) NOX_KEY_X(F9, 66, Button) NOX_KEY_X(F10, 67, Button) NOX_KEY_X(F11, 68, Button) NOX_KEY_X(F12, 69, Button)                    \
    NOX_KEY_X(PrintScreen, 70, Button) NOX_KEY_X(ScrollLock, 71, Button) NOX_KEY_X(Pause, 72, Button) NOX_KEY_X(Insert, 73, Button) NOX_KEY_X(Home, 74, Button)               \
    NOX_KEY_X(PageUp, 75, Button) NOX_KEY_X(Delete, 76, Button) NOX_KEY_X(End, 77, Button) NOX_KEY_X(PageDown, 78, Button)                                            \
    NOX_KEY_X(Right, 79, Button) NOX_KEY_X(Left, 80, Button) NOX_KEY_X(Down, 81, Button) NOX_KEY_X(Up, 82, Button)                                                    \
    NOX_KEY_X(NumLock, 83, Button) NOX_KEY_X(KeypadDivide, 84, Button) NOX_KEY_X(KeypadMultiply, 85, Button) NOX_KEY_X(KeypadMinus, 86, Button)                       \
    NOX_KEY_X(KeypadPlus, 87, Button) NOX_KEY_X(KeypadEnter, 88, Button) NOX_KEY_X(Keypad1, 89, Button) NOX_KEY_X(Keypad2, 90, Button) NOX_KEY_X(Keypad3, 91, Button)         \
    NOX_KEY_X(Keypad4, 92, Button) NOX_KEY_X(Keypad5, 93, Button) NOX_KEY_X(Keypad6, 94, Button) NOX_KEY_X(Keypad7, 95, Button) NOX_KEY_X(Keypad8, 96, Button)                \
    NOX_KEY_X(Keypad9, 97, Button) NOX_KEY_X(Keypad0, 98, Button) NOX_KEY_X(KeypadPeriod, 99, Button) NOX_KEY_X(NonUSBackslash, 100, Button)                          \
    NOX_KEY_X(Application, 101, Button) NOX_KEY_X(KeypadEquals, 103, Button)                                                                           \
    NOX_KEY_X(F13, 104, Button) NOX_KEY_X(F14, 105, Button) NOX_KEY_X(F15, 106, Button) NOX_KEY_X(F16, 107, Button) NOX_KEY_X(F17, 108, Button) NOX_KEY_X(F18, 109, Button)           \
    NOX_KEY_X(F19, 110, Button) NOX_KEY_X(F20, 111, Button) NOX_KEY_X(F21, 112, Button) NOX_KEY_X(F22, 113, Button) NOX_KEY_X(F23, 114, Button) NOX_KEY_X(F24, 115, Button)           \
    NOX_KEY_X(LeftControl, 224, Button) NOX_KEY_X(LeftShift, 225, Button) NOX_KEY_X(LeftAlt, 226, Button) NOX_KEY_X(LeftGui, 227, Button)                             \
    NOX_KEY_X(RightControl, 228, Button) NOX_KEY_X(RightShift, 229, Button) NOX_KEY_X(RightAlt, 230, Button) NOX_KEY_X(RightGui, 231, Button)                         \
    NOX_KEY_X(MouseLeft, 0x201, Button) NOX_KEY_X(MouseMiddle, 0x202, Button) NOX_KEY_X(MouseRight, 0x203, Button) NOX_KEY_X(MouseX1, 0x204, Button)                  \
    NOX_KEY_X(MouseX2, 0x205, Button)                                                                                                          \
    NOX_KEY_X(MouseX, 0x210, Axis1D) NOX_KEY_X(MouseY, 0x211, Axis1D) NOX_KEY_X(MouseWheel, 0x212, Axis1D) NOX_KEY_X(MouseXY, 0x213, Axis2D)                          \
    NOX_KEY_X(GamepadSouth, 0x300, Button) NOX_KEY_X(GamepadEast, 0x301, Button) NOX_KEY_X(GamepadWest, 0x302, Button) NOX_KEY_X(GamepadNorth, 0x303, Button)         \
    NOX_KEY_X(GamepadBack, 0x304, Button) NOX_KEY_X(GamepadGuide, 0x305, Button) NOX_KEY_X(GamepadStart, 0x306, Button)                                       \
    NOX_KEY_X(GamepadLeftStickButton, 0x307, Button) NOX_KEY_X(GamepadRightStickButton, 0x308, Button)                                                \
    NOX_KEY_X(GamepadLeftShoulder, 0x309, Button) NOX_KEY_X(GamepadRightShoulder, 0x30A, Button)                                                      \
    NOX_KEY_X(GamepadDpadUp, 0x30B, Button) NOX_KEY_X(GamepadDpadDown, 0x30C, Button) NOX_KEY_X(GamepadDpadLeft, 0x30D, Button)                               \
    NOX_KEY_X(GamepadDpadRight, 0x30E, Button) NOX_KEY_X(GamepadMisc1, 0x30F, Button) NOX_KEY_X(GamepadRightPaddle1, 0x310, Button)                           \
    NOX_KEY_X(GamepadLeftPaddle1, 0x311, Button) NOX_KEY_X(GamepadRightPaddle2, 0x312, Button) NOX_KEY_X(GamepadLeftPaddle2, 0x313, Button)                   \
    NOX_KEY_X(GamepadTouchpad, 0x314, Button)                                                                                                  \
    NOX_KEY_X(GamepadLeftX, 0x340, Axis1D) NOX_KEY_X(GamepadLeftY, 0x341, Axis1D) NOX_KEY_X(GamepadRightX, 0x342, Axis1D) NOX_KEY_X(GamepadRightY, 0x343, Axis1D)     \
    NOX_KEY_X(GamepadLeftTrigger, 0x344, Axis1D) NOX_KEY_X(GamepadRightTrigger, 0x345, Axis1D)                                                        \
    NOX_KEY_X(GamepadLeftStick, 0x350, Axis2D) NOX_KEY_X(GamepadRightStick, 0x351, Axis2D)

    enum class Key : uint16_t
    {
#define NOX_KEY_ENUM(name, value, kind) name = value,
        NOX_KEY_LIST(NOX_KEY_ENUM)
#undef NOX_KEY_ENUM
    };

    enum class KeyKind : uint8_t
    {
        Button, // down or up (value 1 or 0)
        Axis1D, // one value: a trigger 0..1, a stick axis -1..1 (up and right positive), mouse motion in pixels this frame, the wheel in notches
        Axis2D, // two values: a stick (X right, Y up), the mouse's motion (X right, Y up)
    };

    enum class KeyDevice : uint8_t
    {
        None,
        Keyboard,
        Mouse,
        Gamepad,
    };

    // The slots a device state keeps: keyboard 0..0x1FF, mouse 0x200..0x21F (in one table), gamepad 0x300..0x35F.
    inline constexpr uint16_t kKeyboardMouseKeyCount = 0x220;
    inline constexpr uint16_t kGamepadKeyFirst = 0x300;
    inline constexpr uint16_t kGamepadKeyCount = 0x60;

    // False for a value that names no key above (a number read from a file or a script).
    bool IsKnownKey(Key key);
    KeyKind GetKeyKind(Key key);
    KeyDevice GetKeyDevice(Key key);
    inline bool IsGamepadKey(Key key) { return GetKeyDevice(key) == KeyDevice::Gamepad; }

    // The key's name as it is saved and as scripts and tools write it ("W", "LeftShift", "GamepadSouth", "MouseXY"); "None" for an
    // unknown value. KeyFromName takes those names case-insensitively, plus SDL's own names for keyboard keys ("Left Shift", "Return",
    // "Keypad 7") and the old short names the MCP tools took ("Ctrl", "Shift", "Alt", "Enter", "Esc", "LeftMouse").
    std::string_view KeyName(Key key);
    // Every key above, in the list's order (keyboard, mouse, gamepad).
    std::span<const Key> AllKeys();
    std::optional<Key> KeyFromName(std::string_view name);

    // What to show a player for the key (a settings menu, a "Press E" prompt): for a letter or symbol key the character the current
    // keyboard layout puts on it ("Z" for the W key on AZERTY), else an English name ("Left Shift", "Mouse Right", "Gamepad South (A)").
    // Needs SDL's keyboard (InputKeyNames.cpp); KeyDefaultDisplayName is the layout-free part (QWERTY letters).
    std::string KeyDisplayName(Key key);
    std::string KeyDefaultDisplayName(Key key);
}

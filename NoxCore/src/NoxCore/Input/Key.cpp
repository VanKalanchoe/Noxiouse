#include "Key.h"

#include <array>
#include <cctype>

namespace Nox
{
    namespace
    {
        struct KeyInfo
        {
            Key Value;
            std::string_view Name;
            KeyKind Kind;
        };

        constexpr KeyInfo kKeys[] = {
#define NOX_KEY_INFO(name, value, kind) { Key::name, #name, KeyKind::kind },
            NOX_KEY_LIST(NOX_KEY_INFO)
#undef NOX_KEY_INFO
        };

        constexpr Key kAllKeys[] = {
#define NOX_KEY_VALUE(name, value, kind) Key::name,
            NOX_KEY_LIST(NOX_KEY_VALUE)
#undef NOX_KEY_VALUE
        };

        const KeyInfo* Find(Key key)
        {
            for (const KeyInfo& info : kKeys)
                if (info.Value == key)
                    return &info;
            return nullptr;
        }

        bool EqualsNoCase(std::string_view a, std::string_view b)
        {
            if (a.size() != b.size())
                return false;
            for (size_t i = 0; i < a.size(); ++i)
                if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                    return false;
            return true;
        }

        // Without spaces, dashes and underscores ("Left Shift" -> "LeftShift", "keypad_7" -> "keypad7").
        std::string Squeezed(std::string_view text)
        {
            std::string out;
            for (char c : text)
                if (c != ' ' && c != '_' && c != '-')
                    out += c;
            return out;
        }

        struct Alias
        {
            std::string_view From;
            Key To;
        };
        // SDL's key names that differ from ours (SDL_GetScancodeName), and the short names the MCP tools took before.
        constexpr Alias kAliases[] = {
            { "1", Key::Alpha1 }, { "2", Key::Alpha2 }, { "3", Key::Alpha3 }, { "4", Key::Alpha4 }, { "5", Key::Alpha5 },
            { "6", Key::Alpha6 }, { "7", Key::Alpha7 }, { "8", Key::Alpha8 }, { "9", Key::Alpha9 }, { "0", Key::Alpha0 },
            { "Enter", Key::Return }, { "Esc", Key::Escape }, { "Ctrl", Key::LeftControl }, { "Control", Key::LeftControl },
            { "LCtrl", Key::LeftControl }, { "RCtrl", Key::RightControl }, { "LeftCtrl", Key::LeftControl }, { "RightCtrl", Key::RightControl },
            { "Shift", Key::LeftShift }, { "LShift", Key::LeftShift }, { "RShift", Key::RightShift },
            { "Alt", Key::LeftAlt }, { "LAlt", Key::LeftAlt }, { "RAlt", Key::RightAlt },
            { "LeftWindows", Key::LeftGui }, { "RightWindows", Key::RightGui }, { "LGui", Key::LeftGui }, { "RGui", Key::RightGui },
            { "Spacebar", Key::Space }, { "Del", Key::Delete }, { "Ins", Key::Insert }, { "PgUp", Key::PageUp }, { "PgDn", Key::PageDown },
            { "PageDn", Key::PageDown }, { "Backquote", Key::Grave }, { "Tilde", Key::Grave }, { "`", Key::Grave },
            { "LeftArrow", Key::Left }, { "RightArrow", Key::Right }, { "UpArrow", Key::Up }, { "DownArrow", Key::Down },
            { "Menu", Key::Application }, { "Keypad/", Key::KeypadDivide }, { "Keypad*", Key::KeypadMultiply },
            { "Keypad-", Key::KeypadMinus }, { "Keypad+", Key::KeypadPlus }, { "Keypad.", Key::KeypadPeriod }, { "Keypad=", Key::KeypadEquals },
            { "Numlock", Key::NumLock }, { "Numlockclear", Key::NumLock },
            { "LeftMouse", Key::MouseLeft }, { "RightMouse", Key::MouseRight }, { "MiddleMouse", Key::MouseMiddle },
            { "LMB", Key::MouseLeft }, { "RMB", Key::MouseRight }, { "MMB", Key::MouseMiddle },
            { "GamepadA", Key::GamepadSouth }, { "GamepadB", Key::GamepadEast }, { "GamepadX", Key::GamepadWest }, { "GamepadY", Key::GamepadNorth },
        };
    }

    bool IsKnownKey(Key key) { return key != Key::None && Find(key) != nullptr; }

    KeyKind GetKeyKind(Key key)
    {
        const KeyInfo* info = Find(key);
        return info ? info->Kind : KeyKind::Button;
    }

    KeyDevice GetKeyDevice(Key key)
    {
        const uint16_t value = static_cast<uint16_t>(key);
        if (!IsKnownKey(key))
            return KeyDevice::None;
        if (value < 0x200)
            return KeyDevice::Keyboard;
        if (value < kKeyboardMouseKeyCount)
            return KeyDevice::Mouse;
        return KeyDevice::Gamepad;
    }

    std::string_view KeyName(Key key)
    {
        const KeyInfo* info = Find(key);
        return info ? info->Name : std::string_view("None");
    }

    std::optional<Key> KeyFromName(std::string_view name)
    {
        if (name.empty())
            return std::nullopt;
        for (const KeyInfo& info : kKeys)
            if (EqualsNoCase(info.Name, name))
                return info.Value;
        const std::string squeezed = Squeezed(name);
        for (const KeyInfo& info : kKeys)
            if (EqualsNoCase(info.Name, squeezed))
                return info.Value;
        for (const Alias& alias : kAliases)
            if (EqualsNoCase(alias.From, name) || EqualsNoCase(alias.From, squeezed))
                return alias.To;
        // SDL's "Keypad 7" / "Keypad Enter" squeeze to our names above; "F13" etc. are ours already.
        return std::nullopt;
    }

    std::span<const Key> AllKeys() { return kAllKeys; }

    std::string KeyDefaultDisplayName(Key key)
    {
        switch (key)
        {
        case Key::Alpha0: case Key::Alpha1: case Key::Alpha2: case Key::Alpha3: case Key::Alpha4:
        case Key::Alpha5: case Key::Alpha6: case Key::Alpha7: case Key::Alpha8: case Key::Alpha9:
            return std::string(1, static_cast<char>('0' + (key == Key::Alpha0 ? 0 : static_cast<int>(key) - static_cast<int>(Key::Alpha1) + 1)));
        case Key::Return: return "Enter";
        case Key::Minus: return "-";
        case Key::Equals: return "=";
        case Key::LeftBracket: return "[";
        case Key::RightBracket: return "]";
        case Key::Backslash: return "\\";
        case Key::NonUSHash: return "#";
        case Key::Semicolon: return ";";
        case Key::Apostrophe: return "'";
        case Key::Grave: return "`";
        case Key::Comma: return ",";
        case Key::Period: return ".";
        case Key::Slash: return "/";
        case Key::NonUSBackslash: return "\\";
        case Key::LeftGui: return "Left Windows";
        case Key::RightGui: return "Right Windows";
        case Key::GamepadSouth: return "Gamepad South (A / Cross)";
        case Key::GamepadEast: return "Gamepad East (B / Circle)";
        case Key::GamepadWest: return "Gamepad West (X / Square)";
        case Key::GamepadNorth: return "Gamepad North (Y / Triangle)";
        default: break;
        }
        // "LeftShift" -> "Left Shift", "GamepadDpadUp" -> "Gamepad Dpad Up", "MouseX1" -> "Mouse X1", "F12" stays.
        const std::string_view name = KeyName(key);
        std::string out;
        for (size_t i = 0; i < name.size(); ++i)
        {
            const char c = name[i];
            const bool upper = std::isupper(static_cast<unsigned char>(c)) != 0;
            const bool prevLower = i > 0 && std::islower(static_cast<unsigned char>(name[i - 1])) != 0;
            const bool digitAfterLetter = std::isdigit(static_cast<unsigned char>(c)) != 0 && i > 0 && std::isalpha(static_cast<unsigned char>(name[i - 1])) != 0
                && !(name.size() <= 3 && name[0] == 'F'); // (F1..F24 stay together)
            if (i > 0 && ((upper && prevLower) || (digitAfterLetter && !(name.starts_with("MouseX") && name.size() == 7))))
                out += ' ';
            out += c;
        }
        return out;
    }
}

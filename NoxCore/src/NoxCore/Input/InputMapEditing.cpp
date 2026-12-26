#include "NoxCore/Input/InputMapEditing.h"

#include <algorithm>
#include <cctype>

namespace Nox
{
    namespace
    {
        InputModifier Swizzle(InputSwizzleOrder order)
        {
            InputModifier modifier;
            modifier.Type = InputModifierType::Swizzle;
            modifier.Order = order;
            return modifier;
        }

        InputModifier Negate(bool x, bool y, bool z)
        {
            InputModifier modifier;
            modifier.Type = InputModifierType::Negate;
            modifier.NegateX = x;
            modifier.NegateY = y;
            modifier.NegateZ = z;
            return modifier;
        }

        bool IsDirectionModifier(const InputModifier& modifier)
        {
            return modifier.Type == InputModifierType::Swizzle || modifier.Type == InputModifierType::Negate;
        }

        bool EqualsNoCase(std::string_view a, std::string_view b)
        {
            return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y)
            {
                return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
            });
        }

        bool StartsWithNoCase(std::string_view text, std::string_view prefix)
        {
            return text.size() >= prefix.size() && EqualsNoCase(text.substr(0, prefix.size()), prefix);
        }
    }

    std::vector<InputModifier> ModifiersForDirection(InputKeyDirection direction)
    {
        switch (direction)
        {
        case InputKeyDirection::NegativeX: return { Negate(true, false, false) };
        case InputKeyDirection::PositiveY: return { Swizzle(InputSwizzleOrder::YXZ) };
        case InputKeyDirection::NegativeY: return { Swizzle(InputSwizzleOrder::YXZ), Negate(false, true, false) };
        case InputKeyDirection::PositiveZ: return { Swizzle(InputSwizzleOrder::ZYX) };
        case InputKeyDirection::NegativeZ: return { Swizzle(InputSwizzleOrder::ZYX), Negate(false, false, true) };
        case InputKeyDirection::PositiveX:
        case InputKeyDirection::None:
        default: return {};
        }
    }

    InputKeyDirection DirectionOfModifiers(const std::vector<InputModifier>& modifiers, bool* custom)
    {
        std::vector<InputModifier> direction;
        bool other = false;
        for (const InputModifier& modifier : modifiers)
        {
            if (IsDirectionModifier(modifier))
                direction.push_back(modifier);
            else if (modifier.Type != InputModifierType::DeadZone)
                other = true;
        }
        for (InputKeyDirection candidate : { InputKeyDirection::PositiveX, InputKeyDirection::NegativeX, InputKeyDirection::PositiveY,
                                             InputKeyDirection::NegativeY, InputKeyDirection::PositiveZ, InputKeyDirection::NegativeZ })
        {
            if (ModifiersForDirection(candidate) == direction)
            {
                if (custom)
                    *custom = other;
                return candidate;
            }
        }
        if (custom)
            *custom = true;
        return InputKeyDirection::PositiveX;
    }

    std::vector<InputModifier> WithDirection(const std::vector<InputModifier>& modifiers, InputKeyDirection direction)
    {
        std::vector<InputModifier> result = ModifiersForDirection(direction);
        for (const InputModifier& modifier : modifiers)
            if (!IsDirectionModifier(modifier))
                result.push_back(modifier);
        return result;
    }

    bool KeyTakesDirection(Key key, InputValueType type)
    {
        return type != InputValueType::Bool && GetKeyKind(key) == KeyKind::Button;
    }

    InputKeyDirection DefaultDirection(Key key, InputValueType type)
    {
        if (!KeyTakesDirection(key, type))
            return InputKeyDirection::None;
        if (type == InputValueType::Axis1D)
        {
            switch (key)
            {
            case Key::S: case Key::Down: case Key::A: case Key::Left: case Key::Q: case Key::GamepadDpadDown: case Key::GamepadDpadLeft:
                return InputKeyDirection::NegativeX;
            default:
                return InputKeyDirection::PositiveX;
            }
        }
        switch (key)
        {
        case Key::W: case Key::Up: case Key::GamepadDpadUp: return InputKeyDirection::PositiveY;
        case Key::S: case Key::Down: case Key::GamepadDpadDown: return InputKeyDirection::NegativeY;
        case Key::A: case Key::Left: case Key::GamepadDpadLeft: return InputKeyDirection::NegativeX;
        case Key::D: case Key::Right: case Key::GamepadDpadRight: return InputKeyDirection::PositiveX;
        default: break;
        }
        if (type == InputValueType::Axis3D)
        {
            if (key == Key::E || key == Key::Space)
                return InputKeyDirection::PositiveZ;
            if (key == Key::Q || key == Key::LeftControl)
                return InputKeyDirection::NegativeZ;
        }
        return InputKeyDirection::PositiveY;
    }

    Key KeyToBind(Key pressed, InputValueType type)
    {
        if (type == InputValueType::Axis2D || type == InputValueType::Axis3D)
        {
            switch (pressed)
            {
            case Key::GamepadLeftX: case Key::GamepadLeftY: return Key::GamepadLeftStick;
            case Key::GamepadRightX: case Key::GamepadRightY: return Key::GamepadRightStick;
            case Key::MouseX: case Key::MouseY: return Key::MouseXY;
            default: break;
            }
        }
        return pressed;
    }

    std::vector<InputModifier> ModifiersForNewKey(Key key, InputValueType type)
    {
        std::vector<InputModifier> modifiers = ModifiersForDirection(DefaultDirection(key, type));
        switch (key)
        {
        case Key::GamepadLeftStick: case Key::GamepadRightStick:
        case Key::GamepadLeftX: case Key::GamepadLeftY: case Key::GamepadRightX: case Key::GamepadRightY:
        {
            InputModifier deadZone; // (Radial 0.2..1, the Input Mapping Context window's preset)
            if (GetKeyKind(key) == KeyKind::Axis1D)
                deadZone.DeadZone = InputDeadZoneKind::Axial;
            modifiers.push_back(deadZone);
            break;
        }
        default:
            break;
        }
        return modifiers;
    }

    std::string_view DirectionName(InputKeyDirection direction)
    {
        switch (direction)
        {
        case InputKeyDirection::PositiveX: return "Right";
        case InputKeyDirection::NegativeX: return "Left";
        case InputKeyDirection::PositiveY: return "Up";
        case InputKeyDirection::NegativeY: return "Down";
        case InputKeyDirection::PositiveZ: return "Forward";
        case InputKeyDirection::NegativeZ: return "Back";
        case InputKeyDirection::None:
        default: return "";
        }
    }

    std::string MappableNameFor(std::string_view actionName, InputKeyDirection direction)
    {
        std::string name(actionName);
        const std::string_view suffix = DirectionName(direction);
        if (!suffix.empty())
        {
            name += ' ';
            name += suffix;
        }
        return name;
    }

    std::string_view StripInputPrefix(std::string_view fileStem)
    {
        for (std::string_view prefix : { std::string_view("IMC_"), std::string_view("IA_") })
            if (fileStem.size() > prefix.size() && StartsWithNoCase(fileStem, prefix))
                return fileStem.substr(prefix.size());
        return fileStem;
    }

    int InputNameMatch(std::string_view fileStem, std::string_view name)
    {
        if (name.empty())
            return 0;
        if (fileStem == name)
            return 3;
        if (EqualsNoCase(fileStem, name))
            return 2;
        const std::string_view stripped = StripInputPrefix(fileStem);
        if (stripped.size() != fileStem.size() && EqualsNoCase(stripped, StripInputPrefix(name)))
            return 1;
        return 0;
    }

    std::string SanitizeInputName(std::string_view typed)
    {
        std::string out;
        bool wordStart = true;
        for (char c : typed)
        {
            const unsigned char u = static_cast<unsigned char>(c);
            if (std::isalnum(u) || c == '_' || c == '-')
            {
                out += wordStart ? static_cast<char>(std::toupper(u)) : c;
                wordStart = false;
            }
            else
            {
                wordStart = true;
            }
        }
        // (a prefix the user typed: the page adds its own)
        const std::string_view stripped = StripInputPrefix(out);
        return std::string(stripped);
    }
}

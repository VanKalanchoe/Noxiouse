#pragma once
#include "NoxCore/Input/InputAction.h"

#include <span>
#include <string>
#include <string_view>

namespace Nox
{
    // The text forms (YAML) of input actions (.ninputaction), input mapping contexts (.ninputcontext) and a player's key bindings
    // (InputBindings.yaml in the player's settings folder). Keys are written by name ("Space", "GamepadSouth"), enums by name, so the
    // files read well in a diff. Reading is forgiving where it can be (a missing field keeps its default) and says what it skipped
    // (an unknown key name, an unknown modifier) in `warnings`; it fails only on a file that is not one of these at all.

    std::string SerializeInputAction(const InputActionData& action);
    bool DeserializeInputAction(std::string_view text, InputActionData& action, std::string* error = nullptr,
                                std::vector<std::string>* warnings = nullptr);

    std::string SerializeInputMappingContext(const InputMappingContextData& context);
    bool DeserializeInputMappingContext(std::string_view text, InputMappingContextData& context, std::string* error = nullptr,
                                        std::vector<std::string>* warnings = nullptr);

    std::string SerializePlayerKeyBindings(const PlayerKeyBindings& bindings);
    bool DeserializePlayerKeyBindings(std::string_view text, PlayerKeyBindings& bindings, std::string* error = nullptr,
                                      std::vector<std::string>* warnings = nullptr);

    // The names the files and the editor use, in the enums' order.
    std::span<const char* const> InputValueTypeNames();      // "Bool", "Axis1D", "Axis2D", "Axis3D"
    std::span<const char* const> InputAccumulationNames();   // "Sum", "HighestAbsolute"
    std::span<const char* const> InputModifierTypeNames();   // "DeadZone", "Negate", "Swizzle", "Scale"
    std::span<const char* const> InputDeadZoneKindNames();   // "Radial", "Axial"
    std::span<const char* const> InputSwizzleOrderNames();   // "YXZ", "ZYX", "XZY", "YZX", "ZXY"
    std::span<const char* const> InputTriggerTypeNames();    // "Down", "Pressed", "Released", "Hold", "HoldAndRelease", "Tap"
}

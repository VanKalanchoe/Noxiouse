#pragma once

#include "NoxCore/Input/InputAction.h"
#include "NoxCore/Input/Key.h"

#include <string>
#include <string_view>
#include <vector>

namespace Nox
{
    // The rules of Project Settings > Input (the one-screen input map, Godot-like on Unreal's data): a key bound to an axis action
    // pushes it one way -- W is Move's +Y -- and that way is stored as the mapping's modifiers (Swizzle, Negate) as Unreal does, so
    // the input assets stay Unreal's and the Input Mapping Context window shows the same mapping. Pure: no assets, no UI.

    enum class InputKeyDirection : uint8_t
    {
        None,      // the key's own value (a button on a Button action, a stick on an Axis2D action, D on Move: +X)
        PositiveX, // right
        NegativeX, // left
        PositiveY, // up / forward
        NegativeY, // down / back
        PositiveZ,
        NegativeZ,
    };

    // The modifiers that turn a key's value (1 in X) into the direction: +X none, -X Negate X, +Y Swizzle YXZ, -Y Swizzle YXZ +
    // Negate Y, +Z Swizzle ZYX, -Z Swizzle ZYX + Negate Z. None: none.
    std::vector<InputModifier> ModifiersForDirection(InputKeyDirection direction);

    // The direction a mapping's modifiers give a key, ignoring Dead Zone modifiers (they change how far, not which way). `custom` is
    // set when the modifiers are anything else (a Scale, another swizzle): the page shows the key as set in the context's window.
    // No direction modifiers: PositiveX (a key's own 1).
    InputKeyDirection DirectionOfModifiers(const std::vector<InputModifier>& modifiers, bool* custom = nullptr);

    // The modifiers with their direction part replaced (Dead Zones and anything else kept, after the new direction's).
    std::vector<InputModifier> WithDirection(const std::vector<InputModifier>& modifiers, InputKeyDirection direction);

    // Whether a key bound to an action of this type takes a direction: a button on an axis action does; a stick, the mouse's motion,
    // a trigger, or anything on a Button action does not.
    bool KeyTakesDirection(Key key, InputValueType type);

    // The direction a newly bound key gets: W / Up arrow / D-pad up +Y, S / Down -Y, A / Left -X, D / Right +X, E / Space +Z,
    // Q / Left Control -Z; any other key +Y on Axis2D and Axis3D, +X on Axis1D. None when the key takes no direction.
    InputKeyDirection DefaultDirection(Key key, InputValueType type);

    // The key to bind for what was pressed: one stick axis pushed (GamepadLeftX / LeftY) on an Axis2D or Axis3D action binds the
    // whole stick (GamepadLeftStick), the mouse's X or Y the mouse's motion (MouseXY); anything else stays.
    Key KeyToBind(Key pressed, InputValueType type);

    // The modifiers a newly bound key starts with: its direction's, plus a Dead Zone for a stick or a stick axis (its drift).
    std::vector<InputModifier> ModifiersForNewKey(Key key, InputValueType type);

    // The name a mapping is rebound by when players may rebind it: the action's name, plus the direction for a key that has one
    // ("Move Up", "Move Left"); "Jump" for a button.
    std::string MappableNameFor(std::string_view actionName, InputKeyDirection direction);
    // "Up", "Down", "Left", "Right", "Forward", "Back"; "" for None.
    std::string_view DirectionName(InputKeyDirection direction);

    // An input asset's name as the page shows it and scripts may write it: the file's name without Unreal's prefix ("IA_Jump" ->
    // "Jump", "IMC_Default" -> "Default"); the name itself when it has no such prefix.
    std::string_view StripInputPrefix(std::string_view fileStem);
    // How InputSystem matches a script's name to a file's: 3 the same, 2 the same ignoring case, 1 the same after the prefix is
    // dropped ("Jump" finds IA_Jump; case ignored), 0 not. The best match wins.
    int InputNameMatch(std::string_view fileStem, std::string_view name);
    // A name typed on the page made into a file name: letters, digits, '_' and '-' kept, spaces dropped, the first letter of each
    // word upper-cased ("jump high" -> "JumpHigh"); a leading IA_ / IMC_ the user typed is dropped (the page adds the prefix). Empty
    // when nothing is left.
    std::string SanitizeInputName(std::string_view typed);
}

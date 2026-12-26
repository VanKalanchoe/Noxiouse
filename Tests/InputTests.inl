// Input N4 (NoxCore/Input): the key list and names, the device state's edges, modifiers, triggers, mapping contexts with priorities
// and consumed keys, accumulation, player rebinding, and the text forms of actions, contexts and bindings. Pure: no SDL, no assets
// (contexts and actions are plain data looked up by number), no window.
#include "NoxCore/Input/InputAction.h"
#include "NoxCore/Input/InputActionSerializer.h"
#include "NoxCore/Input/InputDeviceState.h"
#include "NoxCore/Input/InputMapEditing.h"
#include "NoxCore/Input/Key.h"

#include <cmath>
#include <unordered_map>

namespace InputTestsDetail
{
    inline bool Near(float a, float b, float epsilon = 1e-4f) { return std::fabs(a - b) <= epsilon; }

    // A little world: actions and contexts by number, a device state and a player.
    struct Rig
    {
        std::unordered_map<uint64_t, Nox::InputActionData> Actions;
        std::unordered_map<uint64_t, Nox::InputMappingContextData> Contexts;
        Nox::InputDeviceState Devices;
        Nox::PlayerInput Player;

        Rig()
        {
            Player.SetLookups(
                [this](uint64_t id) -> const Nox::InputMappingContextData* { auto f = Contexts.find(id); return f == Contexts.end() ? nullptr : &f->second; },
                [this](uint64_t id) -> const Nox::InputActionData* { auto f = Actions.find(id); return f == Actions.end() ? nullptr : &f->second; });
        }
        // One frame: the events, then BeginFrame and Evaluate, as Application does.
        void Frame(float dt = 1.0f / 60.0f) { Devices.BeginFrame(); Player.Evaluate(Devices, dt); }
        const Nox::InputActionState& Action(uint64_t id) const { return Player.GetAction(id); }
    };

    inline Nox::InputModifier Swizzle()
    {
        Nox::InputModifier modifier;
        modifier.Type = Nox::InputModifierType::Swizzle;
        return modifier;
    }
    inline Nox::InputModifier Negate()
    {
        Nox::InputModifier modifier;
        modifier.Type = Nox::InputModifierType::Negate;
        return modifier;
    }
}

static void TestInput()
{
    using namespace Nox;
    using namespace InputTestsDetail;
    SECTION("Input N4");

    // ---- Keys -------------------------------------------------------------------------------------------------------------------
    CHECK(static_cast<int>(Key::W) == 26 && static_cast<int>(Key::LeftShift) == 225 && static_cast<int>(Key::Space) == 44,
          "keyboard keys are HID codes (W 26, LeftShift 225, Space 44: SDL's scancodes)");
    {
        bool roundTrip = true;
        int count = 0;
        for (int value = 1; value < 0x400; ++value)
        {
            const Key key = static_cast<Key>(value);
            if (!IsKnownKey(key))
                continue;
            ++count;
            const std::optional<Key> back = KeyFromName(KeyName(key));
            roundTrip = roundTrip && back && *back == key;
        }
        CHECK(roundTrip && count > 150, "every key's name reads back as that key ({} keys)", count);
    }
    CHECK(KeyFromName("left shift") == Key::LeftShift && KeyFromName("Keypad 7") == Key::Keypad7 && KeyFromName("Ctrl") == Key::LeftControl &&
          KeyFromName("Enter") == Key::Return && KeyFromName("LeftMouse") == Key::MouseLeft && KeyFromName("1") == Key::Alpha1,
          "SDL's names and the old short names are read too");
    CHECK(!KeyFromName("NoSuchKey") && !KeyFromName(""), "an unknown name is no key");
    CHECK(GetKeyDevice(Key::A) == KeyDevice::Keyboard && GetKeyDevice(Key::MouseRight) == KeyDevice::Mouse &&
          GetKeyDevice(Key::GamepadSouth) == KeyDevice::Gamepad && GetKeyDevice(static_cast<Key>(0x1FF)) == KeyDevice::None,
          "keys know their device");
    CHECK(GetKeyKind(Key::GamepadLeftStick) == KeyKind::Axis2D && GetKeyKind(Key::GamepadLeftTrigger) == KeyKind::Axis1D &&
          GetKeyKind(Key::Space) == KeyKind::Button, "keys know their kind");
    CHECK(KeyDefaultDisplayName(Key::LeftShift) == "Left Shift" && KeyDefaultDisplayName(Key::Alpha7) == "7" &&
          KeyDefaultDisplayName(Key::Keypad7) == "Keypad 7" && KeyDefaultDisplayName(Key::F12) == "F12" &&
          KeyDefaultDisplayName(Key::MouseX1) == "Mouse X1" && KeyDefaultDisplayName(Key::GamepadDpadUp) == "Gamepad Dpad Up",
          "display names ('{}', '{}', '{}', '{}')", KeyDefaultDisplayName(Key::LeftShift), KeyDefaultDisplayName(Key::Keypad7),
          KeyDefaultDisplayName(Key::MouseX1), KeyDefaultDisplayName(Key::GamepadDpadUp));

    // ---- Device state -----------------------------------------------------------------------------------------------------------
    {
        InputDeviceState devices;
        devices.OnKey(Key::Space, true);
        devices.BeginFrame();
        const bool first = devices.IsDown(Key::Space) && devices.WasPressed(Key::Space) && !devices.WasReleased(Key::Space);
        devices.BeginFrame();
        const bool held = devices.IsDown(Key::Space) && !devices.WasPressed(Key::Space);
        devices.OnKey(Key::Space, true); // (a key repeat: no new press)
        devices.BeginFrame();
        const bool repeat = !devices.WasPressed(Key::Space);
        devices.OnKey(Key::Space, false);
        devices.BeginFrame();
        const bool released = !devices.IsDown(Key::Space) && devices.WasReleased(Key::Space) && !devices.WasPressed(Key::Space);
        CHECK(first && held && repeat && released, "a press, holding, a key repeat, a release: edges once each");

        devices.OnKey(Key::E, true);
        devices.OnKey(Key::E, false);
        devices.BeginFrame();
        const bool tap = devices.IsDown(Key::E) && devices.WasPressed(Key::E) && devices.WasReleased(Key::E);
        devices.BeginFrame();
        CHECK(tap && !devices.IsDown(Key::E) && !devices.WasPressed(Key::E), "a tap between two frames still reads as pressed (and down) for one frame");

        devices.OnKey(Key::W, true);
        devices.BeginFrame();
        devices.ReleaseAll();
        devices.BeginFrame();
        CHECK(!devices.IsDown(Key::W) && devices.WasReleased(Key::W), "ReleaseAll lets go of held keys (released next frame)");

        devices.OnMouseMotion(3.0f, 4.0f);
        devices.OnMouseMotion(1.0f, -2.0f);
        devices.OnMouseWheel(1.0f);
        devices.BeginFrame();
        const InputVector xy = devices.GetValue(Key::MouseXY);
        CHECK(Near(xy.X, 4.0f) && Near(xy.Y, -2.0f) && Near(devices.GetValue(Key::MouseY).X, -2.0f) && Near(devices.GetValue(Key::MouseWheel).X, 1.0f),
              "mouse motion is summed per frame, Y up positive in key values ({}, {})", xy.X, xy.Y);
        devices.BeginFrame();
        CHECK(devices.GetValue(Key::MouseXY).IsZero(), "and gone the next frame");

        devices.OnGamepadButton(0, Key::GamepadSouth, true);
        devices.BeginFrame();
        CHECK(!devices.IsDown(Key::GamepadSouth), "a pad that is not connected is ignored");
        devices.OnGamepadConnected(0, 42);
        devices.OnGamepadConnected(1, 43);
        devices.OnGamepadButton(1, Key::GamepadSouth, true);
        devices.OnGamepadAxis(0, Key::GamepadLeftY, -1.0f); // SDL: up is negative
        devices.OnGamepadAxis(0, Key::GamepadLeftX, 0.5f);
        devices.BeginFrame();
        const InputVector stick = devices.GetValue(Key::GamepadLeftStick, 0);
        CHECK(devices.IsDown(Key::GamepadSouth) && devices.IsDown(Key::GamepadSouth, 1) && !devices.IsDown(Key::GamepadSouth, 0) &&
              Near(stick.X, 0.5f) && Near(stick.Y, 1.0f), "gamepads by slot or any; stick up reads +Y ({}, {})", stick.X, stick.Y);
        CHECK(devices.FindGamepadSlot(43) == 1 && devices.FreeGamepadSlot() == 2, "pads are found by id; the next free slot is 2");
        CHECK(devices.FirstPressedKey() == Key::GamepadSouth || devices.FirstPressedKey() == Key::GamepadLeftY,
              "a pressed button or a pushed axis is the first pressed key ({})", KeyName(devices.FirstPressedKey()));
        devices.OnGamepadDisconnected(1);
        devices.BeginFrame();
        CHECK(devices.WasReleased(Key::GamepadSouth, 1) && !devices.IsDown(Key::GamepadSouth) && !devices.IsGamepadConnected(1),
              "unplugging releases its buttons");
    }

    // ---- Modifiers --------------------------------------------------------------------------------------------------------------
    {
        InputModifier dead;
        dead.Lower = 0.2f;
        dead.Upper = 1.0f;
        const InputVector smallPush = dead.Apply({ 0.1f, 0.1f, 0.0f });
        const InputVector half = dead.Apply({ 0.6f, 0.0f, 0.0f });
        dead.DeadZone = InputDeadZoneKind::Axial;
        const InputVector axial = dead.Apply({ 0.1f, -0.6f, 0.0f });
        CHECK(smallPush.IsZero() && Near(half.X, 0.5f) && Near(axial.X, 0.0f) && Near(axial.Y, -0.5f),
              "dead zone: radial drops a small push and rescales; axial works per value ({}, {})", half.X, axial.Y);
        InputModifier negate = Negate();
        negate.NegateX = false;
        const InputVector negated = negate.Apply({ 1.0f, 2.0f, 3.0f });
        const InputVector swizzled = Swizzle().Apply({ 1.0f, 0.0f, 0.0f });
        InputModifier scale;
        scale.Type = InputModifierType::Scale;
        scale.Scale = { 2.0f, 0.5f, 1.0f };
        const InputVector scaled = scale.Apply({ 1.0f, 1.0f, 1.0f });
        CHECK(Near(negated.X, 1.0f) && Near(negated.Y, -2.0f) && Near(negated.Z, -3.0f) && Near(swizzled.Y, 1.0f) && Near(swizzled.X, 0.0f) &&
              Near(scaled.X, 2.0f) && Near(scaled.Y, 0.5f), "negate the chosen values, swizzle YXZ, scale");
    }

    // ---- WASD into a 2D Move, a stick into it too -------------------------------------------------------------------------------
    constexpr uint64_t kMove = 1, kJump = 2, kOnFoot = 100, kVehicle = 101, kHoldAction = 3, kTapAction = 4, kReleaseAction = 5;
    {
        Rig rig;
        rig.Actions[kMove].ValueType = InputValueType::Axis2D;
        InputMappingContextData& foot = rig.Contexts[kOnFoot];
        foot.Mappings.push_back({ kMove, Key::W, { Swizzle() }, {}, "MoveForward", "Move Forward" });
        foot.Mappings.push_back({ kMove, Key::S, { Swizzle(), Negate() }, {}, "MoveBack", "" });
        foot.Mappings.push_back({ kMove, Key::D, {}, {}, "", "" });
        foot.Mappings.push_back({ kMove, Key::A, { Negate() }, {}, "", "" });
        InputModifier stickDead;
        foot.Mappings.push_back({ kMove, Key::GamepadLeftStick, { stickDead }, {}, "", "" });
        rig.Player.AddContext(kOnFoot, 0);

        rig.Devices.OnKey(Key::W, true);
        rig.Devices.OnKey(Key::D, true);
        rig.Frame();
        const InputActionState& move = rig.Action(kMove);
        CHECK(Near(move.Value.X, 1.0f) && Near(move.Value.Y, 1.0f) && move.State == InputTriggerState::Triggered &&
              HasEvent(move.Events, InputActionEvent::Started) && HasEvent(move.Events, InputActionEvent::Triggered),
              "W + D: Move (1, 1), Started and Triggered ({}, {})", move.Value.X, move.Value.Y);
        rig.Devices.OnKey(Key::S, true);
        rig.Frame();
        CHECK(Near(rig.Action(kMove).Value.Y, 0.0f) && Near(rig.Action(kMove).Value.X, 1.0f) &&
              rig.Action(kMove).Events == InputActionEvent::Triggered, "W and S cancel out (Sum); still Triggered, not Started again");
        rig.Devices.OnKey(Key::W, false);
        rig.Devices.OnKey(Key::S, false);
        rig.Devices.OnKey(Key::D, false);
        rig.Frame();
        CHECK(rig.Action(kMove).Value.IsZero() && rig.Action(kMove).State == InputTriggerState::None &&
              rig.Action(kMove).Events == InputActionEvent::Completed, "letting go: Completed once");
        rig.Frame();
        CHECK(rig.Action(kMove).Events == InputActionEvent::None, "then nothing");

        rig.Devices.OnGamepadConnected(0, 7);
        rig.Devices.OnGamepadAxis(0, Key::GamepadLeftX, 0.1f); // inside the dead zone
        rig.Frame();
        CHECK(rig.Action(kMove).State == InputTriggerState::None, "a drifting stick inside the dead zone does nothing");
        rig.Devices.OnGamepadAxis(0, Key::GamepadLeftY, -1.0f);
        rig.Devices.OnGamepadAxis(0, Key::GamepadLeftX, 0.0f);
        rig.Frame();
        CHECK(Near(rig.Action(kMove).Value.Y, 1.0f) && rig.Action(kMove).State == InputTriggerState::Triggered,
              "the stick pushed up moves forward ({})", rig.Action(kMove).Value.Y);

        rig.Actions[kMove].Accumulation = InputAccumulation::HighestAbsolute;
        rig.Devices.OnKey(Key::W, true);
        rig.Frame();
        CHECK(Near(rig.Action(kMove).Value.Y, 1.0f), "HighestAbsolute: W and the stick together stay 1 ({})", rig.Action(kMove).Value.Y);
    }

    // ---- Triggers ---------------------------------------------------------------------------------------------------------------
    {
        Rig rig;
        rig.Actions[kJump] = {};
        rig.Actions[kJump].Triggers.push_back({ InputTriggerType::Pressed });
        InputTrigger hold;
        hold.Type = InputTriggerType::Hold;
        hold.HoldTime = 0.5f;
        rig.Actions[kHoldAction].Triggers.push_back(hold);
        InputTrigger tap;
        tap.Type = InputTriggerType::Tap;
        tap.TapTime = 0.2f;
        rig.Actions[kTapAction].Triggers.push_back(tap);
        rig.Actions[kReleaseAction].Triggers.push_back({ InputTriggerType::Released });
        InputMappingContextData& context = rig.Contexts[kOnFoot];
        context.Mappings.push_back({ kJump, Key::Space });
        context.Mappings.push_back({ kHoldAction, Key::E });
        context.Mappings.push_back({ kTapAction, Key::F });
        context.Mappings.push_back({ kReleaseAction, Key::R });
        rig.Player.AddContext(kOnFoot, 0);

        rig.Devices.OnKey(Key::Space, true);
        rig.Frame();
        const bool pressedFirst = rig.Action(kJump).State == InputTriggerState::Triggered;
        rig.Frame();
        CHECK(pressedFirst && rig.Action(kJump).State == InputTriggerState::None && rig.Action(kJump).Events == InputActionEvent::Completed,
              "Pressed fires once while held");

        // Hold 0.5 s at 0.1 s frames: ongoing for 4 frames, fires on the 5th, once.
        rig.Devices.OnKey(Key::E, true);
        rig.Frame(0.1f);
        const bool started = HasEvent(rig.Action(kHoldAction).Events, InputActionEvent::Started) && rig.Action(kHoldAction).State == InputTriggerState::Ongoing;
        int firedAt = 0, fired = 0;
        for (int frame = 2; frame <= 10; ++frame)
        {
            rig.Frame(0.1f);
            if (HasEvent(rig.Action(kHoldAction).Events, InputActionEvent::Triggered))
            {
                ++fired;
                if (!firedAt)
                    firedAt = frame;
            }
        }
        CHECK(started && firedAt == 5 && fired == 1, "Hold 0.5 s: Started + Ongoing, fires once at 0.5 s (frame {}, {} times)", firedAt, fired);
        rig.Devices.OnKey(Key::E, false);
        rig.Frame(0.1f);
        rig.Devices.OnKey(Key::E, true);
        rig.Frame(0.1f);
        rig.Devices.OnKey(Key::E, false);
        rig.Frame(0.1f);
        CHECK(rig.Action(kHoldAction).Events == InputActionEvent::Canceled, "a hold let go early is Canceled");

        rig.Devices.OnKey(Key::F, true);
        rig.Frame(0.05f);
        rig.Devices.OnKey(Key::F, false);
        rig.Frame(0.05f);
        const bool tapped = rig.Action(kTapAction).State == InputTriggerState::Triggered;
        rig.Devices.OnKey(Key::F, true);
        for (int frame = 0; frame < 6; ++frame)
            rig.Frame(0.05f);
        const bool tooLong = rig.Action(kTapAction).State == InputTriggerState::None;
        rig.Devices.OnKey(Key::F, false);
        rig.Frame(0.05f);
        CHECK(tapped && tooLong && rig.Action(kTapAction).State == InputTriggerState::None, "Tap: a quick press fires on release; a long one does not");

        rig.Devices.OnKey(Key::R, true);
        rig.Frame();
        const bool ongoing = rig.Action(kReleaseAction).State == InputTriggerState::Ongoing;
        rig.Devices.OnKey(Key::R, false);
        rig.Frame();
        CHECK(ongoing && rig.Action(kReleaseAction).State == InputTriggerState::Triggered, "Released: ongoing while held, fires when let go");

        // A tap shorter than a frame still fires Pressed.
        rig.Devices.OnKey(Key::Space, false);
        rig.Frame();
        rig.Devices.OnKey(Key::Space, true);
        rig.Devices.OnKey(Key::Space, false);
        rig.Frame();
        CHECK(rig.Action(kJump).State == InputTriggerState::Triggered, "a press and release between two frames still jumps");
    }

    // ---- Priorities, consumed keys, removing contexts, enabled -------------------------------------------------------------------
    {
        constexpr uint64_t kHonk = 6;
        Rig rig;
        rig.Actions[kJump] = {};
        rig.Actions[kHonk] = {};
        rig.Contexts[kOnFoot].Mappings.push_back({ kJump, Key::Space });
        rig.Contexts[kVehicle].Mappings.push_back({ kHonk, Key::Space });
        rig.Player.AddContext(kOnFoot, 0);
        rig.Player.AddContext(kVehicle, 10);
        rig.Devices.OnKey(Key::Space, true);
        rig.Frame();
        CHECK(rig.Action(kHonk).State == InputTriggerState::Triggered && rig.Action(kJump).State == InputTriggerState::None,
              "the vehicle context (priority 10) takes Space: honk, no jump");
        rig.Actions[kHonk].ConsumeInput = false;
        rig.Frame();
        CHECK(rig.Action(kHonk).State == InputTriggerState::Triggered && rig.Action(kJump).State == InputTriggerState::Triggered,
              "an action that does not consume input lets lower contexts see the key");
        rig.Actions[kHonk].ConsumeInput = true;
        rig.Player.RemoveContext(kVehicle);
        rig.Frame();
        CHECK(rig.Action(kHonk).Events == InputActionEvent::Completed && rig.Action(kJump).State == InputTriggerState::Triggered,
              "leaving the vehicle: honk Completed, Space jumps again");
        rig.Frame();
        CHECK(rig.Player.GetActions().count(kHonk) == 0, "an action no context maps is forgotten once it ended");
        rig.Player.AddContext(kVehicle, -5);
        rig.Frame();
        CHECK(rig.Action(kJump).State == InputTriggerState::Triggered && rig.Action(kHonk).State == InputTriggerState::None &&
              rig.Player.GetContexts().front().Context == kOnFoot, "a lower priority loses the key");
        rig.Devices.BeginFrame();
        rig.Player.Evaluate(rig.Devices, 1.0f / 60.0f, false);
        CHECK(rig.Action(kJump).State == InputTriggerState::None && rig.Action(kJump).Events == InputActionEvent::Completed,
              "input off (the editor's viewport not focused): actions end");
    }

    // ---- Rebinding --------------------------------------------------------------------------------------------------------------
    {
        Rig rig;
        rig.Actions[kJump] = {};
        rig.Contexts[kOnFoot].Mappings.push_back({ kJump, Key::Space, {}, {}, "Jump", "Jump" });
        rig.Contexts[kVehicle].Mappings.push_back({ kJump, Key::Space, {}, {}, "Jump", "" });
        rig.Player.AddContext(kOnFoot, 0);
        rig.Player.GetBindings().Keys["Jump"] = Key::GamepadSouth;
        rig.Devices.OnKey(Key::Space, true);
        rig.Frame();
        const bool spaceIgnored = rig.Action(kJump).State == InputTriggerState::None;
        rig.Devices.OnGamepadConnected(0, 1);
        rig.Devices.OnGamepadButton(0, Key::GamepadSouth, true);
        rig.Frame();
        CHECK(spaceIgnored && rig.Action(kJump).State == InputTriggerState::Triggered, "rebound Jump: Space no longer jumps, Gamepad South does");
        const std::vector<MappableKey> rows = CollectMappableKeys({ &rig.Contexts[kOnFoot], &rig.Contexts[kVehicle] });
        CHECK(rows.size() == 1 && rows[0].Name == "Jump" && rows[0].DefaultKey == Key::Space, "a controls menu lists each mappable name once");
    }

    // ---- Text forms -------------------------------------------------------------------------------------------------------------
    {
        InputActionData action;
        action.Description = "Walk and run";
        action.ValueType = InputValueType::Axis2D;
        action.Accumulation = InputAccumulation::HighestAbsolute;
        action.ConsumeInput = false;
        InputTrigger hold;
        hold.Type = InputTriggerType::Hold;
        hold.HoldTime = 0.75f;
        hold.OneShot = false;
        action.Triggers.push_back(hold);
        InputModifier dead;
        dead.DeadZone = InputDeadZoneKind::Axial;
        dead.Lower = 0.25f;
        InputModifier scale;
        scale.Type = InputModifierType::Scale;
        scale.Scale = { 2.0f, 3.0f, 4.0f };
        action.Modifiers = { dead, scale, Swizzle() };
        InputActionData back;
        std::string error;
        const bool read = DeserializeInputAction(SerializeInputAction(action), back, &error);
        CHECK(read && back.Description == action.Description && back.ValueType == action.ValueType && back.Accumulation == action.Accumulation &&
              back.ConsumeInput == action.ConsumeInput && back.Triggers == action.Triggers && back.Modifiers == action.Modifiers,
              "an input action reads back as written ({})", error);

        InputMappingContextData context;
        context.Description = "On foot";
        context.Mappings.push_back({ 1234567890123ull, Key::W, { Swizzle() }, {}, "MoveForward", "Move Forward" });
        context.Mappings.push_back({ 42, Key::GamepadLeftStick, { dead }, { { InputTriggerType::Pressed } }, "", "" });
        InputMappingContextData contextBack;
        const bool contextRead = DeserializeInputMappingContext(SerializeInputMappingContext(context), contextBack, &error);
        CHECK(contextRead && contextBack.Description == context.Description && contextBack.Mappings == context.Mappings,
              "a mapping context reads back as written ({})", error);

        std::vector<std::string> warnings;
        InputMappingContextData odd;
        const bool oddRead = DeserializeInputMappingContext(
            "InputMappingContext:\n  Mappings:\n    - Action: 5\n      Key: Hyperspace\n    - Action: 6\n      Key: Space\n      Modifiers:\n        - Type: Wobble\n",
            odd, &error, &warnings);
        CHECK(oddRead && odd.Mappings.size() == 2 && odd.Mappings[0].BoundKey == Key::None && odd.Mappings[1].Modifiers.empty() && warnings.size() == 2,
              "unknown keys and modifiers are skipped with a warning each ({} warnings)", warnings.size());
        CHECK(!DeserializeInputAction("Scene:\n  Name: x\n", back, &error) && !error.empty(), "another file is refused ({})", error);
        CHECK(!DeserializeInputAction("InputAction:\n  Version: 99\n", back, &error), "a newer version is refused ({})", error);

        PlayerKeyBindings bindings;
        bindings.Keys["Jump"] = Key::GamepadSouth;
        bindings.Keys["Move Forward"] = Key::Up;
        PlayerKeyBindings bindingsBack;
        CHECK(DeserializePlayerKeyBindings(SerializePlayerKeyBindings(bindings), bindingsBack, &error) && bindingsBack == bindings,
              "a player's bindings read back as written");
    }

    // ---- The game's view: real devices gated, injected input merged (Input::BeginFrame) ---------------------------------------------
    {
        InputDeviceState real, injected;
        real.OnKey(Key::W, true);
        real.OnKey(Key::MouseLeft, true);
        real.OnMouseMotion(5.0f, 0.0f);
        real.OnGamepadConnected(0, 77);
        real.OnGamepadAxis(0, Key::GamepadLeftX, 0.8f);
        injected.OnKey(Key::Space, true);
        real.BeginFrame();
        injected.BeginFrame();

        InputDeviceState keysOnly;
        keysOnly.BeginFrame();
        keysOnly.MergeFrame(real, true, false, true);
        keysOnly.MergeFrame(injected, true, true, true);
        CHECK(keysOnly.IsDown(Key::W) && keysOnly.WasPressed(Key::W) && !keysOnly.IsDown(Key::MouseLeft) && keysOnly.GetValue(Key::MouseX).X == 0.0f,
              "keys without the mouse: W reaches the game, the click and the motion do not (the editor's cursor is elsewhere)");
        CHECK(keysOnly.IsDown(Key::Space) && keysOnly.WasPressed(Key::Space), "injected keys reach the game");
        CHECK(keysOnly.IsGamepadConnected(0) && Near(keysOnly.GetValue(Key::GamepadLeftX).X, 0.8f), "the gamepad comes along with the keys");

        InputDeviceState nothing;
        nothing.BeginFrame();
        nothing.MergeFrame(real, false, false, false);
        CHECK(!nothing.IsDown(Key::W) && !nothing.IsDown(Key::MouseLeft) && !nothing.IsGamepadConnected(0) && nothing.GetValue(Key::GamepadLeftX).X == 0.0f,
              "the game without keys or mouse sees nothing of the real devices");

        InputDeviceState all;
        all.BeginFrame();
        all.MergeFrame(real, true, true, true);
        CHECK(all.IsDown(Key::MouseLeft) && Near(all.GetValue(Key::MouseX).X, 5.0f), "with the mouse: its buttons and motion");
    }

    // ---- AllKeys, and the editor's WASD preset ------------------------------------------------------------------------------------
    {
        const std::span<const Key> keys = AllKeys();
        bool known = !keys.empty() && keys.front() == Key::None;
        for (size_t i = 1; i < keys.size(); ++i)
            known = known && IsKnownKey(keys[i]) && static_cast<uint16_t>(keys[i]) > static_cast<uint16_t>(keys[i - 1]);
        CHECK(known && keys.size() > 150, "AllKeys lists every key once, in order ({} keys)", keys.size());

        // Add WASD + Left Stick (Move): W Swizzle, S Swizzle + Negate Y, A Negate X, D, stick with a dead zone.
        Rig rig;
        InputActionData move;
        move.ValueType = InputValueType::Axis2D;
        rig.Actions[1] = move;
        InputModifier negateX = Negate(); negateX.NegateY = negateX.NegateZ = false;
        InputModifier negateY = Negate(); negateY.NegateX = negateY.NegateZ = false;
        InputMappingContextData context;
        context.Mappings.push_back({ 1, Key::W, { Swizzle() }, {}, "", "" });
        context.Mappings.push_back({ 1, Key::S, { Swizzle(), negateY }, {}, "", "" });
        context.Mappings.push_back({ 1, Key::A, { negateX }, {}, "", "" });
        context.Mappings.push_back({ 1, Key::D, {}, {}, "", "" });
        context.Mappings.push_back({ 1, Key::GamepadLeftStick, { InputModifier{} }, {}, "", "" });
        rig.Contexts[10] = context;
        rig.Player.AddContext(10, 0);
        rig.Devices.OnKey(Key::S, true);
        rig.Devices.OnKey(Key::A, true);
        rig.Frame();
        const InputVector backLeft = rig.Action(1).Value;
        rig.Devices.OnKey(Key::S, false);
        rig.Devices.OnKey(Key::A, false);
        rig.Devices.OnKey(Key::W, true);
        rig.Devices.OnKey(Key::D, true);
        rig.Frame();
        const InputVector forwardRight = rig.Action(1).Value;
        CHECK(Near(backLeft.X, -1.0f) && Near(backLeft.Y, -1.0f) && Near(forwardRight.X, 1.0f) && Near(forwardRight.Y, 1.0f),
              "the WASD preset: S+A is (-1, -1), W+D is (1, 1) (got ({}, {}) and ({}, {}))", backLeft.X, backLeft.Y, forwardRight.X, forwardRight.Y);
    }
    {
        SECTION("Project Settings > Input: key directions, stick keys, names");
        // Each direction's modifiers push a key's 1 the right way, and read back as that direction.
        struct Case { InputKeyDirection Direction; float X, Y, Z; };
        const Case cases[] = {
            { InputKeyDirection::PositiveX, 1, 0, 0 }, { InputKeyDirection::NegativeX, -1, 0, 0 },
            { InputKeyDirection::PositiveY, 0, 1, 0 }, { InputKeyDirection::NegativeY, 0, -1, 0 },
            { InputKeyDirection::PositiveZ, 0, 0, 1 }, { InputKeyDirection::NegativeZ, 0, 0, -1 },
        };
        for (const Case& c : cases)
        {
            Rig rig;
            InputActionData fly;
            fly.ValueType = InputValueType::Axis3D;
            rig.Actions[1] = fly;
            InputMappingContextData context;
            context.Mappings.push_back({ 1, Key::Space, ModifiersForDirection(c.Direction), {}, "", "" });
            rig.Contexts[10] = context;
            rig.Player.AddContext(10, 0);
            rig.Devices.OnKey(Key::Space, true);
            rig.Frame();
            const InputVector v = rig.Action(1).Value;
            bool custom = true;
            const InputKeyDirection back = DirectionOfModifiers(ModifiersForDirection(c.Direction), &custom);
            CHECK(Near(v.X, c.X) && Near(v.Y, c.Y) && Near(v.Z, c.Z) && back == c.Direction && !custom,
                  "direction {}: a key reads ({}, {}, {}) and its modifiers read back as {} (custom {})", DirectionName(c.Direction), v.X, v.Y, v.Z,
                  DirectionName(back), custom);
        }
        // The Input Mapping Context window's WASD preset reads as Up / Down / Left / Right; a Dead Zone does not change it; a Scale is custom.
        InputModifier negateX = Negate(); negateX.NegateY = negateX.NegateZ = false;
        InputModifier negateY = Negate(); negateY.NegateX = negateY.NegateZ = false;
        CHECK(DirectionOfModifiers({ Swizzle() }) == InputKeyDirection::PositiveY && DirectionOfModifiers({ Swizzle(), negateY }) == InputKeyDirection::NegativeY &&
              DirectionOfModifiers({ negateX }) == InputKeyDirection::NegativeX && DirectionOfModifiers({}) == InputKeyDirection::PositiveX,
              "the WASD preset's modifiers read as Up, Down, Left, Right");
        bool custom = true;
        InputModifier deadZone;
        CHECK(DirectionOfModifiers({ Swizzle(), deadZone }, &custom) == InputKeyDirection::PositiveY && !custom, "a Dead Zone keeps the direction and is not custom");
        InputModifier scale; scale.Type = InputModifierType::Scale;
        DirectionOfModifiers({ Swizzle(), scale }, &custom);
        CHECK(custom, "a Scale modifier makes the mapping custom");
        const std::vector<InputModifier> turned = WithDirection({ Swizzle(), deadZone }, InputKeyDirection::NegativeX);
        CHECK(DirectionOfModifiers(turned) == InputKeyDirection::NegativeX && turned.size() == 2 && turned.back().Type == InputModifierType::DeadZone,
              "WithDirection swaps the direction and keeps the Dead Zone");
        // New keys.
        CHECK(DefaultDirection(Key::W, InputValueType::Axis2D) == InputKeyDirection::PositiveY && DefaultDirection(Key::S, InputValueType::Axis2D) == InputKeyDirection::NegativeY &&
              DefaultDirection(Key::A, InputValueType::Axis2D) == InputKeyDirection::NegativeX && DefaultDirection(Key::D, InputValueType::Axis2D) == InputKeyDirection::PositiveX &&
              DefaultDirection(Key::E, InputValueType::Axis3D) == InputKeyDirection::PositiveZ && DefaultDirection(Key::Q, InputValueType::Axis1D) == InputKeyDirection::NegativeX &&
              DefaultDirection(Key::Space, InputValueType::Bool) == InputKeyDirection::None &&
              DefaultDirection(Key::GamepadLeftStick, InputValueType::Axis2D) == InputKeyDirection::None,
              "new keys: W Up, S Down, A Left, D Right, E Forward (3D), Q minus (1D); none on a Button action or for a stick");
        CHECK(KeyToBind(Key::GamepadLeftY, InputValueType::Axis2D) == Key::GamepadLeftStick && KeyToBind(Key::GamepadRightX, InputValueType::Axis3D) == Key::GamepadRightStick &&
              KeyToBind(Key::MouseX, InputValueType::Axis2D) == Key::MouseXY && KeyToBind(Key::GamepadLeftY, InputValueType::Axis1D) == Key::GamepadLeftY &&
              KeyToBind(Key::Space, InputValueType::Axis2D) == Key::Space,
              "one stick axis pushed binds the whole stick on a 2D / 3D action, stays on a 1D one");
        const std::vector<InputModifier> stick = ModifiersForNewKey(Key::GamepadLeftStick, InputValueType::Axis2D);
        CHECK(stick.size() == 1 && stick[0].Type == InputModifierType::DeadZone && stick[0].DeadZone == InputDeadZoneKind::Radial,
              "a new stick gets a radial Dead Zone and no direction");
        // Names.
        CHECK(MappableNameFor("Move", InputKeyDirection::PositiveY) == "Move Up" && MappableNameFor("Jump", InputKeyDirection::None) == "Jump",
              "mappable names: Move Up, Jump");
        CHECK(StripInputPrefix("IA_Jump") == "Jump" && StripInputPrefix("IMC_Default") == "Default" && StripInputPrefix("Jump") == "Jump" && StripInputPrefix("IA_") == "IA_",
              "the IA_ / IMC_ prefix is dropped for display");
        CHECK(InputNameMatch("IA_Jump", "IA_Jump") == 3 && InputNameMatch("IA_Jump", "ia_jump") == 2 && InputNameMatch("IA_Jump", "Jump") == 1 &&
              InputNameMatch("IA_Jump", "jump") == 1 && InputNameMatch("Jump", "Jump") == 3 && InputNameMatch("IA_Jump", "Run") == 0 && InputNameMatch("Jump", "IA_Jump") == 0,
              "script names: exact 3, case 2, without the prefix 1");
        CHECK(SanitizeInputName("jump high") == "JumpHigh" && SanitizeInputName("IA_Fire") == "Fire" && SanitizeInputName("  ") == "" && SanitizeInputName("look-2") == "Look-2",
              "typed names: jump high -> JumpHigh, IA_Fire -> Fire, blanks -> empty");
    }

}

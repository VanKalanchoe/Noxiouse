#pragma once
#include "NoxCore/Input/InputDeviceState.h"
#include "NoxCore/Input/Key.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace Nox
{
    // Input actions and mapping contexts, Unreal's Enhanced Input: the game asks for "Jump" and "Move", not for Space and W A S D.
    //   - An input action (.ninputaction) is a thing the player does and the kind of value it has: a button (Jump), one axis (Zoom),
    //     two (Move, Look) or three.
    //   - An input mapping context (.ninputcontext) binds keys to actions: Space -> Jump, W -> Move with Swizzle, the left stick ->
    //     Move. Several are active at once with a priority (on foot, in a vehicle, a menu); a key a higher one uses for an action that
    //     consumes input is not seen by the lower ones.
    //   - Modifiers change a key's value on the way (dead zone, negate, swizzle, scale); triggers decide when the action fires
    //     (down, pressed, released, hold, tap).
    // This file is the pure part (no assets, no SDL): data, and the evaluator a player runs once a frame over the device state.

    enum class InputValueType : uint8_t
    {
        Bool,   // a button: 0 or 1 (Jump, Interact)
        Axis1D, // one value (Zoom, Throttle)
        Axis2D, // X and Y (Move, Look)
        Axis3D, // X, Y and Z (a flying move)
    };

    // How the values of several keys bound to one action add up in a frame.
    enum class InputAccumulation : uint8_t
    {
        Sum,             // added (W and S together: 0) -- the default
        HighestAbsolute, // per value, the one furthest from 0 (Unreal's default)
    };

    enum class InputModifierType : uint8_t
    {
        DeadZone, // values below Lower read as 0, above Upper as 1, in between scaled to 0..1 (a stick's drift)
        Negate,   // flips the chosen values (S -> Move: -Y)
        Swizzle,  // reorders the values (W -> Move: the key's X becomes Y)
        Scale,    // multiplies each value (mouse sensitivity)
    };

    enum class InputDeadZoneKind : uint8_t
    {
        Radial, // on the length of X, Y, Z together (a stick: no square corners)
        Axial,  // on each value by itself
    };

    enum class InputSwizzleOrder : uint8_t
    {
        YXZ, // X and Y swap (the usual one: a key's 1 into Y)
        ZYX,
        XZY,
        YZX,
        ZXY,
    };

    struct InputModifier
    {
        InputModifierType Type = InputModifierType::DeadZone;
        // DeadZone
        float Lower = 0.2f;
        float Upper = 1.0f;
        InputDeadZoneKind DeadZone = InputDeadZoneKind::Radial;
        // Negate
        bool NegateX = true;
        bool NegateY = true;
        bool NegateZ = true;
        // Swizzle
        InputSwizzleOrder Order = InputSwizzleOrder::YXZ;
        // Scale
        InputVector Scale{ 1.0f, 1.0f, 1.0f };

        InputVector Apply(const InputVector& value) const;
        bool operator==(const InputModifier&) const = default;
    };

    enum class InputTriggerType : uint8_t
    {
        Down,           // fires every frame the key is actuated (held) -- what a mapping does without triggers
        Pressed,        // fires once, the frame it is actuated
        Released,       // fires once, the frame it lets go (ongoing while held)
        Hold,           // fires after it is held for HoldTime (once, or every frame after with OneShot off); ongoing before
        HoldAndRelease, // fires when it lets go after being held at least HoldTime
        Tap,            // fires when it lets go within TapTime (a longer press cancels it)
    };

    // A trigger's answer for a frame (Unreal's ETriggerState).
    enum class InputTriggerState : uint8_t
    {
        None,      // not actuated, or the trigger gave up (a tap held too long)
        Ongoing,   // working towards firing (a hold being held)
        Triggered, // fires this frame
    };

    struct InputTrigger
    {
        InputTriggerType Type = InputTriggerType::Down;
        float ActuationThreshold = 0.5f; // how far a value must go to count as actuated (on its length)
        float HoldTime = 0.5f;           // seconds (Hold, HoldAndRelease)
        bool OneShot = true;             // Hold: fire once (else every frame after HoldTime)
        float TapTime = 0.2f;            // seconds (Tap)
        bool operator==(const InputTrigger&) const = default;
    };

    // What an action did this frame (Unreal's ETriggerEvent), from its last state and this frame's.
    enum class InputActionEvent : uint8_t
    {
        None = 0,
        Started = 1 << 0,   // left None (the first frame of a press, or of a hold)
        Ongoing = 1 << 1,   // still working towards firing
        Triggered = 1 << 2, // fires (every frame for Down, once for Pressed)
        Completed = 1 << 3, // stopped after firing
        Canceled = 1 << 4,  // stopped without firing (a hold let go early)
    };
    inline InputActionEvent operator|(InputActionEvent a, InputActionEvent b) { return static_cast<InputActionEvent>(static_cast<uint8_t>(a) | static_cast<uint8_t>(b)); }
    inline bool HasEvent(InputActionEvent events, InputActionEvent e) { return (static_cast<uint8_t>(events) & static_cast<uint8_t>(e)) != 0; }

    // An input action asset's data (.ninputaction).
    struct InputActionData
    {
        std::string Description;
        InputValueType ValueType = InputValueType::Bool;
        InputAccumulation Accumulation = InputAccumulation::Sum;
        // A key this action uses (while it is actuated) is not passed to lower-priority contexts.
        bool ConsumeInput = true;
        // Used by every mapping of the action that has none of its own (mapping modifiers run first, then these).
        std::vector<InputTrigger> Triggers;
        std::vector<InputModifier> Modifiers;
        bool operator==(const InputActionData&) const = default;
    };

    // One key -> action line of a mapping context.
    struct InputKeyMapping
    {
        uint64_t Action = 0; // the action asset's handle
        Key BoundKey = Key::None;
        std::vector<InputModifier> Modifiers;
        std::vector<InputTrigger> Triggers;
        // Set: players may rebind this line, by this name ("Jump", "MoveForward"); a game's controls menu lists these.
        std::string PlayerMappableName;
        std::string DisplayName; // what a controls menu shows ("Move Forward"); the mappable name when empty
        bool operator==(const InputKeyMapping&) const = default;
    };

    // An input mapping context asset's data (.ninputcontext).
    struct InputMappingContextData
    {
        std::string Description;
        std::vector<InputKeyMapping> Mappings;
        bool operator==(const InputMappingContextData&) const = default;
    };

    // A player's own keys (rebinding): the mappable name -> the key the player chose instead of the context's. Saved per player
    // (PlayerInputBindings in the player's settings folder).
    struct PlayerKeyBindings
    {
        std::map<std::string, Key> Keys;
        bool operator==(const PlayerKeyBindings&) const = default;
    };

    // An action's state for scripts (PlayerInput::GetAction).
    struct InputActionState
    {
        InputVector Value;                  // the action's value this frame (summed over its keys, after modifiers)
        InputTriggerState State = InputTriggerState::None;
        InputActionEvent Events = InputActionEvent::None; // this frame's
        float ElapsedSeconds = 0.0f;        // since it Started (0 while None)
        float TriggeredSeconds = 0.0f;      // how long it has been Triggered without a break (0 its first Triggered frame)
    };

    // One player's input: the active mapping contexts (with priorities), the player's own key bindings, and the actions' states,
    // updated by Evaluate once a frame. Actions and contexts are looked up through the functions given (assets in the engine, plain
    // data in the tests); a context or action that is missing is skipped.
    class PlayerInput
    {
    public:
        using ContextLookup = std::function<const InputMappingContextData*(uint64_t)>;
        using ActionLookup = std::function<const InputActionData*(uint64_t)>;

        void SetLookups(ContextLookup contexts, ActionLookup actions)
        {
            m_Contexts = std::move(contexts);
            m_Actions = std::move(actions);
        }

        // Higher priority first; a context added again only gets its new priority. Removing ends its actions next frame (Completed /
        // Canceled as their keys let go of them).
        void AddContext(uint64_t context, int priority);
        void RemoveContext(uint64_t context);
        bool HasContext(uint64_t context) const;
        void ClearContexts();
        struct ActiveContext
        {
            uint64_t Context = 0;
            int Priority = 0;
            uint64_t Order = 0; // added later wins a tie
        };
        const std::vector<ActiveContext>& GetContexts() const { return m_Active; }

        // The gamepad this player reads (a slot), or kAnyGamepad (the first player of a single-player game: any pad).
        void SetGamepad(int slot) { m_Gamepad = slot; }
        int GetGamepad() const { return m_Gamepad; }

        PlayerKeyBindings& GetBindings() { return m_Bindings; }
        const PlayerKeyBindings& GetBindings() const { return m_Bindings; }
        // The key a mapping uses for this player: the player's own for a mappable name, else the context's.
        Key EffectiveKey(const InputKeyMapping& mapping) const;

        // One frame: reads the device state (already advanced with BeginFrame), runs every active context's mappings through their
        // modifiers and triggers, and updates the actions' states and events. dt in seconds. `enabled` false reads every key as up
        // (the editor's viewport not having the game's input): actions end as they would when their keys let go.
        void Evaluate(const InputDeviceState& devices, float dt, bool enabled = true);

        // The action's state this frame (all zero for an action no active context maps).
        const InputActionState& GetAction(uint64_t action) const;
        // Every action an active context mapped this frame or the one before.
        const std::unordered_map<uint64_t, InputActionState>& GetActions() const { return m_States; }

        // Forgets every action's state and the triggers' timers (Play stopped); the contexts and bindings stay.
        void ResetStates();

    private:
        struct TriggerMemory
        {
            bool WasActuated = false;
            float HeldSeconds = 0.0f;
            bool Fired = false; // (a one-shot hold that already fired while still held)
        };
        struct MappingMemory
        {
            std::vector<TriggerMemory> Triggers;
        };

        InputTriggerState RunTriggers(const std::vector<InputTrigger>& triggers, std::vector<TriggerMemory>& memory,
                                      const InputVector& value, float dt) const;

        ContextLookup m_Contexts;
        ActionLookup m_Actions;
        std::vector<ActiveContext> m_Active;
        uint64_t m_NextOrder = 1;
        int m_Gamepad = InputDeviceState::kAnyGamepad;
        PlayerKeyBindings m_Bindings;
        std::unordered_map<uint64_t, InputActionState> m_States;
        // Per (context, mapping index): the triggers' timers.
        std::map<std::pair<uint64_t, size_t>, MappingMemory> m_MappingMemory;
    };

    // A key's value turned into an action's value type (a button's 1 is X; an Axis1D action keeps X).
    InputVector KeyValueForAction(const InputVector& keyValue, InputValueType type);

    // The mappable names an action set of contexts offers, each with its context's key -- a controls menu's rows. In context order,
    // a name once.
    struct MappableKey
    {
        std::string Name;
        std::string DisplayName;
        uint64_t Action = 0;
        Key DefaultKey = Key::None;
    };
    std::vector<MappableKey> CollectMappableKeys(const std::vector<const InputMappingContextData*>& contexts);
}

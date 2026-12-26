#include "InputAction.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace Nox
{
    namespace
    {
        float Length(const InputVector& v) { return std::sqrt(v.LengthSquared()); }

        float DeadZoneValue(float value, float lower, float upper)
        {
            const float magnitude = std::fabs(value);
            if (magnitude <= lower)
                return 0.0f;
            const float range = std::max(upper - lower, 1e-6f);
            const float scaled = std::min((magnitude - lower) / range, 1.0f);
            return value < 0.0f ? -scaled : scaled;
        }
    }

    InputVector InputModifier::Apply(const InputVector& value) const
    {
        switch (Type)
        {
        case InputModifierType::DeadZone:
        {
            if (DeadZone == InputDeadZoneKind::Axial)
                return { DeadZoneValue(value.X, Lower, Upper), DeadZoneValue(value.Y, Lower, Upper), DeadZoneValue(value.Z, Lower, Upper) };
            const float length = Length(value);
            if (length <= Lower || length == 0.0f)
                return {};
            const float scaled = DeadZoneValue(length, Lower, Upper);
            const float factor = scaled / length;
            return { value.X * factor, value.Y * factor, value.Z * factor };
        }
        case InputModifierType::Negate:
            return { NegateX ? -value.X : value.X, NegateY ? -value.Y : value.Y, NegateZ ? -value.Z : value.Z };
        case InputModifierType::Swizzle:
            switch (Order)
            {
            case InputSwizzleOrder::YXZ: return { value.Y, value.X, value.Z };
            case InputSwizzleOrder::ZYX: return { value.Z, value.Y, value.X };
            case InputSwizzleOrder::XZY: return { value.X, value.Z, value.Y };
            case InputSwizzleOrder::YZX: return { value.Y, value.Z, value.X };
            case InputSwizzleOrder::ZXY: return { value.Z, value.X, value.Y };
            }
            return value;
        case InputModifierType::Scale:
            return { value.X * Scale.X, value.Y * Scale.Y, value.Z * Scale.Z };
        }
        return value;
    }

    InputVector KeyValueForAction(const InputVector& keyValue, InputValueType type)
    {
        switch (type)
        {
        case InputValueType::Bool: return { keyValue.LengthSquared() > 0.0f ? Length(keyValue) : 0.0f, 0.0f, 0.0f };
        case InputValueType::Axis1D: return { keyValue.X, 0.0f, 0.0f };
        case InputValueType::Axis2D: return { keyValue.X, keyValue.Y, 0.0f };
        case InputValueType::Axis3D: return keyValue;
        }
        return keyValue;
    }

    // ---------------------------------------------------------------------------------------------------------------------------
    // Contexts

    void PlayerInput::AddContext(uint64_t context, int priority)
    {
        for (ActiveContext& active : m_Active)
        {
            if (active.Context == context)
            {
                active.Priority = priority;
                std::stable_sort(m_Active.begin(), m_Active.end(), [](const ActiveContext& a, const ActiveContext& b)
                                 { return a.Priority != b.Priority ? a.Priority > b.Priority : a.Order > b.Order; });
                return;
            }
        }
        m_Active.push_back({ context, priority, m_NextOrder++ });
        std::stable_sort(m_Active.begin(), m_Active.end(), [](const ActiveContext& a, const ActiveContext& b)
                         { return a.Priority != b.Priority ? a.Priority > b.Priority : a.Order > b.Order; });
    }

    void PlayerInput::RemoveContext(uint64_t context)
    {
        std::erase_if(m_Active, [context](const ActiveContext& active) { return active.Context == context; });
        std::erase_if(m_MappingMemory, [context](const auto& entry) { return entry.first.first == context; });
    }

    bool PlayerInput::HasContext(uint64_t context) const
    {
        return std::any_of(m_Active.begin(), m_Active.end(), [context](const ActiveContext& active) { return active.Context == context; });
    }

    void PlayerInput::ClearContexts()
    {
        m_Active.clear();
        m_MappingMemory.clear();
    }

    Key PlayerInput::EffectiveKey(const InputKeyMapping& mapping) const
    {
        if (!mapping.PlayerMappableName.empty())
            if (const auto found = m_Bindings.Keys.find(mapping.PlayerMappableName); found != m_Bindings.Keys.end())
                return found->second;
        return mapping.BoundKey;
    }

    void PlayerInput::ResetStates()
    {
        m_States.clear();
        m_MappingMemory.clear();
    }

    const InputActionState& PlayerInput::GetAction(uint64_t action) const
    {
        static const InputActionState kNone{};
        const auto found = m_States.find(action);
        return found == m_States.end() ? kNone : found->second;
    }

    // ---------------------------------------------------------------------------------------------------------------------------
    // Triggers

    InputTriggerState PlayerInput::RunTriggers(const std::vector<InputTrigger>& triggers, std::vector<TriggerMemory>& memory,
                                               const InputVector& value, float dt) const
    {
        static const std::vector<InputTrigger> kImplicitDown{ InputTrigger{} };
        const std::vector<InputTrigger>& list = triggers.empty() ? kImplicitDown : triggers;
        memory.resize(list.size());
        InputTriggerState best = InputTriggerState::None;
        const float length = Length(value);
        for (size_t i = 0; i < list.size(); ++i)
        {
            const InputTrigger& trigger = list[i];
            TriggerMemory& state = memory[i];
            const bool actuated = length >= std::max(trigger.ActuationThreshold, 1e-6f);
            InputTriggerState result = InputTriggerState::None;
            switch (trigger.Type)
            {
            case InputTriggerType::Down:
                result = actuated ? InputTriggerState::Triggered : InputTriggerState::None;
                break;
            case InputTriggerType::Pressed:
                result = actuated && !state.WasActuated ? InputTriggerState::Triggered : InputTriggerState::None;
                break;
            case InputTriggerType::Released:
                if (actuated)
                    result = InputTriggerState::Ongoing;
                else if (state.WasActuated)
                    result = InputTriggerState::Triggered;
                break;
            case InputTriggerType::Hold:
                if (actuated)
                {
                    state.HeldSeconds += dt;
                    if (state.HeldSeconds >= trigger.HoldTime)
                    {
                        result = trigger.OneShot && state.Fired ? InputTriggerState::None : InputTriggerState::Triggered;
                        state.Fired = true;
                    }
                    else
                        result = InputTriggerState::Ongoing;
                }
                break;
            case InputTriggerType::HoldAndRelease:
                if (actuated)
                {
                    state.HeldSeconds += dt;
                    result = InputTriggerState::Ongoing;
                }
                else if (state.WasActuated && state.HeldSeconds >= trigger.HoldTime)
                    result = InputTriggerState::Triggered;
                break;
            case InputTriggerType::Tap:
                if (actuated)
                {
                    // (the press's own frame counts as 0: a tap of one frame at a low frame rate is still a tap)
                    if (state.WasActuated)
                        state.HeldSeconds += dt;
                    result = state.HeldSeconds <= trigger.TapTime ? InputTriggerState::Ongoing : InputTriggerState::None;
                }
                else if (state.WasActuated && state.HeldSeconds <= trigger.TapTime)
                    result = InputTriggerState::Triggered;
                break;
            }
            if (!actuated)
            {
                state.HeldSeconds = 0.0f;
                state.Fired = false;
            }
            state.WasActuated = actuated;
            best = std::max(best, result);
        }
        return best;
    }

    // ---------------------------------------------------------------------------------------------------------------------------
    // A frame

    void PlayerInput::Evaluate(const InputDeviceState& devices, float dt, bool enabled)
    {
        struct Gathered
        {
            InputVector Value;
            InputTriggerState State = InputTriggerState::None;
            bool Mapped = false;
            bool First = true;
        };
        std::unordered_map<uint64_t, Gathered> gathered;
        std::set<uint16_t> consumed; // keys a higher context's actuated, consuming action took

        for (const ActiveContext& active : m_Active)
        {
            const InputMappingContextData* context = m_Contexts ? m_Contexts(active.Context) : nullptr;
            if (!context)
                continue;
            std::set<uint16_t> consumedHere;
            for (size_t index = 0; index < context->Mappings.size(); ++index)
            {
                const InputKeyMapping& mapping = context->Mappings[index];
                const InputActionData* action = m_Actions ? m_Actions(mapping.Action) : nullptr;
                if (!action)
                    continue;
                const Key key = EffectiveKey(mapping);
                const uint16_t keyValue = static_cast<uint16_t>(key);
                Gathered& out = gathered[mapping.Action];
                out.Mapped = true;

                InputVector value;
                if (enabled && key != Key::None && !consumed.contains(keyValue))
                    value = devices.GetValue(key, m_Gamepad);
                value = KeyValueForAction(value, action->ValueType == InputValueType::Bool ? InputValueType::Axis3D : action->ValueType);
                for (const InputModifier& modifier : mapping.Modifiers)
                    value = modifier.Apply(value);
                for (const InputModifier& modifier : action->Modifiers)
                    value = modifier.Apply(value);
                value = KeyValueForAction(value, action->ValueType);

                MappingMemory& memory = m_MappingMemory[{ active.Context, index }];
                const std::vector<InputTrigger>& triggers = !mapping.Triggers.empty() ? mapping.Triggers : action->Triggers;
                const InputTriggerState state = RunTriggers(triggers, memory.Triggers, value, dt);

                if (action->Accumulation == InputAccumulation::Sum || out.First)
                {
                    out.Value.X += value.X;
                    out.Value.Y += value.Y;
                    out.Value.Z += value.Z;
                }
                else
                {
                    if (std::fabs(value.X) > std::fabs(out.Value.X)) out.Value.X = value.X;
                    if (std::fabs(value.Y) > std::fabs(out.Value.Y)) out.Value.Y = value.Y;
                    if (std::fabs(value.Z) > std::fabs(out.Value.Z)) out.Value.Z = value.Z;
                }
                out.First = false;
                out.State = std::max(out.State, state);
                if (action->ConsumeInput && key != Key::None && !value.IsZero())
                    consumedHere.insert(keyValue);
            }
            consumed.insert(consumedHere.begin(), consumedHere.end());
        }

        // Actions no context maps any more end too (their last state was not None: Completed / Canceled once, then forgotten).
        for (auto& [action, state] : m_States)
            gathered.try_emplace(action);

        for (auto& [action, now] : gathered)
        {
            InputActionState& state = m_States[action];
            const InputTriggerState previous = state.State;
            InputActionEvent events = InputActionEvent::None;
            switch (now.State)
            {
            case InputTriggerState::None:
                if (previous == InputTriggerState::Ongoing)
                    events = InputActionEvent::Canceled;
                else if (previous == InputTriggerState::Triggered)
                    events = InputActionEvent::Completed;
                break;
            case InputTriggerState::Ongoing:
                events = previous == InputTriggerState::None ? InputActionEvent::Started | InputActionEvent::Ongoing : InputActionEvent::Ongoing;
                break;
            case InputTriggerState::Triggered:
                events = previous == InputTriggerState::None ? InputActionEvent::Started | InputActionEvent::Triggered : InputActionEvent::Triggered;
                break;
            }
            if (now.State == InputTriggerState::None)
            {
                state.ElapsedSeconds = 0.0f;
                state.TriggeredSeconds = 0.0f;
            }
            else
            {
                state.ElapsedSeconds = previous == InputTriggerState::None ? 0.0f : state.ElapsedSeconds + dt;
                state.TriggeredSeconds = now.State == InputTriggerState::Triggered && previous == InputTriggerState::Triggered
                    ? state.TriggeredSeconds + dt : 0.0f;
            }
            state.Value = now.Value;
            state.State = now.State;
            state.Events = events;
        }
        // Unmapped and quiet: dropped (a removed context's actions, once they ended).
        std::erase_if(m_States, [&](const auto& entry)
        {
            const auto found = gathered.find(entry.first);
            return found != gathered.end() && !found->second.Mapped && entry.second.State == InputTriggerState::None &&
                   entry.second.Events == InputActionEvent::None;
        });
    }

    std::vector<MappableKey> CollectMappableKeys(const std::vector<const InputMappingContextData*>& contexts)
    {
        std::vector<MappableKey> out;
        std::set<std::string> seen;
        for (const InputMappingContextData* context : contexts)
        {
            if (!context)
                continue;
            for (const InputKeyMapping& mapping : context->Mappings)
            {
                if (mapping.PlayerMappableName.empty() || !seen.insert(mapping.PlayerMappableName).second)
                    continue;
                out.push_back({ mapping.PlayerMappableName, mapping.DisplayName.empty() ? mapping.PlayerMappableName : mapping.DisplayName,
                                mapping.Action, mapping.BoundKey });
            }
        }
        return out;
    }
}

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <glm/glm.hpp>

#include "NoxCore/Core/UUID.h"

namespace Nox
{
    enum class ScriptLanguage : uint8_t { DotNet, Lua };
    enum class ScriptCallback : uint8_t { Create, Update, Destroy, AfterReload, FixedUpdate, LateUpdate };
    // Physics callbacks of EntityBehaviour (their numbers are Nox.PhysicsScriptEvent's; an instance's callback mask has bit 8 + number
    // when its class implements it).
    enum class PhysicsScriptEvent : uint8_t
    {
        CollisionEnter2D, CollisionExit2D, TriggerEnter2D, TriggerExit2D,
        CollisionEnter, CollisionExit, TriggerEnter, TriggerExit
    };
    enum class ScriptFieldType : uint8_t { Bool, Int, UInt, Long, ULong, Float, Double, String, Vector3, Entity, Enum };

    struct ScriptInstanceHandle
    {
        uint64_t ID = 0;
        uint32_t Generation = 0;
        explicit operator bool() const { return ID != 0; }
    };

    using ScriptValue = std::variant<std::monostate, bool, int32_t, uint32_t,
        int64_t, uint64_t, float, double, glm::vec2, glm::vec3, glm::vec4,
        std::string, UUID>;

    struct ScriptFieldInfo
    {
        std::string Name;
        ScriptFieldType Type;
        ScriptValue DefaultValue;
        bool DisallowSelf = false;
        // [Expose(Unit = "...")] (docs/plans/Units_And_World_Tools_Plan_2026.md): "cm", "m", "cm/s", "m/s", "km/h", or empty for a value
        // that is not a length/speed. The Inspector shows and edits the field in this unit; the script still sees the raw value.
        std::string Unit;
        // [Expose(Tooltip, Min, Max, ReadOnly)]: the Inspector's hint, its range (Min == Max: none; in Unit when one is set) and
        // whether it only shows the value.
        std::string Tooltip;
        float Min = 0.0f;
        float Max = 0.0f;
        bool ReadOnly = false;
        // True when reflected from a C# property ([Expose] public T Prop { get; set; }) rather than a field.
        bool IsProperty = false;
        // ScriptFieldType::Enum: (display name, numeric value) pairs and underlying enum byte size (1, 2, 4, or 8).
        std::vector<std::pair<std::string, int64_t>> EnumOptions;
        uint8_t EnumByteSize = 4;
    };

    struct ScriptEventInfo
    {
        std::string Name;
        std::string HandlerType;
        std::string Tooltip;
    };

    // Ordered simulation phases for C++ and C# ISimulationSystem hooks (GS0 / GS1).
    enum class SimPhase : int32_t
    {
        PrePhysics = 0,
        Physics = 1,
        PostPhysics = 2,
        Simulation = 3,
        LateSimulation = 4,
        RenderSync = 5
    };

    // Immutable per-tick timing data passed to ISimulationSystem::OnSimTick (matches Nox.SimTickContext).
    struct SimTickContext
    {
        uint64_t TickIndex = 0;
        double FixedDelta = 0.0;
        double ElapsedTime = 0.0;
        float TimeScale = 1.0f;
        float InterpolationAlpha = 0.0f;
    };
}

#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "ScriptTypes.h"

namespace Nox
{
    class Scene;

    class IScriptBackend
    {
    public:
        virtual ~IScriptBackend() = default;
        virtual ScriptLanguage GetLanguage() const = 0;
        virtual bool Initialize(const std::filesystem::path& runtimeDirectory) = 0;
        virtual void Shutdown() = 0;
        // Loads the assemblies in place of the module loaded before, which goes first with its instances (a .NET backend cannot
        // keep two: unloading one clears the runtime's type cache for both). A failed load brings the module before back and
        // returns false. Every load, the restored one too, is a new generation: instance handles of the one before stop
        // working, so the caller makes the instances again whenever it called this.
        virtual bool LoadModule(const std::filesystem::path& coreAssembly,
                                const std::filesystem::path& gameAssembly,
                                const std::filesystem::path& editorAssembly = {}) = 0;
        // The last LoadModule failed because its Nox.ScriptCore is of another version of the script API than this engine.
        virtual bool IsModuleOutdated() const { return false; }
        virtual bool HasEditorAssembly() const { return false; }
        // Waits for the scripts' background jobs (Nox.Jobs) before their code is unloaded; false if some still run after
        // timeoutMilliseconds.
        virtual bool WaitForJobs(uint32_t timeoutMilliseconds) = 0;
        // The loaded module goes (its instances, types and load context) and none comes; the runtime stays for the next LoadModule
        // (the editor going back to the Project Manager: a .NET runtime cannot be started twice in one process).
        virtual void UnloadModule() = 0;
        // Blocks until a debugger for the scripts attaches (at most timeoutMilliseconds); true once one is.
        virtual bool WaitForDebugger(uint32_t timeoutMilliseconds) = 0;
        virtual bool HasType(std::string_view fullName) const = 0;
        virtual std::vector<ScriptFieldInfo> GetExposedFields(std::string_view fullName) const = 0;
        virtual std::vector<ScriptEventInfo> GetExposedEvents(std::string_view fullName) const = 0;
        virtual std::vector<std::string> GetCallableMethods(std::string_view fullName) const = 0;
        virtual bool SubscribeEvent(ScriptInstanceHandle source, std::string_view eventName,
                                    ScriptInstanceHandle target, std::string_view targetMethod) = 0;
        virtual ScriptInstanceHandle CreateInstance(std::string_view fullName, UUID entity) = 0;
        virtual void SetEntityField(ScriptInstanceHandle instance, std::string_view fieldName, UUID entity) = 0;
        virtual void SetFieldValue(ScriptInstanceHandle instance, std::string_view fieldName, const ScriptValue& value) = 0;
        // The current value of an exposed field (monostate for an unknown instance or field); Entity fields as their UUID.
        virtual ScriptValue GetFieldValue(ScriptInstanceHandle instance, std::string_view fieldName, ScriptFieldType type) const = 0;
        // The class an instance was created from (empty for an unknown or stale handle).
        virtual std::string GetInstanceClass(ScriptInstanceHandle instance) const = 0;
        virtual void DestroyInstance(ScriptInstanceHandle instance) = 0;
        virtual void Invoke(ScriptInstanceHandle instance, ScriptCallback callback, float argument = 0.0f) = 0;
        // Whether the instance's class implements an optional callback (FixedUpdate, LateUpdate); the others always count.
        virtual bool Implements(ScriptInstanceHandle instance, ScriptCallback callback) const = 0;
        // A method of the script taking one string (e.g. OnAnimationEvent(string name)).
        virtual void InvokeWithString(ScriptInstanceHandle instance, std::string_view method, std::string_view argument) = 0;
        // OnCollisionEnter, OnTriggerExit2D, ...: only classes that implement it are called. The point is in world units.
        virtual void InvokePhysicsEvent(ScriptInstanceHandle instance, PhysicsScriptEvent event, UUID other, const glm::dvec3& point,
                                        const glm::vec3& normal, float impactSpeed) = 0;
        virtual void SetSceneContext(Scene* scene) = 0;

        // Networking (docs/plans/Networking_Plan_2026-11.md, NET2): the scripts encode and decode their own values (Nox.NetCodec); the
        // engine moves the bytes. [Replicated] fields in the class's order (by name).
        virtual uint32_t GetReplicatedFieldCount(ScriptInstanceHandle instance) = 0;
        // Each replicated field's encoded value (cleared first; nothing for a class without any).
        virtual void WriteReplicated(ScriptInstanceHandle instance, std::vector<std::vector<uint8_t>>& fields) = 0;
        // Sets fields from records (u16 field index, u16 length, the bytes; little-endian), then calls their OnRep methods.
        virtual void ReadReplicated(ScriptInstanceHandle instance, std::span<const uint8_t> records) = 0;
        // Calls the RPC method (its index among the class's RPCs, by name) with its encoded arguments; the script checks that the
        // method is of this kind (0 ServerRpc, 1 ClientRpc, 2 MulticastRpc).
        virtual void InvokeRpc(ScriptInstanceHandle instance, uint8_t kind, uint32_t method, std::span<const uint8_t> arguments) = 0;
        // Nox.Network's events: 0 a client joined, 1 a client left (on the server).
        virtual void RaiseNetworkEvent(int32_t event, uint32_t client) = 0;

        // Project-level ISimulationSystem lifecycle hooks (GS0 / GS1).
        virtual uint32_t GetSimulationSystemCount() const { return 0; }
        // Timer and Tween of the scripts (Nox.ScriptClock): Tick before the scripts' OnUpdate with the frame's seconds in the game's and in real
        // time, ShowNew after it, Clear when Play starts and stops.
        enum class ScriptClockStep { Tick = 0, ShowNew, Clear };
        virtual void StepScriptClock(ScriptClockStep step, float scaledDelta = 0.0f, float unscaledDelta = 0.0f) {}
        virtual void StartSimulationSystems() {}
        virtual void TickSimulationSystems(SimPhase phase, const SimTickContext& ctx) {}
        virtual void StopSimulationSystems() {}
    };
}

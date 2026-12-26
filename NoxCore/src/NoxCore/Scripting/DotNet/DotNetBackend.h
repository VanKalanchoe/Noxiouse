#pragma once

#include <filesystem>
#include <memory>
#include <unordered_map>
#include <Coral/HostInstance.hpp>

#include "NoxCore/Console/Console.h"
#include "NoxCore/Scripting/IScriptBackend.h"

namespace Nox
{
    class DotNetBackend final : public IScriptBackend
    {
    public:
        ScriptLanguage GetLanguage() const override { return ScriptLanguage::DotNet; }
        bool Initialize(const std::filesystem::path& runtimeDirectory) override;
        void Shutdown() override;
        bool LoadModule(const std::filesystem::path& coreAssembly,
                        const std::filesystem::path& gameAssembly,
                        const std::filesystem::path& editorAssembly = {}) override;
        bool HasEditorAssembly() const override { return m_EditorAssembly != nullptr; }
        bool IsModuleOutdated() const override { return m_ModuleOutdated; }
        bool WaitForJobs(uint32_t timeoutMilliseconds) override;
        bool WaitForDebugger(uint32_t timeoutMilliseconds) override;
        // Nox.ScriptApi.Version (ScriptApi.cs) this engine's internal calls match.
        static constexpr int32_t kScriptApiVersion = 35;
        bool HasType(std::string_view fullName) const override;
        std::vector<ScriptFieldInfo> GetExposedFields(std::string_view fullName) const override;
        std::vector<ScriptEventInfo> GetExposedEvents(std::string_view fullName) const override;
        std::vector<std::string> GetCallableMethods(std::string_view fullName) const override;
        bool SubscribeEvent(ScriptInstanceHandle source, std::string_view eventName,
                            ScriptInstanceHandle target, std::string_view targetMethod) override;
        ScriptInstanceHandle CreateInstance(std::string_view fullName, UUID entity) override;
        void SetEntityField(ScriptInstanceHandle instance, std::string_view fieldName, UUID entity) override;
        void SetFieldValue(ScriptInstanceHandle instance, std::string_view fieldName, const ScriptValue& value) override;
        ScriptValue GetFieldValue(ScriptInstanceHandle instance, std::string_view fieldName, ScriptFieldType type) const override;
        std::string GetInstanceClass(ScriptInstanceHandle instance) const override;
        void DestroyInstance(ScriptInstanceHandle instance) override;
        void Invoke(ScriptInstanceHandle instance, ScriptCallback callback, float argument = 0.0f) override;
        bool Implements(ScriptInstanceHandle instance, ScriptCallback callback) const override;
        void InvokeWithString(ScriptInstanceHandle instance, std::string_view method, std::string_view argument) override;
        void InvokePhysicsEvent(ScriptInstanceHandle instance, PhysicsScriptEvent event, UUID other, const glm::dvec3& point,
                                const glm::vec3& normal, float impactSpeed) override;
        void SetSceneContext(Scene* scene) override;
        uint32_t GetReplicatedFieldCount(ScriptInstanceHandle instance) override;
        void WriteReplicated(ScriptInstanceHandle instance, std::vector<std::vector<uint8_t>>& fields) override;
        void ReadReplicated(ScriptInstanceHandle instance, std::span<const uint8_t> records) override;
        void InvokeRpc(ScriptInstanceHandle instance, uint8_t kind, uint32_t method, std::span<const uint8_t> arguments) override;
        void RaiseNetworkEvent(int32_t event, uint32_t client) override;
        uint32_t GetSimulationSystemCount() const override { return m_SimulationSystemCount; }
        void StepScriptClock(ScriptClockStep step, float scaledDelta, float unscaledDelta) override;
        void StartSimulationSystems() override;
        void TickSimulationSystems(SimPhase phase, const SimTickContext& ctx) override;
        void StopSimulationSystems() override;

    private:
        struct Instance { uint32_t Generation; Coral::ManagedObject Object; std::string ClassName; int32_t CallbackMask = 0; };
        Instance* FindInstance(ScriptInstanceHandle handle);
        const ScriptFieldInfo* FindExposedField(std::string_view className, std::string_view fieldName) const;
        void ClearModule();
    public:
        void UnloadModule() override;
    private:
        void RegisterInternalCalls(Coral::ManagedAssembly& coreAssembly);

        Coral::HostInstance m_Host;
        std::unique_ptr<Coral::AssemblyLoadContext> m_LoadContext;
        Coral::ManagedAssembly* m_CoreAssembly = nullptr;
        Coral::ManagedAssembly* m_GameAssembly = nullptr;
        Coral::ManagedAssembly* m_EditorAssembly = nullptr;
        uint32_t m_SimulationSystemCount = 0;
        std::unordered_map<std::string, const Coral::Type*> m_Types;
        std::unordered_map<std::string, std::vector<ScriptFieldInfo>> m_ExposedFields;
        std::unordered_map<std::string, std::vector<ScriptEventInfo>> m_ExposedEvents;
        std::unordered_map<std::string, std::vector<std::string>> m_CallableMethods;
        // The scripts' [ConsoleCommand] methods in the engine console (Nox.ConsoleCommands), while their module is loaded.
        void RegisterScriptConsoleCommands();
        std::vector<Console::Registration> m_ScriptCommands;
        std::unordered_map<std::string, int32_t> m_CallbackMasks; // per class (EntityBehaviour.GetCallbackMask)
        std::unordered_map<std::string, uint32_t> m_ReplicatedFieldCounts; // per class (EntityBehaviour.NetReplicatedFieldCount)
        std::vector<uint8_t> m_NetBuffer = std::vector<uint8_t>(4096); // the scripts write their replicated fields into it
        std::unordered_map<uint64_t, std::unique_ptr<Instance>> m_Instances;
        std::filesystem::path m_CorePath, m_GamePath, m_EditorPath;
        uint32_t m_LoadContextCount = 0; // names each load context apart: the old one is still loaded while the new one loads
        bool m_ModuleOutdated = false; // (IsModuleOutdated)
        Scene* m_Scene = nullptr;
        uint64_t m_NextInstanceID = 1;
        uint32_t m_Generation = 1;
    };
}

#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include "ScriptTypes.h"

namespace Nox
{
    class IScriptBackend;
    class Scene;
    class Entity;

    class ScriptEngine
    {
    public:
        // stageAssemblies (the editor): load copies of the assemblies, so a build can overwrite its output while they are loaded.
        static bool Initialize(const std::filesystem::path& executableDirectory, bool stageAssemblies = false);
        static bool IsInitialized() { return s_Backend != nullptr; }
        // Where FindAssemblies looks, for a program that finds and builds scripts but runs none (NoxEditor --package).
        static void SetExecutableDirectory(const std::filesystem::path& directory) { s_ExecutableDirectory = directory; }
        static void Shutdown();
        // The project's assembly goes, the .NET runtime stays (the editor going back to the Project Manager; the next project's
        // OpenProject loads its own with LoadProjectAssembly). Shutdown ends the runtime for good (the program ends).
        static void UnloadProjectAssembly();
        // The active project's script assembly (and Nox.ScriptCore): the newest of the one next to the executable
        // (Scripts/<Name>/<Name>.dll: the editor's CMake build, a packaged game), the project's ScriptModulePath, and the
        // project's own build (Binaries/Scripts/<Name>.dll; bin/<config>/ beside a .csproj made before 2026-12-18).
        static bool LoadProjectAssembly();
        // The project's script assembly name: the file name of ProjectConfig::ScriptModulePath, else the project's name.
        static std::string GetProjectAssemblyName();
        // The project's C# project: the .csproj in the scripts folder (Project::GetActiveScriptsDirectory, not its Editor/; named like the assembly, else the first).
        static std::filesystem::path GetProjectScriptsProject();
        // Optional editor-only C# project in the scripts folder's Editor/ (GS0: loaded only by NoxEditor, stripped by GamePackager).
        static std::filesystem::path GetProjectEditorScriptsProject();
        // Where LoadProjectAssembly would load Nox.ScriptCore and the game assembly from (built files, not staged copies).
        static bool FindAssemblies(std::filesystem::path& coreAssembly, std::filesystem::path& gameAssembly);
        // Optional built editor-only script assembly (empty / false in NoxRuntime or when the project has no Editor scripts).
        static bool FindEditorAssembly(std::filesystem::path& editorAssembly);
        static bool HasEditorAssembly();
        static bool ReloadAssembly();
        static void OnRuntimeStart(Scene* scene);
        // Script > Wait for Debugger: the next Play waits (up to 60 s) for a .NET debugger before the first OnCreate.
        static void SetWaitForDebugger(bool wait) { s_WaitForDebugger = wait; }
        static bool GetWaitForDebugger() { return s_WaitForDebugger; }
        static void OnRuntimeStop();
        // Project-level ISimulationSystem lifecycle hooks (GS0 / GS1).
        static uint32_t GetSimulationSystemCount();
        static void OnSimStart();
        static void OnSimTick(SimPhase phase, const SimTickContext& ctx);
        static void OnSimStop();
        static void OnCreateEntity(Entity entity);
        static bool HasInstances(UUID entity); // its scripts have started
        // One more script on an entity of the running scene (Scene::AddScript): its instance is made and its OnCreate called.
        static void OnAddScript(Entity entity, const std::string& className);
        // The scripts' timers and tweens: before the frame's OnUpdate calls, and after them (what they started shows at once).
        static void OnScriptClock(float scaledDelta, float unscaledDelta);
        static void OnScriptClockShowNew();
        static void OnDestroyEntity(Entity entity);
        static void OnUpdateEntity(Entity entity, float deltaTime);
        // The optional callbacks; false when none of the entity's scripts implements it (nothing was called).
        static bool OnFixedUpdateEntity(Entity entity, float fixedDeltaTime);
        static bool OnLateUpdateEntity(Entity entity, float deltaTime);
        // An animation notify (AnimationSequence::Notifies) the entity's animator crossed: OnAnimationEvent(name) on its scripts.
        static void OnAnimationEvent(Entity entity, const std::string& name);
        // A physics callback on the entity's scripts that implement it: what it touches or entered (`other`; at an exit it may be destroyed
        // already), and for a collision's begin the contact's world point (2D: z 0), the normal (pointing at this entity) and how fast
        // they hit (world units per second).
        static void OnPhysicsEvent(Entity entity, PhysicsScriptEvent event, UUID other, const glm::dvec3& point = glm::dvec3(0.0),
                                   const glm::vec3& normal = glm::vec3(0.0f), float impactSpeed = 0.0f);
        static bool EntityClassExists(std::string_view fullName);
        // Networking (NET2): an entity's script instances (in the order of its ScriptComponent's scripts; null: none), and the
        // backend that reads and writes their replicated fields and calls their RPCs.
        static const std::vector<ScriptInstanceHandle>* GetInstances(UUID entity)
        {
            auto found = s_Instances.find(entity);
            return found != s_Instances.end() ? &found->second : nullptr;
        }
        static IScriptBackend* GetBackend() { return s_Backend.get(); }
        static std::vector<ScriptFieldInfo> GetExposedFields(std::string_view fullName);
        static std::vector<ScriptEventInfo> GetExposedEvents(std::string_view fullName);
        static std::vector<std::string> GetCallableMethods(std::string_view fullName);
        // Connects all ScriptComponent::EventBindings across the active runtime scene (called after entities are created or reloaded).
        static void BindAllEvents();
    private:
        // Loads them (copies of them when staged). When the newest Nox.ScriptCore is of another version than this engine (one built
        // from newer or older sources than the program), the one that came with the program is taken.
        static bool LoadAssemblies(std::filesystem::path core, std::filesystem::path game, std::filesystem::path editor, bool staged);
        // Exposed field values of an entity's script instances: class -> field -> value (kept across a hot reload).
        using FieldSnapshot = std::unordered_map<std::string, std::unordered_map<std::string, ScriptValue>>;
        static void CreateInstances(Entity entity, const FieldSnapshot* restore);
        static void CreateInstance(Entity entity, const std::string& className, const FieldSnapshot* restore);

        static std::unique_ptr<IScriptBackend> s_Backend;
        static std::unordered_map<UUID, std::vector<ScriptInstanceHandle>> s_Instances;
        static std::filesystem::path s_ExecutableDirectory;
        static bool s_StageAssemblies;
        static bool s_WaitForDebugger;
        static Scene* s_Scene;
    };
}

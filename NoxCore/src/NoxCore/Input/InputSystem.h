#pragma once
#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Core/Timestep.h"
#include "NoxCore/Input/InputAction.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Nox
{
    // The game's input actions while it plays (Unreal's Enhanced Input local player subsystem): one player, the mapping contexts
    // active for it, and its own key bindings.
    //   - Play starts it (Scene::OnRuntimeStart -> BeginPlay): the project's default contexts (Project Settings > Input) go active
    //     and the player's saved bindings (InputBindings.yaml in Project::GetPlayerDataDirectory()) are read. A scene change keeps
    //     both (a context a script added stays, as on Unreal's local player); Play stopping ends it (EndPlay).
    //   - Application calls Update once a frame after Input::BeginFrame: the actions are evaluated over Input::GetGameDevices (the
    //     editor's viewport without the game's input reads as keys up, and MCP's injected keys count).
    //   - Scripts read actions by name ("Jump": an Input Action asset's file name; or its path) and add / remove contexts.
    // Main thread only. Split-screen players (a PlayerInput per local player and gamepad) are not built yet.
    class InputSystem
    {
    public:
        static void BeginPlay();
        static void EndPlay();
        static bool IsPlaying() { return s_Playing; }
        static void Update(Timestep timestep);

        // Contexts. False when the handle is not an Input Mapping Context.
        static bool AddContext(AssetHandle context, int priority);
        static void RemoveContext(AssetHandle context);
        static bool HasContext(AssetHandle context);
        static void ClearContexts();

        // By name (the file name without its extension, "Jump"; case-insensitive when no exact match; then without the IA_ / IMC_ prefix: "Jump" finds IA_Jump) or by path relative to the
        // asset folder ("Input/IA_Jump.ninputaction"). 0 when there is none.
        static AssetHandle FindAction(std::string_view nameOrPath);
        static AssetHandle FindContext(std::string_view nameOrPath);

        // The action's state this frame (zero when no active context maps it, or not playing).
        static const InputActionState& GetAction(AssetHandle action);
        static PlayerInput& GetPlayer() { return s_Player; }

        // Rebinding (a controls menu). A mapping with a Player Mappable Name ("Jump", "MoveForward") can be bound to another key by
        // the player; the choice is saved at once to InputBindings.yaml. The names come from the active contexts and the project's
        // default contexts.
        static std::vector<MappableKey> GetMappableKeys(); // DefaultKey is the context's key; GetBoundKey the player's
        static Key GetBoundKey(std::string_view mappableName);
        static Key GetDefaultKey(std::string_view mappableName);
        static bool Rebind(std::string_view mappableName, Key key);
        static bool ResetBinding(std::string_view mappableName);
        static void ResetAllBindings();
        // Another mappable name already on this key ("" when none): a controls menu asks before taking it.
        static std::string FindConflict(std::string_view mappableName, Key key);

        static std::filesystem::path BindingsPath();
        static bool SaveBindings();
        static bool LoadBindings();

    private:
        static void RefreshCache();
        static std::vector<const InputMappingContextData*> MappableContexts();

        static inline PlayerInput s_Player;
        static inline bool s_Playing = false;
    };
}

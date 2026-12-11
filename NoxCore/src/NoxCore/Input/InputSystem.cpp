#include "InputSystem.h"

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Core/Input.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Input/InputActionSerializer.h"
#include "NoxCore/Input/InputAssets.h"
#include "NoxCore/Input/InputMapEditing.h"
#include "NoxCore/Project/Project.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace Nox
{
    namespace
    {
        // The assets the player's contexts use, refreshed once a frame (an asset the editor saved during Play is read again by the
        // asset manager, and the next frame uses it).
        std::unordered_map<uint64_t, Ref<InputMappingContextAsset>> s_ContextCache;
        std::unordered_map<uint64_t, Ref<InputActionAsset>> s_ActionCache;

        AssetHandle FindByNameOrPath(std::string_view nameOrPath, AssetType type)
        {
            const Ref<Project> project = Project::GetActive();
            if (!project || nameOrPath.empty())
                return 0;
            const std::string text(nameOrPath);
            if (text.find('/') != std::string::npos || text.find('\\') != std::string::npos || text.find('.') != std::string::npos)
                if (const AssetHandle handle = AssetManager::FindHandleByPath(std::filesystem::path(text), type))
                    return handle;
            // The file's name; else ignoring case; else without Unreal's prefix ("Jump" finds IA_Jump, the name Project Settings >
            // Input gives the files it makes). The best match wins; the registry's first of equals.
            AssetHandle best = 0;
            int bestScore = 0;
            for (const auto& [handle, metadata] : project->GetEditorAssetManager()->GetAssetRegistry())
            {
                if (metadata.Type != type)
                    continue;
                const int score = InputNameMatch(metadata.FilePath.stem().string(), text);
                if (score == 3)
                    return handle;
                if (score > bestScore)
                {
                    best = handle;
                    bestScore = score;
                }
            }
            return best;
        }

        Ref<InputMappingContextAsset> LoadContext(AssetHandle handle)
        {
            if (!handle || AssetManager::GetAssetType(handle) != AssetType::InputMappingContext)
                return {};
            return AssetManager::GetAsset<InputMappingContextAsset>(handle);
        }

        Ref<InputActionAsset> LoadAction(AssetHandle handle)
        {
            if (!handle || AssetManager::GetAssetType(handle) != AssetType::InputAction)
                return {};
            return AssetManager::GetAsset<InputActionAsset>(handle);
        }
    }

    void InputSystem::BeginPlay()
    {
        if (s_Playing)
            return; // (a scene change: the contexts and bindings stay)
        s_Playing = true;
        s_Player = PlayerInput();
        s_Player.SetLookups(
            [](uint64_t handle) -> const InputMappingContextData*
            {
                const auto found = s_ContextCache.find(handle);
                return found != s_ContextCache.end() && found->second ? &found->second->Data : nullptr;
            },
            [](uint64_t handle) -> const InputActionData*
            {
                const auto found = s_ActionCache.find(handle);
                return found != s_ActionCache.end() && found->second ? &found->second->Data : nullptr;
            });
        if (const Ref<Project> project = Project::GetActive())
        {
            for (const ProjectInputContext& entry : project->GetConfig().InputContexts)
            {
                if (entry.Context == 0)
                    continue; // (a row whose context is not picked yet)
                if (!AddContext(entry.Context, entry.Priority))
                    NOX_CORE_WARN("Project Settings > Input: default context {} is not an Input Mapping Context in this project",
                                  static_cast<uint64_t>(entry.Context));
            }
        }
        LoadBindings();
        RefreshCache();
    }

    void InputSystem::EndPlay()
    {
        s_Playing = false;
        s_Player = PlayerInput();
        s_ContextCache.clear();
        s_ActionCache.clear();
    }

    void InputSystem::RefreshCache()
    {
        std::unordered_map<uint64_t, Ref<InputMappingContextAsset>> contexts;
        std::unordered_map<uint64_t, Ref<InputActionAsset>> actions;
        for (const PlayerInput::ActiveContext& active : s_Player.GetContexts())
        {
            Ref<InputMappingContextAsset> context = LoadContext(active.Context);
            if (!context)
                continue;
            for (const InputKeyMapping& mapping : context->Data.Mappings)
            {
                if (mapping.Action && !actions.contains(mapping.Action))
                    if (Ref<InputActionAsset> action = LoadAction(mapping.Action))
                        actions.emplace(mapping.Action, std::move(action));
            }
            contexts.emplace(active.Context, std::move(context));
        }
        // An action ending (its context removed) is still looked up once more for its Completed / Canceled frame.
        for (const auto& [handle, state] : s_Player.GetActions())
        {
            if (!actions.contains(handle))
                if (Ref<InputActionAsset> action = LoadAction(handle))
                    actions.emplace(handle, std::move(action));
        }
        s_ContextCache = std::move(contexts);
        s_ActionCache = std::move(actions);
    }

    void InputSystem::Update(Timestep timestep)
    {
        if (!s_Playing)
            return;
        RefreshCache();
        s_Player.Evaluate(Input::GetGameDevices(), timestep.GetSeconds());
    }

    bool InputSystem::AddContext(AssetHandle context, int priority)
    {
        if (!LoadContext(context))
            return false;
        s_Player.AddContext(context, priority);
        if (s_Playing)
            RefreshCache();
        return true;
    }

    void InputSystem::RemoveContext(AssetHandle context) { s_Player.RemoveContext(context); }
    bool InputSystem::HasContext(AssetHandle context) { return s_Player.HasContext(context); }
    void InputSystem::ClearContexts() { s_Player.ClearContexts(); }

    AssetHandle InputSystem::FindAction(std::string_view nameOrPath) { return FindByNameOrPath(nameOrPath, AssetType::InputAction); }
    AssetHandle InputSystem::FindContext(std::string_view nameOrPath) { return FindByNameOrPath(nameOrPath, AssetType::InputMappingContext); }

    const InputActionState& InputSystem::GetAction(AssetHandle action) { return s_Player.GetAction(action); }

    std::vector<const InputMappingContextData*> InputSystem::MappableContexts()
    {
        // The active contexts in priority order, then the project's defaults not active now (a controls menu lists the vehicle's
        // keys while the player walks).
        std::vector<const InputMappingContextData*> out;
        std::vector<uint64_t> seen;
        auto add = [&](uint64_t handle)
        {
            if (std::find(seen.begin(), seen.end(), handle) != seen.end())
                return;
            seen.push_back(handle);
            if (const auto found = s_ContextCache.find(handle); found != s_ContextCache.end() && found->second)
                out.push_back(&found->second->Data);
            else if (Ref<InputMappingContextAsset> context = LoadContext(handle))
            {
                s_ContextCache.emplace(handle, context); // (kept alive for the pointer; the next refresh drops it)
                out.push_back(&s_ContextCache[handle]->Data);
            }
        };
        for (const PlayerInput::ActiveContext& active : s_Player.GetContexts())
            add(active.Context);
        if (const Ref<Project> project = Project::GetActive())
            for (const ProjectInputContext& entry : project->GetConfig().InputContexts)
                add(entry.Context);
        return out;
    }

    std::vector<MappableKey> InputSystem::GetMappableKeys() { return CollectMappableKeys(MappableContexts()); }

    Key InputSystem::GetDefaultKey(std::string_view mappableName)
    {
        for (const MappableKey& key : GetMappableKeys())
            if (key.Name == mappableName)
                return key.DefaultKey;
        return Key::None;
    }

    Key InputSystem::GetBoundKey(std::string_view mappableName)
    {
        const auto& keys = s_Player.GetBindings().Keys;
        if (const auto found = keys.find(std::string(mappableName)); found != keys.end())
            return found->second;
        return GetDefaultKey(mappableName);
    }

    bool InputSystem::Rebind(std::string_view mappableName, Key key)
    {
        if (mappableName.empty() || !IsKnownKey(key))
            return false;
        const std::string name(mappableName);
        if (GetDefaultKey(name) == key)
            s_Player.GetBindings().Keys.erase(name); // (back on the context's own key: nothing to remember)
        else
            s_Player.GetBindings().Keys[name] = key;
        return SaveBindings();
    }

    bool InputSystem::ResetBinding(std::string_view mappableName)
    {
        if (s_Player.GetBindings().Keys.erase(std::string(mappableName)) == 0)
            return true;
        return SaveBindings();
    }

    void InputSystem::ResetAllBindings()
    {
        s_Player.GetBindings().Keys.clear();
        SaveBindings();
    }

    std::string InputSystem::FindConflict(std::string_view mappableName, Key key)
    {
        if (key == Key::None)
            return {};
        for (const MappableKey& other : GetMappableKeys())
            if (other.Name != mappableName && GetBoundKey(other.Name) == key)
                return other.Name;
        return {};
    }

    std::filesystem::path InputSystem::BindingsPath()
    {
        const std::filesystem::path folder = Project::GetPlayerDataDirectory();
        return folder.empty() ? folder : folder / "InputBindings.yaml";
    }

    bool InputSystem::SaveBindings()
    {
        if (Application::IsHeadless())
            return true; // (a server has no player)
        const std::filesystem::path path = BindingsPath();
        if (path.empty())
            return false;
        const std::filesystem::path temporary = std::filesystem::path(path).concat(".tmp");
        {
            std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
            if (!out)
            {
                NOX_CORE_ERROR("Input bindings could not be written to {}", path.generic_string());
                return false;
            }
            out << SerializePlayerKeyBindings(s_Player.GetBindings());
            if (!out)
                return false;
        }
        std::error_code error;
        std::filesystem::rename(temporary, path, error); // (a crash mid-write keeps the old file)
        if (error)
        {
            NOX_CORE_ERROR("Input bindings could not be saved to {}: {}", path.generic_string(), error.message());
            return false;
        }
        return true;
    }

    bool InputSystem::LoadBindings()
    {
        s_Player.GetBindings().Keys.clear();
        if (Application::IsHeadless())
            return true;
        const std::filesystem::path path = BindingsPath();
        std::error_code error;
        if (path.empty() || !std::filesystem::exists(path, error))
            return true; // (nothing rebound yet)
        std::ifstream in(path, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        std::string message;
        std::vector<std::string> warnings;
        if (!DeserializePlayerKeyBindings(text.str(), s_Player.GetBindings(), &message, &warnings))
        {
            NOX_CORE_WARN("Input bindings {} not read ({}): the contexts' keys are used", path.generic_string(), message);
            s_Player.GetBindings().Keys.clear();
            return false;
        }
        for (const std::string& warning : warnings)
            NOX_CORE_WARN("{}: {}", path.generic_string(), warning);
        NOX_CORE_INFO("Input bindings: {} rebound key(s) from {}", s_Player.GetBindings().Keys.size(), path.generic_string());
        return true;
    }
}

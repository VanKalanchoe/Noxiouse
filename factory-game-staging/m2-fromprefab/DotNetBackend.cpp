#include "DotNetBackend.h"
#include "ScriptBindings.h"
#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdlib>

#include "CoralCompat.h"
#include <Coral/String.hpp>
#include <SDL3/SDL_scancode.h>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Scene/PrefabInstance.h"
#include "NoxCore/Asset/Material.h"
#include "NoxCore/Renderer/MaterialGraph.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Core/Input.h"
#include "NoxCore/Input/InputSystem.h"
#include "NoxCore/Physics/Physics3DScene.h"
#include "NoxCore/Project/PlayerSettings.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Core/Window.h"
#include <SDL3/SDL_video.h>
#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Math/Math.h"
#include "NoxCore/Renderer/DynamicMesh.h"
#include "NoxCore/Renderer/Mesh.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Utils/PlatformUtils.h"
#include "NoxCore/Audio/AudioMixer.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/InstanceBatches.h"
#include "NoxCore/Scene/WorldTransforms.h"
#include "NoxCore/Navigation/NavWorld.h"
#include "NoxCore/Network/NetReplication.h"
#include "NoxCore/Scene/MaterialVariants.h"
#include "NoxCore/Scene/ParticleSystem.h"
#include "NoxCore/UI/GameUIManager.h"
#include "NoxCore/Voxel/VoxelBrush.h"
#include "NoxCore/Voxel/VoxelGpuData.h"
#include "NoxCore/Voxel/VoxelNetSync.h"
#include "NoxCore/Voxel/VoxelSceneWorld.h"

#include <thread>

namespace Nox
{
    namespace
    {
        struct ManagedVector3 { float X, Y, Z; };
        // Nox.Vector3d: positions in double precision (large world coordinates).
        struct ManagedVector3d { double X, Y, Z; };
        struct ManagedTransform
        {
            ManagedVector3d Position;
            ManagedVector3 Rotation;
            ManagedVector3 Scale;
        };
        // Nox.Physics.Raycast's result (Nox.RaycastHit's layout).
        struct ManagedRaycastHit
        {
            uint64_t Entity;
            ManagedVector3d Point;
            ManagedVector3 Normal;
            float Distance;
        };
        static_assert(sizeof(ManagedVector3) == sizeof(glm::vec3) && sizeof(glm::vec2) == 8, "Nox.Vector3 / Vector2 are passed as glm vectors");
        static_assert(sizeof(ManagedTransform) == 48 && sizeof(ManagedRaycastHit) == 48, "Nox.Transform / RaycastHit: C# sequential layout");
        // Nox.VoxelHit (VX5).
        struct ManagedVoxelHit
        {
            ManagedVector3d Point;
            ManagedVector3 Normal;
            float Distance;
            int32_t VoxelX, VoxelY, VoxelZ;
            uint32_t Material;
            ManagedVector3d VoxelCenter; // the hit voxel's centre, world units (a fallen piece's: turned with it)
            uint64_t Piece;              // the fallen piece's entity id; 0: the world
        };
        static_assert(sizeof(ManagedVoxelHit) == 88, "Nox.VoxelHit: C# sequential layout");
        Scene* s_Scene = nullptr;
        std::thread::id s_MainThread;
        using ManagedUICallbackFn = void(*)(uint64_t callbackId, const uint8_t* utf8Param, int32_t paramLen);
        ManagedUICallbackFn s_ManagedUICallback = nullptr;

        // The engine's state is the main thread's: a call from a job (Nox.Jobs, a Task) is refused instead of racing the frame.
        bool OnMainThread(const char* call)
        {
            if (std::this_thread::get_id() == s_MainThread)
                return true;
            NOX_CORE_ERROR("[C#] {} was called from a job thread: engine calls belong in OnCreate / OnUpdate (compute data in the job, "
                           "apply it on the main thread)", call);
            return false;
        }

        void LogInfo(Coral::String message)
        {
            NOX_CORE_INFO("[C#] {}", std::string(message));
        }

        Coral::Bool32 IsKeyDown(int32_t keycode)
        {
            return Input::IsGameKeyDown(Input::KeyFromCode(keycode)); // (the keyboard while the game has it, and injected keys)
        }

        Coral::Bool32 IsMouseButtonDown(int32_t button)
        {
            // 1 = left, 2 = middle, 3 = right
            return Input::IsGameMouseButtonDown(button);
        }

        void InputGetMouseDelta(glm::vec2* outDelta)
        {
            *outDelta = Input::GetGameMouseDelta();
        }

        float InputGetScrollDelta()
        {
            return Input::GetGameScroll();
        }

        // Locked: SDL's relative mouse mode (hidden, held in the window, motion still reported), as the editor camera flies. Only the
        // game's mouse can be taken (in the editor: over the viewport); letting go always works. Leaving Play releases it.
        void InputSetCursorLocked(Coral::Bool32 locked)
        {
            if (!OnMainThread("Input.CursorLocked") || (locked && !Input::GameMouseEnabled()))
                return;
            if (static_cast<bool>(locked) != Input::IsRelativeMouseMode())
                Input::SetRelativeMouseMode(locked);
        }

        Coral::Bool32 InputIsCursorLocked()
        {
            return Input::IsRelativeMouseMode();
        }

        // Input.MousePosition / IsMouseInView (2026-12-05): the cursor over the game's view, in the view's pixels from its top-left corner
        // (the scene's viewport size: what its cameras' aspect is from).
        void InputGetMousePosition(glm::vec2* outPosition)
        {
            const glm::uvec2 size = s_Scene ? s_Scene->GetViewportSize() : glm::uvec2(0);
            *outPosition = Input::GetGameCursor() * glm::vec2(size);
        }

        Coral::Bool32 InputIsMouseInView()
        {
            return Input::GameCursorInView();
        }

        // Input N4 (2026-12-10): edges, any key's value (gamepads), input actions, mapping contexts, rebinding. Strings come back as
        // UTF-8 written into a buffer of the script's (its length returned; the script asks again with a big enough buffer).
        int32_t CopyOut(const std::string& text, uint8_t* buffer, int32_t capacity)
        {
            if (buffer && capacity > 0)
                std::memcpy(buffer, text.data(), std::min<size_t>(text.size(), static_cast<size_t>(capacity)));
            return static_cast<int32_t>(text.size());
        }

        // Bits: 1 down, 2 pressed this frame, 4 released this frame. `gamepad`: a slot, or -1 for any pad.
        int32_t InputGetKeyState(int32_t keycode, int32_t gamepad)
        {
            const Key key = Input::KeyFromCode(keycode);
            const InputDeviceState& devices = Input::GetGameDevices();
            return (devices.IsDown(key, gamepad) ? 1 : 0) | (devices.WasPressed(key, gamepad) ? 2 : 0) | (devices.WasReleased(key, gamepad) ? 4 : 0);
        }

        void InputGetKeyValue(int32_t keycode, int32_t gamepad, glm::vec3* outValue)
        {
            const InputVector value = Input::GetGameDevices().GetValue(Input::KeyFromCode(keycode), gamepad);
            *outValue = glm::vec3(value.X, value.Y, value.Z);
        }

        int32_t InputGetAnyKeyPressed()
        {
            return static_cast<int32_t>(Input::GetGameDevices().FirstPressedKey());
        }

        Coral::Bool32 InputIsGamepadConnected(int32_t slot)
        {
            const InputDeviceState& devices = Input::GetGameDevices();
            if (slot >= 0)
                return devices.IsGamepadConnected(slot);
            for (int i = 0; i < InputDeviceState::kMaxGamepads; ++i) // (-1: any pad)
                if (devices.IsGamepadConnected(i))
                    return true;
            return false;
        }

        int32_t InputGetKeyName(int32_t keycode, Coral::Bool32 display, uint8_t* buffer, int32_t capacity)
        {
            const Key key = Input::KeyFromCode(keycode);
            return CopyOut(display ? KeyDisplayName(key) : std::string(KeyName(key)), buffer, capacity);
        }

        int32_t InputKeyFromName(Coral::String name)
        {
            const std::optional<Key> key = KeyFromName(std::string(name));
            return key ? static_cast<int32_t>(*key) : 0;
        }

        uint64_t InputFindAction(Coral::String name)
        {
            const std::string text(name);
            const AssetHandle handle = InputSystem::FindAction(text);
            if (!handle)
                NOX_CORE_WARN("[C#] Input.Action(\"{}\"): no Input Action asset of that name (Content Browser > Add > Input Action)", text);
            return static_cast<uint64_t>(handle);
        }

        // The blittable mirror of Nox.InputActionValue (Input.cs).
        struct ScriptActionState
        {
            glm::vec3 Value;
            int32_t State;
            int32_t Events;
            float ElapsedSeconds;
            float TriggeredSeconds;
        };

        void InputGetActionState(uint64_t action, ScriptActionState* out)
        {
            const InputActionState& state = InputSystem::GetAction(AssetHandle(action));
            out->Value = glm::vec3(state.Value.X, state.Value.Y, state.Value.Z);
            out->State = static_cast<int32_t>(state.State);
            out->Events = static_cast<int32_t>(state.Events);
            out->ElapsedSeconds = state.ElapsedSeconds;
            out->TriggeredSeconds = state.TriggeredSeconds;
        }

        AssetHandle FindContextFor(Coral::String name, const char* call)
        {
            const std::string text(name);
            const AssetHandle handle = InputSystem::FindContext(text);
            if (!handle)
                NOX_CORE_WARN("[C#] {}(\"{}\"): no Input Mapping Context asset of that name", call, text);
            return handle;
        }

        Coral::Bool32 InputAddMappingContext(Coral::String name, int32_t priority)
        {
            if (!OnMainThread("Input.AddMappingContext"))
                return false;
            const AssetHandle handle = FindContextFor(name, "Input.AddMappingContext");
            return handle && InputSystem::AddContext(handle, priority);
        }

        Coral::Bool32 InputRemoveMappingContext(Coral::String name)
        {
            if (!OnMainThread("Input.RemoveMappingContext"))
                return false;
            const AssetHandle handle = FindContextFor(name, "Input.RemoveMappingContext");
            if (!handle || !InputSystem::HasContext(handle))
                return false;
            InputSystem::RemoveContext(handle);
            return true;
        }

        Coral::Bool32 InputHasMappingContext(Coral::String name)
        {
            const AssetHandle handle = InputSystem::FindContext(std::string(name));
            return handle && InputSystem::HasContext(handle);
        }

        Coral::Bool32 InputRebind(Coral::String mappableName, int32_t keycode)
        {
            return OnMainThread("Input.Rebind") && InputSystem::Rebind(std::string(mappableName), Input::KeyFromCode(keycode));
        }

        Coral::Bool32 InputResetBinding(Coral::String mappableName)
        {
            return OnMainThread("Input.ResetBinding") && InputSystem::ResetBinding(std::string(mappableName));
        }

        void InputResetAllBindings()
        {
            if (OnMainThread("Input.ResetAllBindings"))
                InputSystem::ResetAllBindings();
        }

        int32_t InputGetBoundKey(Coral::String mappableName, Coral::Bool32 defaultKey)
        {
            const std::string name(mappableName);
            return static_cast<int32_t>(defaultKey ? InputSystem::GetDefaultKey(name) : InputSystem::GetBoundKey(name));
        }

        int32_t InputFindBindingConflict(Coral::String mappableName, int32_t keycode, uint8_t* buffer, int32_t capacity)
        {
            return CopyOut(InputSystem::FindConflict(std::string(mappableName), Input::KeyFromCode(keycode)), buffer, capacity);
        }

        // "Name\tDisplay Name\tDefault key code\tBound key code\n" per mappable key, in the contexts' order.
        int32_t InputGetMappableKeys(uint8_t* buffer, int32_t capacity)
        {
            std::string text;
            for (const MappableKey& key : InputSystem::GetMappableKeys())
                text += std::format("{}\t{}\t{}\t{}\n", key.Name, key.DisplayName, static_cast<int>(key.DefaultKey),
                                    static_cast<int>(InputSystem::GetBoundKey(key.Name)));
            return CopyOut(text, buffer, capacity);
        }

        // Game / GameSettings (script API 29): the project's description and the player's settings (PlayerSettings.h).
        // 0 display name, 1 version, 2 company, 3 project name, 4 the player's folder, 5 copyright.
        int32_t GameGetInfo(int32_t what, uint8_t* buffer, int32_t capacity)
        {
            const Ref<Project> project = Project::GetActive();
            if (!project)
                return CopyOut({}, buffer, capacity);
            const ProjectConfig& config = project->GetConfig();
            switch (what)
            {
            case 0: return CopyOut(config.GetDisplayName(), buffer, capacity);
            case 1: return CopyOut(config.Version, buffer, capacity);
            case 2: return CopyOut(config.Company, buffer, capacity);
            case 3: return CopyOut(config.Name, buffer, capacity);
            case 4:
            {
                const std::u8string folder = Project::GetPlayerDataDirectory().generic_u8string();
                return CopyOut(std::string(folder.begin(), folder.end()), buffer, capacity);
            }
            case 5: return CopyOut(config.Copyright, buffer, capacity);
            default: return CopyOut({}, buffer, capacity);
            }
        }

        struct ScriptPlayerSettings
        {
            int32_t WindowMode;
            uint32_t Width;
            uint32_t Height;
            int32_t VSync;
            float MasterVolume;
        };

        ResolvedPlayerSettings ResolvedSettings()
        {
            const Ref<Project> project = Project::GetActive();
            if (!project)
                return {};
            const ProjectConfig& config = project->GetConfig();
            return ResolvePlayerSettings(PlayerSettings::Get(), config.WindowMode, config.ResolutionWidth, config.ResolutionHeight, config.RenderQuality);
        }

        // `resolved`: what is in effect (the player's, else the project's); else the player's own (-1 / 0: the project's).
        void SettingsGet(Coral::Bool32 resolved, ScriptPlayerSettings* out)
        {
            const PlayerSettingsData& player = PlayerSettings::Get();
            if (resolved)
            {
                const ResolvedPlayerSettings settings = ResolvedSettings();
                *out = { static_cast<int32_t>(ParseWindowMode(settings.WindowMode)), settings.Width, settings.Height, settings.VSync ? 1 : 0,
                         settings.MasterVolume };
            }
            else
                *out = { player.WindowMode.empty() ? -1 : static_cast<int32_t>(ParseWindowMode(player.WindowMode)), player.Width, player.Height,
                         player.VSync, player.MasterVolume };
        }

        void SettingsSet(const ScriptPlayerSettings* in)
        {
            if (!OnMainThread("GameSettings"))
                return;
            PlayerSettingsData& player = PlayerSettings::Get();
            player.WindowMode = in->WindowMode >= 0 && in->WindowMode <= 2 ? std::string(GetWindowModeName(static_cast<WindowMode>(in->WindowMode))) : std::string();
            const bool sized = in->Width >= 320 && in->Height >= 240 && in->Width <= 16384 && in->Height <= 16384;
            player.Width = sized ? in->Width : 0;
            player.Height = sized ? in->Height : 0;
            player.VSync = in->VSync < 0 ? -1 : (in->VSync != 0 ? 1 : 0);
            player.MasterVolume = std::clamp(in->MasterVolume, 0.0f, 1.0f);
        }

        int32_t SettingsGetQuality(Coral::Bool32 resolved, uint8_t* buffer, int32_t capacity)
        {
            return CopyOut(resolved ? ResolvedSettings().RenderQuality : PlayerSettings::Get().RenderQuality, buffer, capacity);
        }

        void SettingsSetQuality(Coral::String quality)
        {
            if (OnMainThread("GameSettings.Quality"))
                PlayerSettings::Get().RenderQuality = std::string(quality);
        }

        // -1: the key is not set.
        int32_t SettingsGetValue(Coral::String key, uint8_t* buffer, int32_t capacity)
        {
            const auto& values = PlayerSettings::Get().Values;
            const auto found = values.find(std::string(key));
            return found == values.end() ? -1 : CopyOut(found->second, buffer, capacity);
        }

        void SettingsSetValue(Coral::String key, Coral::String value)
        {
            const std::string name(key);
            if (OnMainThread("GameSettings.Set") && !name.empty())
                PlayerSettings::Get().Values[name] = std::string(value);
        }

        Coral::Bool32 SettingsDeleteValue(Coral::String key)
        {
            return OnMainThread("GameSettings.DeleteKey") && PlayerSettings::Get().Values.erase(std::string(key)) > 0;
        }

        int32_t SettingsGetKeys(uint8_t* buffer, int32_t capacity)
        {
            std::string text;
            for (const auto& [key, value] : PlayerSettings::Get().Values)
                text += key + "\n";
            return CopyOut(text, buffer, capacity);
        }

        void SettingsApply(Coral::Bool32 audioOnly)
        {
            if (!OnMainThread("GameSettings.Apply"))
                return;
            if (audioOnly)
            {
                if (!Application::IsHeadless())
                    AudioMixer::SetGameVolume(NoxAudio::kAudioBusMaster, std::clamp(PlayerSettings::Get().MasterVolume, 0.0f, 1.0f));
            }
            else
                PlayerSettings::Apply();
        }

        Coral::Bool32 SettingsSave()
        {
            return OnMainThread("GameSettings.Save") && PlayerSettings::Save();
        }

        void SettingsReload()
        {
            if (OnMainThread("GameSettings.Reload"))
                PlayerSettings::Load();
        }

        void SettingsReset(Coral::Bool32 values)
        {
            if (OnMainThread("GameSettings.ResetToDefaults"))
                PlayerSettings::ResetToDefaults(values);
        }

        int32_t SettingsGetQualityLevels(uint8_t* buffer, int32_t capacity)
        {
            std::string text = "Auto\n";
            for (Renderer::RenderQuality quality : Renderer::QualityPresets)
                text += std::string(Renderer::GetQualityName(quality)) + "\n";
            return CopyOut(text, buffer, capacity);
        }

        // The full screen modes of the display the game's window is on, distinct sizes, largest first ("1920x1080\n...").
        int32_t DisplayGetResolutions(uint8_t* buffer, int32_t capacity)
        {
            std::string text;
            const auto window = Application::IsHeadless() ? nullptr : Application::Get().getWindow();
            const SDL_DisplayID display = window && window->getHandle() ? SDL_GetDisplayForWindow(window->getHandle()) : SDL_GetPrimaryDisplay();
            int count = 0;
            if (SDL_DisplayMode** modes = display ? SDL_GetFullscreenDisplayModes(display, &count) : nullptr)
            {
                std::vector<std::pair<int, int>> sizes;
                for (int i = 0; i < count; ++i)
                    if (modes[i])
                        sizes.emplace_back(modes[i]->w, modes[i]->h);
                SDL_free(modes);
                std::sort(sizes.begin(), sizes.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second > b.second; });
                sizes.erase(std::unique(sizes.begin(), sizes.end()), sizes.end());
                for (const auto& [width, height] : sizes)
                    text += std::format("{}x{}\n", width, height);
            }
            return CopyOut(text, buffer, capacity);
        }

        // Camera.ViewSize / ScreenPointToRay: the game view's size in pixels, and the ray through one of its pixels from the primary camera.
        void CameraGetViewSize(glm::vec2* outSize)
        {
            *outSize = s_Scene ? glm::vec2(s_Scene->GetViewportSize()) : glm::vec2(0.0f);
        }

        Coral::Bool32 CameraScreenPointToRay(float x, float y, ManagedVector3d* outOrigin, ManagedVector3* outDirection)
        {
            *outOrigin = {};
            *outDirection = {};
            if (!s_Scene || !OnMainThread("Camera.ScreenPointToRay"))
                return false;
            const glm::uvec2 size = s_Scene->GetViewportSize();
            if (size.x == 0 || size.y == 0)
                return false;
            glm::dvec3 origin;
            glm::vec3 direction;
            if (!s_Scene->ScreenPointToRay(glm::vec2(x, y) / glm::vec2(size), origin, direction))
                return false;
            *outOrigin = { origin.x, origin.y, origin.z };
            *outDirection = { direction.x, direction.y, direction.z };
            return true;
        }

        // Scene.Instantiate("Prefabs/Ball.nprefab", x, y, z): the prefab by its path under the asset directory.
        uint64_t SceneInstantiate(Coral::String path, double x, double y, double z)
        {
            if (!s_Scene) return 0;
            const AssetHandle prefab = AssetManager::ResolvePath(std::filesystem::path(std::string(path)), AssetType::Prefab);
            if (prefab == 0)
            {
                NOX_CORE_ERROR("[C#] Scene.Instantiate: no prefab '{}' in the asset registry", std::string(path));
                return 0;
            }
            Entity root = s_Scene->Instantiate(prefab, { x, y, z });
            return root ? static_cast<uint64_t>(root.GetUUID()) : 0;
        }

        // Nox.Network (docs/Networking_Plan_2026-11.md, NET2): the role in a multiplayer game, ownership, spawning and RPCs; all of it
        // goes to the running Net::NetReplication (none outside a multiplayer game: standalone).
        int32_t NetworkGetMode()
        {
            const Net::NetReplication* replication = Net::NetReplication::Get();
            if (!replication)
                return 0;
            return replication->GetMode() == Net::NetReplication::Mode::Server ? 1 : 2;
        }

        // A dedicated server (NoxRuntime --server): no window and no local player.
        Coral::Bool32 NetworkIsDedicatedServer()
        {
            return Application::IsHeadless();
        }

        uint32_t NetworkGetLocalClientId()
        {
            const Net::NetReplication* replication = Net::NetReplication::Get();
            return replication ? replication->GetLocalClientId() : 0;
        }

        // The client that owns a replicated entity; 0xFFFFFFFF (Network.NotReplicated) for one that belongs to this machine alone (no
        // Network Identity, or no multiplayer game).
        uint32_t NetworkGetOwner(uint64_t entityID)
        {
            constexpr uint32_t notReplicated = 0xFFFFFFFFu;
            const Net::NetReplication* replication = Net::NetReplication::Get();
            if (!replication || !s_Scene)
                return notReplicated;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity || !entity.HasComponent<NetworkIdentityComponent>())
                return notReplicated;
            return entity.GetComponent<NetworkIdentityComponent>().Owner;
        }

        Coral::Bool32 NetworkSetOwner(uint64_t entityID, uint32_t owner)
        {
            Net::NetReplication* replication = Net::NetReplication::Get();
            return replication && replication->SetOwner(UUID(entityID), owner);
        }

        // Dormancy (NET4; Unreal's NetDormancy): -1 for an entity without a Network Identity.
        int32_t NetworkGetDormancy(uint64_t entityID)
        {
            Entity entity = s_Scene ? s_Scene->GetEntityByUUID(UUID(entityID)) : Entity{};
            if (!entity || !entity.HasComponent<NetworkIdentityComponent>())
                return -1;
            return static_cast<int32_t>(entity.GetComponent<NetworkIdentityComponent>().Dormancy);
        }

        Coral::Bool32 NetworkSetDormancy(uint64_t entityID, int32_t dormancy)
        {
            Entity entity = s_Scene ? s_Scene->GetEntityByUUID(UUID(entityID)) : Entity{};
            if (!entity || !entity.HasComponent<NetworkIdentityComponent>() || dormancy < 0 || dormancy > 2)
                return false;
            auto& identity = entity.GetComponent<NetworkIdentityComponent>();
            // Awake again, or dormant from now: either way its state as it is now is read once more (Unreal: SetNetDormancy flushes).
            identity.Dormancy = static_cast<NetworkIdentityComponent::DormancyMode>(dormancy);
            identity.DormancyFlush = true;
            return true;
        }

        // Its state is read once more at the next snapshot (Unreal's FlushNetDormancy): after changing a dormant entity.
        Coral::Bool32 NetworkFlushDormancy(uint64_t entityID)
        {
            Entity entity = s_Scene ? s_Scene->GetEntityByUUID(UUID(entityID)) : Entity{};
            if (!entity || !entity.HasComponent<NetworkIdentityComponent>())
                return false;
            entity.GetComponent<NetworkIdentityComponent>().DormancyFlush = true;
            return true;
        }

        // Network.Spawn("Prefabs/Player.nprefab", position, owner): the server's replicated spawn; standalone a plain Instantiate.
        uint64_t NetworkSpawn(Coral::String path, double x, double y, double z, uint32_t owner)
        {
            if (!s_Scene) return 0;
            const AssetHandle prefab = AssetManager::ResolvePath(std::filesystem::path(std::string(path)), AssetType::Prefab);
            if (prefab == 0)
            {
                NOX_CORE_ERROR("[C#] Network.Spawn: no prefab '{}' in the asset registry", std::string(path));
                return 0;
            }
            Net::NetReplication* replication = Net::NetReplication::Get();
            if (!replication)
            {
                Entity root = s_Scene->Instantiate(prefab, { x, y, z });
                return root ? static_cast<uint64_t>(root.GetUUID()) : 0;
            }
            if (replication->GetMode() != Net::NetReplication::Mode::Server)
            {
                NOX_CORE_ERROR("[C#] Network.Spawn: only the server spawns replicated entities (on a client this does nothing)");
                return 0;
            }
            return replication->Spawn(prefab, { x, y, z }, owner);
        }

        void NetworkSendRpc(uint64_t entityID, Coral::String className, int32_t kind, int32_t method, Coral::Bool32 reliable,
                            Coral::Bool32 skipOwner, const uint8_t* arguments, int32_t length)
        {
            Net::NetReplication* replication = Net::NetReplication::Get();
            if (!replication || kind < 0 || kind > 2 || method < 0 || length < 0 || (length > 0 && !arguments))
                return;
            replication->SendRpc(UUID(entityID), std::string(className), static_cast<Net::RpcKind>(kind), static_cast<uint32_t>(method),
                                 reliable, std::span(arguments, static_cast<size_t>(length)), skipOwner);
        }

        Coral::Bool32 PhysicsRaycast(double originX, double originY, double originZ, float directionX, float directionY, float directionZ,
                                     float maxDistance, ManagedRaycastHit* outHit);

        // Network.ViewTick (a client: the server tick others are drawn at) and Network.RaycastLagCompensated (the server: a client's shot).
        double NetworkGetViewTick()
        {
            const Net::NetReplication* replication = Net::NetReplication::Get();
            return replication ? replication->GetViewTick() : 0.0;
        }

        Coral::Bool32 NetworkRaycastLagCompensated(uint32_t client, double viewTick, double originX, double originY, double originZ,
                                                   float directionX, float directionY, float directionZ, float maxDistance, ManagedRaycastHit* outHit,
                                                   double* outRewoundMs)
        {
            *outHit = {};
            *outRewoundMs = 0.0;
            Net::NetReplication* replication = Net::NetReplication::Get();
            if (!replication || replication->GetMode() != Net::NetReplication::Mode::Server)
                return PhysicsRaycast(originX, originY, originZ, directionX, directionY, directionZ, maxDistance, outHit); // (standalone)
            if (!OnMainThread("Network.RaycastLagCompensated"))
                return false;
            Net::RayCastHitResult hit;
            double rewound = 0.0;
            if (!replication->RaycastLagCompensated(client, viewTick, { originX, originY, originZ }, { directionX, directionY, directionZ },
                                                    maxDistance, hit, &rewound))
            {
                *outRewoundMs = rewound;
                return false;
            }
            *outRewoundMs = rewound;
            outHit->Entity = hit.Entity;
            outHit->Point = { hit.Point.x, hit.Point.y, hit.Point.z };
            outHit->Normal = { hit.Normal.x, hit.Normal.y, hit.Normal.z };
            outHit->Distance = hit.Distance;
            return true;
        }

        // Scene.LoadLevel("Levels/Interior.nox") / UnloadLevel / GetLevelState: a level by its path under the asset directory
        // (Scene::LoadLevel; carried out at the start of the next frame).
        AssetHandle FindLevel(Coral::String path, const char* call)
        {
            const AssetHandle level = AssetManager::ResolvePath(std::filesystem::path(std::string(path)), AssetType::Scene);
            if (level == 0)
                NOX_CORE_ERROR("[C#] {}: no scene '{}' in the asset registry", call, std::string(path));
            return level;
        }

        Coral::Bool32 SceneLoadLevel(Coral::String path)
        {
            if (!s_Scene) return false;
            const AssetHandle level = FindLevel(path, "Scene.LoadLevel");
            return level != 0 && s_Scene->LoadLevel(level);
        }

        void SceneUnloadLevel(Coral::String path)
        {
            if (!s_Scene) return;
            if (const AssetHandle level = FindLevel(path, "Scene.UnloadLevel"))
                s_Scene->UnloadLevel(level);
        }

        int32_t SceneGetLevelState(Coral::String path)
        {
            if (!s_Scene) return 0;
            const AssetHandle level = AssetManager::ResolvePath(std::filesystem::path(std::string(path)), AssetType::Scene);
            return level != 0 ? static_cast<int32_t>(s_Scene->GetLevelState(level)) : 0;
        }

        // stage: 0 Unloaded .. 4 Activated (Scene::WorldCellStage); position and range in world units.
        Coral::Bool32 SceneIsWorldStreamingCompleted(double x, double y, double z, float range, int32_t stage)
        {
            if (!s_Scene || stage < 0 || stage > static_cast<int32_t>(Scene::WorldCellStage::Activated))
                return false;
            return s_Scene->IsWorldStreamingCompleted(glm::dvec3(x, y, z), range, static_cast<Scene::WorldCellStage>(stage));
        }

        // Nox.WorldStreamingStats's layout.
        struct ManagedWorldStreamingStats
        {
            int32_t Cells, Activated, Loaded, Loading;
            ManagedVector3d BoundsMin, BoundsMax; // world (double precision)
            // Scene::WorldStreamingCounters
            int64_t CellsActivated, EntitiesActivated, CellsCooked;
            double ReadMs, BuildMs, ActivateMs, AssetWaitSeconds, LatencySeconds, MaxLatencySeconds;
        };
        static_assert(offsetof(ManagedWorldStreamingStats, CellsActivated) == 64, "Nox.WorldStreamingStats's layout");

        // The world's cells (its grid, not the HLODs') by stage, and the bounds of their content (world units).
        void SceneGetWorldStreamingStats(ManagedWorldStreamingStats* out)
        {
            *out = {};
            if (!s_Scene)
                return;
            glm::dvec3 boundsMin(DBL_MAX), boundsMax(-DBL_MAX);
            for (const auto& [cell, info] : s_Scene->GetWorldPartition().Cells)
            {
                if (cell.Grid != WorldGrid::WorldGridIndex)
                    continue;
                ++out->Cells;
                boundsMin = glm::min(boundsMin, info.BoundsMin);
                boundsMax = glm::max(boundsMax, info.BoundsMax);
            }
            if (out->Cells > 0)
            {
                out->BoundsMin = { boundsMin.x, boundsMin.y, boundsMin.z };
                out->BoundsMax = { boundsMax.x, boundsMax.y, boundsMax.z };
            }
            const Scene::WorldStreamingCounters& counters = s_Scene->GetWorldStreamingCounters();
            out->CellsActivated = static_cast<int64_t>(counters.CellsActivated);
            out->EntitiesActivated = static_cast<int64_t>(counters.EntitiesActivated);
            out->CellsCooked = static_cast<int64_t>(counters.CellsCooked);
            out->ReadMs = counters.ReadMs;
            out->BuildMs = counters.BuildMs;
            out->ActivateMs = counters.ActivateMs;
            out->AssetWaitSeconds = counters.AssetWaitSeconds;
            out->LatencySeconds = counters.LatencySeconds;
            out->MaxLatencySeconds = counters.MaxLatencySeconds;
            for (const WorldCellCoord& cell : s_Scene->GetLoadedWorldCells(true))
            {
                switch (s_Scene->GetWorldCellStage(cell))
                {
                case Scene::WorldCellStage::Activated: ++out->Activated; break;
                case Scene::WorldCellStage::Loaded: ++out->Loaded; break;
                default: ++out->Loading; break;
                }
            }
        }

        // Nox.MemoryStats's layout.
        struct ManagedMemoryStats
        {
            uint64_t ProcessBytes, GpuBytes, GpuProcessBytes;
            int32_t LoadedAssets, LoadingAssets;
        };

        void DiagnosticsGetMemoryStats(ManagedMemoryStats* out)
        {
            *out = {};
            const Platform::ProcessMemory process = Platform::QueryProcessMemory();
            out->ProcessBytes = process.PrivateBytes != 0 ? process.PrivateBytes : process.WorkingSetBytes;
            out->GpuBytes = Renderer::GetDeviceLocalAllocatedBytes();
            out->GpuProcessBytes = Renderer::GetDeviceLocalMemoryUsage();
            if (Project::GetActive())
            {
                if (const auto assets = Project::GetActive()->GetEditorAssetManager())
                {
                    out->LoadedAssets = static_cast<int32_t>(assets->GetLoadedAssetCount());
                    out->LoadingAssets = static_cast<int32_t>(assets->GetLoadingCount() + assets->GetStreamingCount());
                }
            }
        }

        void SceneDestroy(uint64_t entityID)
        {
            if (!s_Scene) return;
            if (Entity entity = s_Scene->GetEntityByUUID(UUID(entityID)))
                s_Scene->QueueDestroy(entity);
        }

        // Scene.CreateEntity(name, position): an empty entity (a transform), e.g. to show a Mesh on.
        uint64_t SceneCreateEntity(Coral::String name, double x, double y, double z)
        {
            if (!s_Scene || !OnMainThread("Scene.CreateEntity")) return 0;
            Entity entity = s_Scene->CreateEntity(std::string(name));
            entity.GetComponent<TransformComponent>().Translation = { x, y, z };
            return static_cast<uint64_t>(entity.GetUUID());
        }

        // Nox.Mesh: meshes built at run time (DynamicMeshes). The handle is the mesh's asset handle.
        uint64_t MeshCreate()
        {
            if (!OnMainThread("new Mesh()")) return 0;
            return static_cast<uint64_t>(DynamicMeshes::Create());
        }

        void MeshDestroy(uint64_t mesh)
        {
            if (OnMainThread("Mesh.Dispose"))
                DynamicMeshes::Destroy(AssetHandle(mesh));
        }

        Coral::Bool32 MeshSetData(uint64_t mesh, const glm::vec3* positions, int32_t positionCount, const uint32_t* indices, int32_t indexCount,
                                  const glm::vec3* normals, int32_t normalCount, const glm::vec2* uvs, int32_t uvCount)
        {
            if (!OnMainThread("Mesh.SetData")) return false;
            auto span = [](const auto* data, int32_t count) { return std::span(data, data && count > 0 ? static_cast<size_t>(count) : 0); };
            return DynamicMeshes::SetData(AssetHandle(mesh), span(positions, positionCount), span(indices, indexCount),
                                          span(normals, normalCount), span(uvs, uvCount));
        }

        // Nox.InstanceBatch (GS4 part 2, Scene/InstanceBatches.h): copies of a template entity's mesh, materials and scale drawn without an
        // entity each. The handle is the batch's id in the running scene (0: none).
        uint32_t InstanceBatchCreate(uint64_t templateEntityID, uint64_t ownerEntityID)
        {
            if (!s_Scene || !OnMainThread("new InstanceBatch()")) return 0;
            Entity source = s_Scene->GetEntityByUUID(UUID(templateEntityID));
            if (!source || !source.HasComponent<MeshComponent>())
            {
                NOX_CORE_ERROR("[C#] new InstanceBatch: the template entity {} has no Mesh component", templateEntityID);
                return 0;
            }
            Entity owner = s_Scene->GetEntityByUUID(UUID(ownerEntityID));
            const MaterialComponent* material = source.HasComponent<MaterialComponent>() ? &source.GetComponent<MaterialComponent>() : nullptr;
            const glm::vec3 scale = source.GetComponent<TransformComponent>().Scale;
            return s_Scene->GetInstanceBatches().Create(source.GetComponent<MeshComponent>(), material, scale,
                                                        owner ? static_cast<int32_t>(static_cast<uint32_t>(owner)) : -1);
        }

        // InstanceBatch.FromPrefab(path, owner): copies of a prefab's root mesh, its materials and its scale, without an entity. The
        // prefab is built for a moment only to read them (no physics, no scripts start) and destroyed again at the end of the script
        // update, before anything is drawn or listed.
        uint32_t InstanceBatchCreateFromPrefab(Coral::String path, uint64_t ownerEntityID)
        {
            if (!s_Scene || !OnMainThread("InstanceBatch.FromPrefab")) return 0;
            const std::string pathText(path);
            const AssetHandle prefab = AssetManager::ResolvePath(std::filesystem::path(pathText), AssetType::Prefab);
            if (prefab == 0)
            {
                NOX_CORE_ERROR("[C#] InstanceBatch.FromPrefab: no prefab '{}' in the asset registry", pathText);
                return 0;
            }
            std::vector<Entity> spawned;
            Entity root = PrefabInstance::Instantiate(*s_Scene, prefab, glm::dvec3(0.0), spawned);
            if (!root)
            {
                NOX_CORE_ERROR("[C#] InstanceBatch.FromPrefab: the prefab '{}' could not be built", pathText);
                return 0;
            }
            uint32_t batch = 0;
            if (root.HasComponent<MeshComponent>())
            {
                Entity owner = s_Scene->GetEntityByUUID(UUID(ownerEntityID));
                const MaterialComponent* material = root.HasComponent<MaterialComponent>() ? &root.GetComponent<MaterialComponent>() : nullptr;
                batch = s_Scene->GetInstanceBatches().Create(root.GetComponent<MeshComponent>(), material, root.GetComponent<TransformComponent>().Scale,
                                                             owner ? static_cast<int32_t>(static_cast<uint32_t>(owner)) : -1);
            }
            else
                NOX_CORE_ERROR("[C#] InstanceBatch.FromPrefab: the root of '{}' has no Mesh component", pathText);
            for (Entity entity : spawned)
                s_Scene->QueueDestroy(entity);
            return batch;
        }

        void InstanceBatchDestroy(uint32_t batch)
        {
            if (s_Scene && OnMainThread("InstanceBatch.Dispose"))
                s_Scene->GetInstanceBatches().Destroy(s_Scene->GetRenderer(), batch);
        }

        Coral::Bool32 InstanceBatchSetTransforms(uint32_t batch, const glm::dvec3* positions, const glm::vec3* rotations, int32_t count, int32_t rotationCount)
        {
            if (!s_Scene || !OnMainThread("InstanceBatch.SetTransforms")) return false;
            const size_t n = positions && count > 0 ? static_cast<size_t>(count) : 0;
            const size_t r = rotations && rotationCount > 0 ? static_cast<size_t>(rotationCount) : 0;
            return s_Scene->GetInstanceBatches().SetTransforms(batch, std::span(positions, n), std::span(rotations, r));
        }

        int32_t InstanceBatchGetCount(uint32_t batch)
        {
            return s_Scene ? static_cast<int32_t>(s_Scene->GetInstanceBatches().GetCount(batch)) : 0;
        }

        void MeshClear(uint64_t mesh)
        {
            if (OnMainThread("Mesh.Clear"))
                DynamicMeshes::Clear(AssetHandle(mesh));
        }

        void MeshSetColor(uint64_t mesh, float r, float g, float b, float a, float metallic, float roughness, float emissiveR, float emissiveG,
                          float emissiveB)
        {
            if (OnMainThread("Mesh.SetColor"))
                DynamicMeshes::SetColor(AssetHandle(mesh), { r, g, b, a }, metallic, roughness, { emissiveR, emissiveG, emissiveB });
        }

        // Mesh.SetMaterial("Materials/Grass.nmat"): a material asset by its path under the asset directory ("" = the mesh's color).
        Coral::Bool32 MeshSetMaterial(uint64_t mesh, Coral::String pathValue)
        {
            if (!OnMainThread("Mesh.SetMaterial")) return false;
            const std::string path(pathValue);
            AssetHandle material = 0;
            if (!path.empty())
            {
                material = AssetManager::ResolvePath(std::filesystem::path(path), AssetType::Material);
                if (material == 0)
                {
                    NOX_CORE_ERROR("[C#] Mesh.SetMaterial: no material '{}' in the asset registry", path);
                    return false;
                }
            }
            DynamicMeshes::SetMaterial(AssetHandle(mesh), material);
            return true;
        }

        // Entity.SetMesh(mesh): the entity draws the mesh (null: nothing).
        void EntitySetMesh(uint64_t entityID, uint64_t mesh)
        {
            if (!s_Scene || !OnMainThread("Entity.SetMesh")) return;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity) return;
            if (mesh == 0)
            {
                if (entity.HasComponent<MeshComponent>())
                    entity.RemoveComponent<MeshComponent>();
                return;
            }
            entity.AddOrReplaceComponent<MeshComponent>(AssetHandle(mesh));
        }

        // Entity.SetMeshCollider(mesh): a static collider from the mesh's triangles at the entity's transform (null: none).
        void EntitySetMeshCollider(uint64_t entityID, uint64_t mesh, float friction, float restitution)
        {
            if (!s_Scene || !OnMainThread("Entity.SetMeshCollider")) return;
            IPhysics3DScene* physics = s_Scene->GetPhysics3DScene();
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!physics || !entity) return;
            if (const DynamicMeshes::Triangles* triangles = mesh != 0 ? DynamicMeshes::GetTriangles(AssetHandle(mesh)) : nullptr)
                physics->SetMeshCollider(entity, triangles->Positions, triangles->Indices, friction, restitution);
            else
                physics->RemoveMeshCollider(entity);
        }

        // Physics.Raycast: the first collider along the ray (rigid bodies, mesh colliders; not characters' own capsules).
        Coral::Bool32 PhysicsRaycast(double originX, double originY, double originZ, float directionX, float directionY, float directionZ,
                                     float maxDistance, ManagedRaycastHit* outHit)
        {
            *outHit = {};
            if (!s_Scene || !OnMainThread("Physics.Raycast")) return false;
            IPhysics3DScene* physics = s_Scene->GetPhysics3DScene();
            const glm::vec3 direction(directionX, directionY, directionZ);
            if (!physics || glm::length(direction) < 1e-6f || maxDistance <= 0.0f) return false;

            RayCastHit hit;
            if (!physics->RayCast({ originX, originY, originZ }, glm::normalize(direction), maxDistance, hit))
                return false;
            outHit->Entity = hit.HitEntity ? static_cast<uint64_t>(hit.HitEntity.GetUUID()) : 0;
            outHit->Point = { hit.Position.x, hit.Position.y, hit.Position.z };
            outHit->Normal = { hit.Normal.x, hit.Normal.y, hit.Normal.z };
            outHit->Distance = hit.Distance;
            return true;
        }

        // Nox.VoxelWorld (VX5): the scene's voxel world -- brushes in world units, materials by name, an exact voxel ray walk.
        std::vector<std::pair<uint16_t, uint32_t>> s_LastVoxelRemoved; // (the last Apply's, per material)

        const Voxel::VoxelSceneWorld* VoxelWorldOf(const char* call)
        {
            if (!s_Scene || !OnMainThread(call))
                return nullptr;
            const Voxel::VoxelSceneWorld* world = s_Scene->GetVoxelWorld();
            return world && world->IsReady() && world->World() ? world : nullptr;
        }

        float VoxelGetVoxelSize()
        {
            const Voxel::VoxelSceneWorld* world = VoxelWorldOf("VoxelWorld.VoxelSize");
            return world ? WorldUnits::FromMeters(world->Desc().VoxelSize) : 0.0f;
        }

        uint64_t VoxelApply(int32_t shape, int32_t operation, double centerX, double centerY, double centerZ, float sizeX, float sizeY, float sizeZ,
                            Coral::String material, float noise, uint32_t seed)
        {
            s_LastVoxelRemoved.clear();
            const Voxel::VoxelSceneWorld* world = VoxelWorldOf("VoxelWorld.Apply");
            if (!world || shape < 0 || shape > 2 || operation < 0 || operation > 2)
                return 0;
            const double size = WorldUnits::FromMeters(world->Desc().VoxelSize);
            const auto op = static_cast<Voxel::BrushOperation>(operation);
            Voxel::MaterialId id = Voxel::Air;
            if (op != Voxel::BrushOperation::Subtract)
            {
                const std::string name(material);
                id = world->MaterialTable().Find(name);
                if (id == Voxel::Air)
                {
                    NOX_CORE_ERROR("[C#] VoxelWorld.Apply: no voxel material '{}' (the default terrain has Grass, Dirt, Stone, Iron Ore)", name);
                    return 0;
                }
            }
            const glm::dvec3 center = glm::dvec3(centerX, centerY, centerZ) / size;
            const glm::dvec3 extent = glm::dvec3(sizeX, sizeY, sizeZ) / size;
            const double noiseVoxels = std::max(static_cast<double>(noise), 0.0) / size;
            Voxel::VoxelBrush brush;
            switch (static_cast<Voxel::BrushShape>(shape))
            {
            case Voxel::BrushShape::Box: brush = Voxel::VoxelBrush::Box(center, extent, op, id, noiseVoxels, seed); break;
            case Voxel::BrushShape::Cylinder: brush = Voxel::VoxelBrush::Cylinder(center, extent.x, extent.y, op, id, noiseVoxels, seed); break;
            default: brush = Voxel::VoxelBrush::Sphere(center, extent.x, op, id, noiseVoxels, seed); break;
            }
            // Multiplayer (VX5 part 3): through the voxel sync -- a client applies it at once and asks the server (which may refuse it
            // and put the voxels back), the server applies it and sends it to every client.
            if (Net::NetReplication* replication = Net::NetReplication::Get(); replication && replication->GetVoxelSync())
            {
                std::string refused;
                const Voxel::VoxelSceneWorld::EditResult result =
                    replication->GetVoxelSync()->Apply(brush, op == Voxel::BrushOperation::Subtract ? std::string() : std::string(material), &refused);
                if (!refused.empty())
                    NOX_CORE_WARN("[C#] VoxelWorld.Apply: {}", refused);
                s_LastVoxelRemoved = result.Brush.Removed;
                return result.Brush.ChangedVoxels + result.PieceVoxelsRemoved;
            }
            const Scene::VoxelEditSummary summary = s_Scene->ApplyVoxelBrush(brush);
            s_LastVoxelRemoved = summary.Removed;
            return summary.ChangedVoxels;
        }

        uint32_t VoxelLastRemoved(Coral::String material)
        {
            const Voxel::VoxelSceneWorld* world = VoxelWorldOf("VoxelWorld.LastRemoved");
            const std::string name(material);
            const Voxel::MaterialId id = world && !name.empty() ? world->MaterialTable().Find(name) : Voxel::Air;
            uint32_t count = 0;
            for (const auto& [removed, voxels] : s_LastVoxelRemoved)
                if (name.empty() || removed == id)
                    count += voxels;
            return count;
        }

        Coral::Bool32 VoxelRaycast(double originX, double originY, double originZ, float directionX, float directionY, float directionZ, float maxDistance,
                                   ManagedVoxelHit* outHit)
        {
            *outHit = {};
            const Voxel::VoxelSceneWorld* world = VoxelWorldOf("VoxelWorld.Raycast");
            const glm::vec3 direction(directionX, directionY, directionZ);
            if (!world || glm::length(direction) < 1e-6f || maxDistance <= 0.0f)
                return false;
            const double size = WorldUnits::FromMeters(world->Desc().VoxelSize);
            const glm::dvec3 start = glm::dvec3(originX, originY, originZ) / size;
            const glm::dvec3 cell = glm::floor(start);
            const glm::ivec3 originVoxel(cell);
            const glm::vec3 inCell(start - cell);
            const glm::vec3 unit = glm::normalize(direction);
            const Voxel::Gpu::Hit hit = Voxel::Gpu::TraceReference(*world->World(), originVoxel, inCell, unit, static_cast<float>(maxDistance / size));
            // The fallen pieces (VX8 part 2) too: a piece nearer than the world's voxel is what the ray hits.
            Scene::VoxelPieceHit pieceHit;
            const double worldDistance = hit.Found ? static_cast<double>(hit.T) * size : static_cast<double>(maxDistance);
            if (s_Scene && s_Scene->RaycastVoxelPieces(glm::dvec3(originX, originY, originZ), direction, worldDistance, pieceHit) &&
                (!hit.Found || pieceHit.Distance < worldDistance))
            {
                outHit->Point = { pieceHit.Point.x, pieceHit.Point.y, pieceHit.Point.z };
                outHit->Normal = { pieceHit.Normal.x, pieceHit.Normal.y, pieceHit.Normal.z };
                outHit->Distance = static_cast<float>(pieceHit.Distance);
                const glm::ivec3 voxel(glm::floor(pieceHit.VoxelCenter / size)); // (the world voxel its centre lies in)
                outHit->VoxelX = voxel.x;
                outHit->VoxelY = voxel.y;
                outHit->VoxelZ = voxel.z;
                outHit->Material = pieceHit.Material;
                outHit->VoxelCenter = { pieceHit.VoxelCenter.x, pieceHit.VoxelCenter.y, pieceHit.VoxelCenter.z };
                outHit->Piece = static_cast<uint64_t>(pieceHit.Piece);
                return true;
            }
            if (!hit.Found)
                return false;
            const glm::dvec3 point = (cell + glm::dvec3(inCell) + glm::dvec3(unit) * static_cast<double>(hit.T)) * size;
            static constexpr glm::vec3 normals[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
            const glm::vec3 normal = hit.Face >= 0 && hit.Face < 6 ? normals[hit.Face] : -unit;
            outHit->Point = { point.x, point.y, point.z };
            outHit->Normal = { normal.x, normal.y, normal.z };
            outHit->Distance = static_cast<float>(hit.T * size);
            outHit->VoxelX = hit.Voxel.x;
            outHit->VoxelY = hit.Voxel.y;
            outHit->VoxelZ = hit.Voxel.z;
            outHit->Material = world->World()->GetVoxel(hit.Voxel);
            const glm::dvec3 center = (glm::dvec3(hit.Voxel) + glm::dvec3(0.5)) * size;
            outHit->VoxelCenter = { center.x, center.y, center.z };
            outHit->Piece = 0;
            return true;
        }

        uint32_t VoxelGetMaterialAt(double x, double y, double z)
        {
            const Voxel::VoxelSceneWorld* world = VoxelWorldOf("VoxelWorld.GetMaterial");
            if (!world)
                return 0;
            const double size = WorldUnits::FromMeters(world->Desc().VoxelSize);
            return world->World()->GetVoxel(glm::ivec3(glm::floor(glm::dvec3(x, y, z) / size)));
        }

        // Nox.VoxelWorld.EditFilter / EditApplied (multiplayer rules, 2026-12-05): a client's brush on the server, handed to the managed
        // dispatcher (InternalCalls.DispatchVoxelEdit) in world units. Phase 0: the filter (its answer, UTF-8, refuses the brush when not
        // empty); phase 1: applied (LastRemoved holds what it removed during the call).
        struct ManagedVoxelEdit
        {
            uint32_t Client;
            int32_t Shape, Operation, Phase;
            double CenterX, CenterY, CenterZ;
            float SizeX, SizeY, SizeZ, Noise;
            uint32_t Seed, Padding;
        };
        static_assert(sizeof(ManagedVoxelEdit) == 64, "Nox.InternalCalls.VoxelEditNative: C# sequential layout");
        using ManagedVoxelEditFn = int32_t (*)(const ManagedVoxelEdit* edit, const uint8_t* material, int32_t materialLength, uint8_t* reason,
                                               int32_t capacity);
        ManagedVoxelEditFn s_ManagedVoxelEdit = nullptr;

        void VoxelSetEditDispatcher(void* fnPtr)
        {
            s_ManagedVoxelEdit = reinterpret_cast<ManagedVoxelEditFn>(fnPtr);
        }

        int32_t DispatchVoxelEdit(int32_t phase, uint32_t client, const Voxel::VoxelBrush& brush, const std::string& material, std::string* reason)
        {
            const Voxel::VoxelSceneWorld* world = s_Scene ? s_Scene->GetVoxelWorld() : nullptr;
            if (!s_ManagedVoxelEdit || !world)
                return 0;
            const double unitsPerFixed = WorldUnits::FromMeters(world->Desc().VoxelSize) / static_cast<double>(Voxel::VoxelBrush::FixedOne);
            ManagedVoxelEdit edit{};
            edit.Client = client;
            edit.Shape = static_cast<int32_t>(brush.Shape);
            edit.Operation = static_cast<int32_t>(brush.Operation);
            edit.Phase = phase;
            edit.CenterX = brush.Center.x * unitsPerFixed;
            edit.CenterY = brush.Center.y * unitsPerFixed;
            edit.CenterZ = brush.Center.z * unitsPerFixed;
            edit.SizeX = static_cast<float>(brush.HalfExtent.x * unitsPerFixed);
            edit.SizeY = static_cast<float>(brush.HalfExtent.y * unitsPerFixed);
            edit.SizeZ = static_cast<float>(brush.HalfExtent.z * unitsPerFixed);
            edit.Noise = static_cast<float>(brush.NoiseAmplitude * unitsPerFixed);
            edit.Seed = brush.NoiseSeed;
            uint8_t buffer[512];
            const int32_t length = s_ManagedVoxelEdit(&edit, reinterpret_cast<const uint8_t*>(material.data()), static_cast<int32_t>(material.size()),
                                                      buffer, static_cast<int32_t>(sizeof(buffer)));
            if (reason && length > 0)
                reason->assign(reinterpret_cast<const char*>(buffer), static_cast<size_t>(std::min<int32_t>(length, sizeof(buffer))));
            return length;
        }

        void InstallVoxelEditHooks()
        {
            static bool installed = false;
            if (installed)
                return;
            installed = true;
            Net::NetReplication::SetVoxelEditHooks(
                [](uint32_t client, const Voxel::VoxelBrush& brush, const std::string& material)
                {
                    std::string reason;
                    if (DispatchVoxelEdit(0, client, brush, material, &reason) != 0 && reason.empty())
                        reason = "refused";
                    return reason;
                },
                [](uint32_t client, const Voxel::VoxelBrush& brush, const std::string& material, const Voxel::BrushResult& result)
                {
                    s_LastVoxelRemoved = result.Removed;
                    DispatchVoxelEdit(1, client, brush, material, nullptr);
                });
        }

        // The material's name as UTF-8 into the caller's buffer (Entity_GetMetadata's way): its length, -1 for no such material.
        int32_t VoxelGetMaterialName(uint32_t id, uint8_t* buffer, int32_t capacity)
        {
            const Voxel::VoxelSceneWorld* world = VoxelWorldOf("VoxelWorld.MaterialName");
            if (!world || id == 0 || id >= world->MaterialTable().Size())
                return -1;
            const std::string& name = world->MaterialTable().Get(static_cast<Voxel::MaterialId>(id)).Name;
            if (buffer && capacity > 0)
                std::memcpy(buffer, name.data(), std::min<size_t>(name.size(), static_cast<size_t>(capacity)));
            return static_cast<int32_t>(name.size());
        }

        // Nox.ParticleEmitterComponent.
        ParticleEmitterComponent* FindEmitter(uint64_t entityID)
        {
            if (!s_Scene) return nullptr;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            return entity && entity.HasComponent<ParticleEmitterComponent>() ? &entity.GetComponent<ParticleEmitterComponent>() : nullptr;
        }

        void ParticlesPlay(uint64_t entityID, Coral::Bool32 restart)
        {
            if (ParticleEmitterComponent* emitter = FindEmitter(entityID))
            {
                if (restart)
                    ParticleSystem::Restart(*emitter);
                emitter->Emitting = true;
            }
        }

        void ParticlesStop(uint64_t entityID)
        {
            if (ParticleEmitterComponent* emitter = FindEmitter(entityID))
                emitter->Emitting = false;
        }

        void ParticlesEmit(uint64_t entityID, int32_t count)
        {
            if (ParticleEmitterComponent* emitter = FindEmitter(entityID); emitter && count > 0)
                emitter->Simulation.PendingBurst += static_cast<uint32_t>(count);
        }

        Coral::Bool32 ParticlesIsEmitting(uint64_t entityID)
        {
            const ParticleEmitterComponent* emitter = FindEmitter(entityID);
            return emitter && emitter->Emitting;
        }

        int32_t ParticlesGetCount(uint64_t entityID)
        {
            const ParticleEmitterComponent* emitter = FindEmitter(entityID);
            return emitter ? static_cast<int32_t>(emitter->Simulation.Particles.size()) : 0;
        }

        // Nox.VfxComponent (Step V4 unified multi-layer .nvfx).
        VfxComponent* FindVfx(uint64_t entityID)
        {
            if (!s_Scene) return nullptr;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            return entity && entity.HasComponent<VfxComponent>() ? &entity.GetComponent<VfxComponent>() : nullptr;
        }

        void VfxPlay(uint64_t entityID, Coral::Bool32 restart)
        {
            if (VfxComponent* vfx = FindVfx(entityID))
            {
                vfx->Playing = true;
                if (restart)
                    vfx->Runtime.NeedsRestart = true;
            }
        }

        void VfxStop(uint64_t entityID)
        {
            if (VfxComponent* vfx = FindVfx(entityID))
                vfx->Playing = false;
        }

        Coral::Bool32 VfxIsPlaying(uint64_t entityID)
        {
            const VfxComponent* vfx = FindVfx(entityID);
            return vfx && vfx->Playing;
        }

        float VfxGetScale(uint64_t entityID)
        {
            const VfxComponent* vfx = FindVfx(entityID);
            return vfx ? vfx->Scale : 1.0f;
        }

        void VfxSetScale(uint64_t entityID, float scale)
        {
            if (VfxComponent* vfx = FindVfx(entityID))
                vfx->Scale = std::max(scale, 0.01f);
        }

        void VfxSetColorTint(uint64_t entityID, float r, float g, float b, float a)
        {
            if (VfxComponent* vfx = FindVfx(entityID))
                vfx->ColorTint = { r, g, b, a };
        }

        void VfxSetFloat(uint64_t entityID, Coral::String name, float value)
        {
            if (VfxComponent* vfx = FindVfx(entityID))
                vfx->Runtime.FloatParams[std::string(name)] = value;
        }

        void VfxSetVec3(uint64_t entityID, Coral::String name, float x, float y, float z)
        {
            if (VfxComponent* vfx = FindVfx(entityID))
                vfx->Runtime.Vec3Params[std::string(name)] = { x, y, z };
        }

        void VfxSetColor(uint64_t entityID, Coral::String name, float r, float g, float b, float a)
        {
            if (VfxComponent* vfx = FindVfx(entityID))
                vfx->Runtime.ColorParams[std::string(name)] = { r, g, b, a };
        }

        uint64_t VfxSpawn(Coral::String assetPath, double x, double y, double z, float scale)
        {
            if (!s_Scene)
                return 0;
            const std::string pathStr(assetPath);
            AssetHandle handle = 0;
            if (Project::GetActive())
            {
                if (auto mgr = Project::GetActive()->GetEditorAssetManager())
                    handle = mgr->FindHandleByPath(pathStr, AssetType::Vfx);
            }
            Entity entity = s_Scene->CreateEntity("VFX");
            auto& tc = entity.GetComponent<TransformComponent>();
            tc.Translation = { x, y, z };
            auto& vfx = entity.AddComponent<VfxComponent>();
            vfx.Vfx = handle;
            vfx.Playing = true;
            vfx.Scale = std::max(scale, 0.01f);
            vfx.Runtime.NeedsRestart = true;
            return static_cast<uint64_t>(entity.GetUUID());
        }

        // Nox.RigidBody3DComponent: forces and velocities of the entity's physics body (Play / Simulate only).
        template <typename Function>
        void WithRigidBody(uint64_t entityID, Function function)
        {
            if (!s_Scene) return;
            IPhysics3DScene* physics = s_Scene->GetPhysics3DScene();
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (physics && entity && entity.HasComponent<RigidBody3DComponent>())
                function(*physics, entity);
        }

        void RigidBodySetLinearVelocity(uint64_t entityID, float x, float y, float z)
        {
            WithRigidBody(entityID, [&](IPhysics3DScene& physics, Entity entity) { physics.SetLinearVelocity(entity, { x, y, z }); });
        }

        void RigidBodyAddForce(uint64_t entityID, float x, float y, float z)
        {
            WithRigidBody(entityID, [&](IPhysics3DScene& physics, Entity entity) { physics.AddForce(entity, { x, y, z }); });
        }

        void RigidBodyAddImpulse(uint64_t entityID, float x, float y, float z)
        {
            WithRigidBody(entityID, [&](IPhysics3DScene& physics, Entity entity) { physics.AddImpulse(entity, { x, y, z }); });
        }

        void RigidBodyGetLinearVelocity(uint64_t entityID, ManagedVector3* outVelocity)
        {
            glm::vec3 velocity(0.0f);
            WithRigidBody(entityID, [&](IPhysics3DScene& physics, Entity entity) { velocity = physics.GetLinearVelocity(entity); });
            *outVelocity = { velocity.x, velocity.y, velocity.z };
        }

        uint64_t FindEntityByName(Coral::String name)
        {
            if (!s_Scene) return 0;
            Entity entity = s_Scene->FindEntityByName(std::string(name));
            return entity ? static_cast<uint64_t>(entity.GetUUID()) : 0;
        }

        uint64_t FindChild(uint64_t entityID, Coral::String pathValue)
        {
            if (!s_Scene) return 0;
            Entity current = s_Scene->GetEntityByUUID(UUID(entityID));
            std::string path(pathValue);
            size_t begin = 0;
            while (current && begin < path.size())
            {
                const size_t separator = path.find('/', begin);
                const std::string_view segment(path.data() + begin,
                    (separator == std::string::npos ? path.size() : separator) - begin);
                Entity match;
                if (current.HasComponent<RelationshipComponent>())
                {
                    for (UUID childID : current.GetComponent<RelationshipComponent>().Children)
                    {
                        Entity child = s_Scene->GetEntityByUUID(childID);
                        if (child && child.GetName() == segment)
                        {
                            match = child;
                            break;
                        }
                    }
                }
                current = match;
                if (separator == std::string::npos)
                    break;
                begin = separator + 1;
            }
            return current ? static_cast<uint64_t>(current.GetUUID()) : 0;
        }

        Coral::Bool32 HasComponent(uint64_t entityID, int32_t componentType)
        {
            if (!s_Scene) return false;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity) return false;

            switch (componentType)
            {
                case 1: return entity.HasComponent<TransformComponent>();
                case 2: return entity.HasComponent<AnimatorComponent>();
                case 3: return entity.HasComponent<CharacterController3DComponent>();
                case 4: return entity.HasComponent<RigidBody3DComponent>();
                case 5: return entity.HasComponent<TimelinePlayerComponent>();
                case 6: return entity.HasComponent<ParticleEmitterComponent>();
                case 7: return entity.HasComponent<MeshComponent>();
                case 8: return entity.HasComponent<AudioSourceComponent>();
                case 9: return entity.HasComponent<VfxComponent>();
                case 10: return entity.HasComponent<UIDocumentComponent>();
                case 11: return entity.HasComponent<SplineComponent>();
                case 12: return entity.HasComponent<SplineGraphComponent>();
                case 13: return entity.HasComponent<SplineFollowerComponent>();
                case 14: return entity.HasComponent<SplineMeshComponent>();
                case 15: return entity.HasComponent<SplineInstancerComponent>();
                case 16: return entity.HasComponent<SplineCollider2DComponent>();
                case 17: return entity.HasComponent<NavAgentComponent>();
                case 18: return entity.HasComponent<NavObstacleComponent>();
                case 19: return entity.HasComponent<AnimatedSpriteComponent>();
                case 20: return entity.HasComponent<Camera2DComponent>();
                case 21: return entity.HasComponent<Parallax2DComponent>();
                case 22: return entity.HasComponent<Light2DComponent>();
                case 23: return entity.HasComponent<LightOccluder2DComponent>();
                case 24: return entity.HasComponent<Environment2DComponent>();
                case 25: return entity.HasComponent<LineRenderer2DComponent>();
                case 26: return entity.HasComponent<Particles2DComponent>();
                case 27: return entity.HasComponent<TilemapComponent>();
                case 28: return entity.HasComponent<CapsuleCollider2DComponent>();
                case 29: return entity.HasComponent<PolygonCollider2DComponent>();
                case 30: return entity.HasComponent<CharacterBody2DComponent>();
                case 31: return entity.HasComponent<Joint2DComponent>();
                case 32: return entity.HasComponent<SpriteRendererComponent>();
                case 33: return entity.HasComponent<RigidBody2DComponent>();
                case 34: return entity.HasComponent<TextComponent>();
                case 35: return entity.HasComponent<CircleRendererComponent>();
                case 36: return entity.HasComponent<CameraComponent>();
                case 37: return entity.HasComponent<BoxCollider2DComponent>();
                case 38: return entity.HasComponent<CircleCollider2DComponent>();
                case 39: return entity.HasComponent<PointLightComponent>() || entity.HasComponent<SpotLightComponent>() ||
                                entity.HasComponent<DirectionalLightComponent>() || entity.HasComponent<RectLightComponent>() ||
                                entity.HasComponent<DiscLightComponent>();
                default: return false;
            }
        }

        // ---------------------------------------------------------------------
        // Splines & Spatial Route Graphs Internal Calls (SP1 / SP3)
        // ---------------------------------------------------------------------
        struct NativeSplineFrame
        {
            double PosX, PosY, PosZ;
            float  FwdX, FwdY, FwdZ;
            float  RightX, RightY, RightZ;
            float  UpX, UpY, UpZ;
            float  ScaleX, ScaleY;
        };

        struct NativeSplineGraphCursor
        {
            uint64_t EdgeHandle;
            double   Distance;
            uint32_t ForwardFlag;
            uint32_t Pad;
        };

        struct NativeSplineGraphRouteStep
        {
            uint64_t EdgeHandle;
            double   Length;
            uint32_t ForwardFlag;
            uint32_t Pad;
        };

        struct NativeSplineGraphSplitResult
        {
            uint32_t SuccessFlag;
            uint32_t Pad;
            uint64_t NewNodeHandle;
            uint64_t FirstEdgeHandle;
            uint64_t SecondEdgeHandle;
        };

        struct NativeSplineGraphNearestPoint
        {
            uint32_t HitFlag;
            uint32_t Pad;
            uint64_t EdgeHandle;
            double   DistanceAlongEdge;
            double   PosX, PosY, PosZ;
            double   DistanceToQuery;
        };

        uint64_t PackNodeId(SplineGraphNodeId id)
        {
            return id.IsValid() ? ((static_cast<uint64_t>(id.Generation) << 32) | id.Index) : 0ull;
        }
        SplineGraphNodeId UnpackNodeId(uint64_t h)
        {
            const uint32_t gen = static_cast<uint32_t>(h >> 32);
            return gen != 0 ? SplineGraphNodeId{ static_cast<uint32_t>(h & 0xFFFFFFFFull), gen } : SplineGraphNodeId{};
        }
        uint64_t PackEdgeId(SplineGraphEdgeId id)
        {
            return id.IsValid() ? ((static_cast<uint64_t>(id.Generation) << 32) | id.Index) : 0ull;
        }
        SplineGraphEdgeId UnpackEdgeId(uint64_t h)
        {
            const uint32_t gen = static_cast<uint32_t>(h >> 32);
            return gen != 0 ? SplineGraphEdgeId{ static_cast<uint32_t>(h & 0xFFFFFFFFull), gen } : SplineGraphEdgeId{};
        }

        NativeSplineFrame ToNativeFrame(const SplineFrame& f)
        {
            return { f.Position.x, f.Position.y, f.Position.z,
                     f.Forward.x, f.Forward.y, f.Forward.z,
                     f.Right.x, f.Right.y, f.Right.z,
                     f.Up.x, f.Up.y, f.Up.z,
                     f.Scale.x, f.Scale.y };
        }

        SplineComponent* FindSpline(uint64_t entityID, Entity* outEntity = nullptr)
        {
            if (!s_Scene) return nullptr;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity || !entity.HasComponent<SplineComponent>()) return nullptr;
            if (outEntity) *outEntity = entity;
            auto& sc = entity.GetComponent<SplineComponent>();
            sc.SyncCurveSettings();
            return &sc;
        }

        SplineGraphComponent* FindSplineGraph(uint64_t entityID)
        {
            if (!s_Scene) return nullptr;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity || !entity.HasComponent<SplineGraphComponent>()) return nullptr;
            auto& sg = entity.GetComponent<SplineGraphComponent>();
            sg.SyncGraphSettings();
            return &sg;
        }

        SplineFollowerComponent* FindSplineFollower(uint64_t entityID)
        {
            if (!s_Scene) return nullptr;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity || !entity.HasComponent<SplineFollowerComponent>()) return nullptr;
            return &entity.GetComponent<SplineFollowerComponent>();
        }

        double SplineGetLength(uint64_t entityID)
        {
            const SplineComponent* sc = FindSpline(entityID);
            return sc ? sc->Curve.GetTotalLength() : 0.0;
        }
        int32_t SplineGetKnotCount(uint64_t entityID)
        {
            const SplineComponent* sc = FindSpline(entityID);
            return sc ? static_cast<int32_t>(sc->Curve.GetKnotCount()) : 0;
        }
        Coral::Bool32 SplineGetClosed(uint64_t entityID)
        {
            const SplineComponent* sc = FindSpline(entityID);
            return sc ? sc->ClosedLoop : false;
        }
        void SplineSetClosed(uint64_t entityID, Coral::Bool32 closed)
        {
            if (SplineComponent* sc = FindSpline(entityID))
            {
                sc->ClosedLoop = static_cast<bool>(closed);
                sc->SyncCurveSettings();
            }
        }
        void SplineEvaluateFrame(uint64_t entityID, double distance, Coral::Bool32 worldSpace, NativeSplineFrame* outFrame)
        {
            if (!outFrame) return;
            *outFrame = {};
            Entity entity;
            const SplineComponent* sc = FindSpline(entityID, &entity);
            if (!sc) return;
            SplineFrame f = sc->Curve.EvaluateFrame(distance);
            if (worldSpace)
            {
                const glm::dmat4 world = entity.HasComponent<WorldTransformComponent>()
                    ? entity.GetComponent<WorldTransformComponent>().WorldMatrix
                    : entity.GetComponent<TransformComponent>().GetTransform();
                f.Position = glm::dvec3(world * glm::dvec4(f.Position, 1.0));
                const glm::mat3 basis = Math::Basis(world);
                const glm::vec3 wf = basis * f.Forward;
                const glm::vec3 wr = basis * f.Right;
                const glm::vec3 wu = basis * f.Up;
                if (glm::length(wf) > 1e-6f) f.Forward = glm::normalize(wf);
                if (glm::length(wr) > 1e-6f) f.Right = glm::normalize(wr);
                if (glm::length(wu) > 1e-6f) f.Up = glm::normalize(wu);
            }
            *outFrame = ToNativeFrame(f);
        }
        float SplineEvaluateCurvature(uint64_t entityID, double distance)
        {
            const SplineComponent* sc = FindSpline(entityID);
            return sc ? sc->Curve.EvaluateCurvature(distance) : 0.0f;
        }
        float SplineEvaluateSlope(uint64_t entityID, double distance)
        {
            const SplineComponent* sc = FindSpline(entityID);
            return sc ? sc->Curve.EvaluateSlopeRadians(distance) : 0.0f;
        }
        double SplineFindClosestDistance(uint64_t entityID, double wx, double wy, double wz)
        {
            Entity entity;
            const SplineComponent* sc = FindSpline(entityID, &entity);
            if (!sc) return 0.0;
            const glm::dmat4 world = entity.HasComponent<WorldTransformComponent>()
                ? entity.GetComponent<WorldTransformComponent>().WorldMatrix
                : entity.GetComponent<TransformComponent>().GetTransform();
            const glm::dvec3 localQ = glm::dvec3(glm::inverse(world) * glm::dvec4(wx, wy, wz, 1.0));
            return sc->Curve.FindClosestPoint(localQ).Distance;
        }
        int32_t SplineAddKnot(uint64_t entityID, double x, double y, double z, int32_t mode)
        {
            SplineComponent* sc = FindSpline(entityID);
            if (!sc) return -1;
            SplineKnot k;
            k.Position = { x, y, z };
            k.Mode = static_cast<SplineKnotMode>(std::clamp(mode, 0, 3));
            return static_cast<int32_t>(sc->Curve.AddKnot(k));
        }
        void SplineSetKnotPosition(uint64_t entityID, int32_t index, double x, double y, double z)
        {
            SplineComponent* sc = FindSpline(entityID);
            if (!sc || index < 0 || static_cast<uint32_t>(index) >= sc->Curve.GetKnotCount()) return;
            SplineKnot k = sc->Curve.GetKnots()[static_cast<uint32_t>(index)];
            k.Position = { x, y, z };
            sc->Curve.SetKnot(static_cast<uint32_t>(index), k);
        }
        void SplineRemoveKnot(uint64_t entityID, int32_t index)
        {
            SplineComponent* sc = FindSpline(entityID);
            if (!sc || index < 0) return;
            sc->Curve.RemoveKnot(static_cast<uint32_t>(index));
        }
        void SplineClear(uint64_t entityID)
        {
            if (SplineComponent* sc = FindSpline(entityID))
                sc->Curve.Clear();
        }

        int32_t SplineGraphGetNodeCount(uint64_t entityID)
        {
            const SplineGraphComponent* sg = FindSplineGraph(entityID);
            return (sg && sg->Graph) ? static_cast<int32_t>(sg->Graph->GetLiveNodeCount()) : 0;
        }
        int32_t SplineGraphGetEdgeCount(uint64_t entityID)
        {
            const SplineGraphComponent* sg = FindSplineGraph(entityID);
            return (sg && sg->Graph) ? static_cast<int32_t>(sg->Graph->GetLiveEdgeCount()) : 0;
        }
        void SplineGraphClear(uint64_t entityID)
        {
            if (SplineGraphComponent* sg = FindSplineGraph(entityID))
            {
                if (sg->Graph) sg->Graph->Clear();
                if (sg->Occupancy) sg->Occupancy->Clear();
            }
        }
        uint64_t SplineGraphAddNode(uint64_t entityID, double x, double y, double z, float ax, float ay, float az, uint64_t tags, uint64_t ownerEntity)
        {
            SplineGraphComponent* sg = FindSplineGraph(entityID);
            if (!sg || !sg->Graph) return 0;
            return PackNodeId(sg->Graph->AddNode({ x, y, z }, { ax, ay, az }, tags, UUID(ownerEntity)));
        }
        Coral::Bool32 SplineGraphRemoveNode(uint64_t entityID, uint64_t nodeHandle, Coral::Bool32 removeIncident)
        {
            SplineGraphComponent* sg = FindSplineGraph(entityID);
            return (sg && sg->Graph) ? sg->Graph->RemoveNode(UnpackNodeId(nodeHandle), static_cast<bool>(removeIncident)) : false;
        }
        uint64_t SplineGraphConnectLine(uint64_t entityID, uint64_t nodeA, uint64_t nodeB, int32_t dir, uint64_t tags, float costMult, uint64_t ownerEntity)
        {
            SplineGraphComponent* sg = FindSplineGraph(entityID);
            if (!sg || !sg->Graph) return 0;
            const SplineGraphNodeId idA = UnpackNodeId(nodeA);
            const SplineGraphNodeId idB = UnpackNodeId(nodeB);
            const SplineGraphNode* nA = sg->Graph->GetNode(idA);
            const SplineGraphNode* nB = sg->Graph->GetNode(idB);
            if (!nA || !nB) return 0;
            SplineCurve curve = SplineCurve::BuildLine(nA->Position, nB->Position, sg->Dimension);
            return PackEdgeId(sg->Graph->ConnectNodes(idA, idB, std::move(curve),
                                                      static_cast<SplineEdgeDirection>(std::clamp(dir, 0, 2)), tags, costMult, UUID(ownerEntity)));
        }
        uint64_t SplineGraphConnectSmooth(uint64_t entityID, uint64_t nodeA, float dax, float day, float daz,
                                          uint64_t nodeB, float dbx, float dby, float dbz,
                                          int32_t dir, uint64_t tags, float costMult, uint64_t ownerEntity)
        {
            SplineGraphComponent* sg = FindSplineGraph(entityID);
            if (!sg || !sg->Graph) return 0;
            const SplineGraphNodeId idA = UnpackNodeId(nodeA);
            const SplineGraphNodeId idB = UnpackNodeId(nodeB);
            const SplineGraphNode* nA = sg->Graph->GetNode(idA);
            const SplineGraphNode* nB = sg->Graph->GetNode(idB);
            if (!nA || !nB) return 0;
            SplineCurve curve = SplineCurve::BuildSmoothConnect(nA->Position, { dax, day, daz }, nB->Position, { dbx, dby, dbz }, sg->Dimension);
            return PackEdgeId(sg->Graph->ConnectNodes(idA, idB, std::move(curve),
                                                      static_cast<SplineEdgeDirection>(std::clamp(dir, 0, 2)), tags, costMult, UUID(ownerEntity)));
        }
        void SplineGraphSplitEdge(uint64_t entityID, uint64_t edgeHandle, double distance, NativeSplineGraphSplitResult* outRes)
        {
            if (!outRes) return;
            *outRes = {};
            SplineGraphComponent* sg = FindSplineGraph(entityID);
            if (!sg || !sg->Graph) return;
            const SplineGraphSplitResult r = sg->Graph->SplitEdge(UnpackEdgeId(edgeHandle), distance);
            outRes->SuccessFlag = r.Success ? 1u : 0u;
            outRes->NewNodeHandle = PackNodeId(r.NewNode);
            outRes->FirstEdgeHandle = PackEdgeId(r.FirstEdge);
            outRes->SecondEdgeHandle = PackEdgeId(r.SecondEdge);
        }
        uint64_t SplineGraphMergePassThroughNode(uint64_t entityID, uint64_t nodeHandle)
        {
            SplineGraphComponent* sg = FindSplineGraph(entityID);
            return (sg && sg->Graph) ? PackEdgeId(sg->Graph->MergePassThroughNode(UnpackNodeId(nodeHandle))) : 0ull;
        }
        Coral::Bool32 SplineGraphRemoveEdge(uint64_t entityID, uint64_t edgeHandle, Coral::Bool32 pruneOrphans)
        {
            SplineGraphComponent* sg = FindSplineGraph(entityID);
            return (sg && sg->Graph) ? sg->Graph->RemoveEdge(UnpackEdgeId(edgeHandle), static_cast<bool>(pruneOrphans)) : false;
        }
        double SplineGraphGetEdgeLength(uint64_t entityID, uint64_t edgeHandle)
        {
            const SplineGraphComponent* sg = FindSplineGraph(entityID);
            const SplineGraphEdge* e = (sg && sg->Graph) ? sg->Graph->GetEdge(UnpackEdgeId(edgeHandle)) : nullptr;
            return e ? e->Length : 0.0;
        }
        Coral::Bool32 SplineGraphSetEdgeBlocked(uint64_t entityID, uint64_t edgeHandle, Coral::Bool32 blocked)
        {
            SplineGraphComponent* sg = FindSplineGraph(entityID);
            return (sg && sg->Graph) ? sg->Graph->SetEdgeBlocked(UnpackEdgeId(edgeHandle), static_cast<bool>(blocked)) : false;
        }
        Coral::Bool32 SplineGraphSetEdgeCost(uint64_t entityID, uint64_t edgeHandle, float cost)
        {
            SplineGraphComponent* sg = FindSplineGraph(entityID);
            return (sg && sg->Graph) ? sg->Graph->SetEdgeCostMultiplier(UnpackEdgeId(edgeHandle), cost) : false;
        }
        Coral::Bool32 SplineGraphSetTransitionAllowed(uint64_t entityID, uint64_t nodeHandle, uint64_t fromEdge, uint64_t toEdge, Coral::Bool32 allowed)
        {
            SplineGraphComponent* sg = FindSplineGraph(entityID);
            return (sg && sg->Graph) ? sg->Graph->SetTransitionAllowed(UnpackNodeId(nodeHandle), UnpackEdgeId(fromEdge), UnpackEdgeId(toEdge), static_cast<bool>(allowed)) : false;
        }
        Coral::Bool32 SplineGraphIsTransitionAllowed(uint64_t entityID, uint64_t nodeHandle, uint64_t fromEdge, uint64_t toEdge)
        {
            const SplineGraphComponent* sg = FindSplineGraph(entityID);
            return (sg && sg->Graph) ? sg->Graph->IsTransitionAllowed(UnpackNodeId(nodeHandle), UnpackEdgeId(fromEdge), UnpackEdgeId(toEdge)) : false;
        }
        uint64_t SplineGraphFindNearestNode(uint64_t entityID, double x, double y, double z, double maxRadius, uint64_t requiredTags)
        {
            const SplineGraphComponent* sg = FindSplineGraph(entityID);
            if (!sg || !sg->Graph) return 0;
            const auto hit = sg->Graph->FindNearestNode({ x, y, z }, maxRadius, requiredTags);
            return hit ? PackNodeId(hit->Node) : 0ull;
        }
        void SplineGraphFindNearestPoint(uint64_t entityID, double x, double y, double z, double maxRadius, uint64_t requiredTags, NativeSplineGraphNearestPoint* outHit)
        {
            if (!outHit) return;
            *outHit = {};
            const SplineGraphComponent* sg = FindSplineGraph(entityID);
            if (!sg || !sg->Graph) return;
            const auto hit = sg->Graph->FindNearestPoint({ x, y, z }, maxRadius, requiredTags);
            if (!hit) return;
            outHit->HitFlag = 1u;
            outHit->EdgeHandle = PackEdgeId(hit->Edge);
            outHit->DistanceAlongEdge = hit->DistanceAlongEdge;
            outHit->PosX = hit->Position.x;
            outHit->PosY = hit->Position.y;
            outHit->PosZ = hit->Position.z;
            outHit->DistanceToQuery = hit->DistanceToQuery;
        }
        int32_t SplineGraphFindPath(uint64_t entityID, uint64_t startEdge, Coral::Bool32 startFwd,
                                    uint64_t goalEdge, Coral::Bool32 goalFwd,
                                    uint64_t reqTags, uint64_t forbTags,
                                    NativeSplineGraphRouteStep* outBuffer, int32_t capacity)
        {
            const SplineGraphComponent* sg = FindSplineGraph(entityID);
            if (!sg || !sg->Graph) return 0;
            SplineGraphQueryFilter filter;
            filter.RequiredEdgeTags = reqTags;
            filter.ForbiddenEdgeTags = forbTags;
            const SplineGraphRoute route = sg->Graph->FindPath(UnpackEdgeId(startEdge), static_cast<bool>(startFwd),
                                                               UnpackEdgeId(goalEdge), static_cast<bool>(goalFwd), filter);
            if (!route.Valid) return 0;
            const int32_t count = static_cast<int32_t>(route.Steps.size());
            if (outBuffer && capacity > 0)
            {
                const int32_t toWrite = std::min(count, capacity);
                for (int32_t i = 0; i < toWrite; ++i)
                {
                    outBuffer[i].EdgeHandle = PackEdgeId(route.Steps[i].Edge);
                    outBuffer[i].Length = route.Steps[i].Length;
                    outBuffer[i].ForwardFlag = route.Steps[i].Forward ? 1u : 0u;
                    outBuffer[i].Pad = 0;
                }
            }
            return count;
        }
        double SplineGraphAdvanceCursor(uint64_t entityID, NativeSplineGraphCursor* cursor, double deltaDistance)
        {
            const SplineGraphComponent* sg = FindSplineGraph(entityID);
            if (!sg || !sg->Graph || !cursor) return 0.0;
            SplineGraphCursor c{ UnpackEdgeId(cursor->EdgeHandle), cursor->Distance, cursor->ForwardFlag != 0 };
            const double moved = sg->Graph->AdvanceCursor(c, deltaDistance);
            cursor->EdgeHandle = PackEdgeId(c.Edge);
            cursor->Distance = c.Distance;
            cursor->ForwardFlag = c.Forward ? 1u : 0u;
            return moved;
        }
        void SplineGraphEvaluateCursorFrame(uint64_t entityID, const NativeSplineGraphCursor* cursor, NativeSplineFrame* outFrame)
        {
            if (!outFrame) return;
            *outFrame = {};
            const SplineGraphComponent* sg = FindSplineGraph(entityID);
            if (!sg || !sg->Graph || !cursor) return;
            const SplineGraphCursor c{ UnpackEdgeId(cursor->EdgeHandle), cursor->Distance, cursor->ForwardFlag != 0 };
            *outFrame = ToNativeFrame(sg->Graph->EvaluateCursorFrame(c));
        }
        void SplineGraphAddOccupancy(uint64_t entityID, uint64_t edgeHandle, double startDist, double endDist, uint64_t ownerId)
        {
            if (SplineGraphComponent* sg = FindSplineGraph(entityID); sg && sg->Occupancy)
                sg->Occupancy->AddInterval(UnpackEdgeId(edgeHandle), startDist, endDist, ownerId);
        }
        void SplineGraphRemoveOccupancyOwner(uint64_t entityID, uint64_t ownerId)
        {
            if (SplineGraphComponent* sg = FindSplineGraph(entityID); sg && sg->Occupancy)
                sg->Occupancy->RemoveOwner(ownerId);
        }
        Coral::Bool32 SplineGraphDistanceToNextOccupant(uint64_t entityID, const NativeSplineGraphCursor* cursor,
                                                        double maxLookahead, uint64_t ignoreOwnerId,
                                                        double* outGap, uint64_t* outOwner)
        {
            const SplineGraphComponent* sg = FindSplineGraph(entityID);
            if (!sg || !sg->Graph || !sg->Occupancy || !cursor) return false;
            const SplineGraphCursor c{ UnpackEdgeId(cursor->EdgeHandle), cursor->Distance, cursor->ForwardFlag != 0 };
            const auto hit = sg->Occupancy->DistanceToNextOccupant(*sg->Graph, c, maxLookahead, ignoreOwnerId, true);
            if (!hit) return false;
            if (outGap) *outGap = hit->GapDistance;
            if (outOwner) *outOwner = hit->OwnerId;
            return true;
        }
        Coral::Bool32 SplineGraphTryReserveNode(uint64_t entityID, uint64_t nodeHandle, uint64_t ownerId)
        {
            SplineGraphComponent* sg = FindSplineGraph(entityID);
            return (sg && sg->Occupancy) ? sg->Occupancy->TryReserveNode(UnpackNodeId(nodeHandle), ownerId) : false;
        }
        void SplineGraphReleaseNode(uint64_t entityID, uint64_t nodeHandle, uint64_t ownerId)
        {
            if (SplineGraphComponent* sg = FindSplineGraph(entityID); sg && sg->Occupancy)
                sg->Occupancy->ReleaseNode(UnpackNodeId(nodeHandle), ownerId);
        }

        uint64_t SplineFollowerGetSplineEntity(uint64_t entityID)
        {
            const SplineFollowerComponent* sf = FindSplineFollower(entityID);
            return sf ? static_cast<uint64_t>(sf->SplineEntity) : 0ull;
        }
        void SplineFollowerSetSplineEntity(uint64_t entityID, uint64_t splineEntity)
        {
            if (SplineFollowerComponent* sf = FindSplineFollower(entityID))
                sf->SplineEntity = UUID(splineEntity);
        }
        double SplineFollowerGetDistance(uint64_t entityID)
        {
            const SplineFollowerComponent* sf = FindSplineFollower(entityID);
            return sf ? sf->Distance : 0.0;
        }
        void SplineFollowerSetDistance(uint64_t entityID, double distance)
        {
            if (SplineFollowerComponent* sf = FindSplineFollower(entityID))
                sf->Distance = distance;
        }
        float SplineFollowerGetSpeed(uint64_t entityID)
        {
            const SplineFollowerComponent* sf = FindSplineFollower(entityID);
            return sf ? sf->Speed : 0.0f;
        }
        void SplineFollowerSetSpeed(uint64_t entityID, float speed)
        {
            if (SplineFollowerComponent* sf = FindSplineFollower(entityID))
                sf->Speed = speed;
        }
        Coral::Bool32 SplineFollowerGetPlaying(uint64_t entityID)
        {
            const SplineFollowerComponent* sf = FindSplineFollower(entityID);
            return sf ? sf->Playing : false;
        }
        void SplineFollowerSetPlaying(uint64_t entityID, Coral::Bool32 playing)
        {
            if (SplineFollowerComponent* sf = FindSplineFollower(entityID))
                sf->Playing = static_cast<bool>(playing);
        }
        int32_t SplineFollowerGetMode(uint64_t entityID)
        {
            const SplineFollowerComponent* sf = FindSplineFollower(entityID);
            return sf ? static_cast<int32_t>(sf->Mode) : 0;
        }
        void SplineFollowerSetMode(uint64_t entityID, int32_t mode)
        {
            if (SplineFollowerComponent* sf = FindSplineFollower(entityID))
                sf->Mode = static_cast<SplineFollowerComponent::LoopMode>(std::clamp(mode, 0, 2));
        }

        SplineMeshComponent* FindSplineMesh(uint64_t entityID)
        {
            if (!s_Scene)
                return nullptr;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            return (entity && entity.HasComponent<SplineMeshComponent>()) ? &entity.GetComponent<SplineMeshComponent>() : nullptr;
        }
        int32_t SplineMeshGetProfile(uint64_t entityID)
        {
            const SplineMeshComponent* sm = FindSplineMesh(entityID);
            return sm ? static_cast<int32_t>(sm->Profile) : 0;
        }
        void SplineMeshSetProfile(uint64_t entityID, int32_t profile)
        {
            if (SplineMeshComponent* sm = FindSplineMesh(entityID))
            {
                sm->Profile = static_cast<SplineProfileKind>(std::clamp(profile, 0, 3));
                sm->Dirty = true;
            }
        }
        float SplineMeshGetWidth(uint64_t entityID)
        {
            const SplineMeshComponent* sm = FindSplineMesh(entityID);
            return sm ? sm->ProfileWidth : 0.0f;
        }
        void SplineMeshSetWidth(uint64_t entityID, float width)
        {
            if (SplineMeshComponent* sm = FindSplineMesh(entityID))
            {
                sm->ProfileWidth = std::max(width, 1.0f);
                sm->Dirty = true;
            }
        }
        float SplineMeshGetHeight(uint64_t entityID)
        {
            const SplineMeshComponent* sm = FindSplineMesh(entityID);
            return sm ? sm->ProfileHeight : 0.0f;
        }
        void SplineMeshSetHeight(uint64_t entityID, float height)
        {
            if (SplineMeshComponent* sm = FindSplineMesh(entityID))
            {
                sm->ProfileHeight = std::max(height, 1.0f);
                sm->Dirty = true;
            }
        }
        uint32_t SplineMeshGetGenerateCollision(uint64_t entityID)
        {
            const SplineMeshComponent* sm = FindSplineMesh(entityID);
            return (sm && sm->GenerateCollision) ? 1u : 0u;
        }
        void SplineMeshSetGenerateCollision(uint64_t entityID, uint32_t value)
        {
            if (SplineMeshComponent* sm = FindSplineMesh(entityID))
            {
                sm->GenerateCollision = value != 0;
                sm->Dirty = true;
            }
        }
        void SplineMeshRebuild(uint64_t entityID)
        {
            if (SplineMeshComponent* sm = FindSplineMesh(entityID))
                sm->Dirty = true;
        }

        SplineInstancerComponent* FindSplineInstancer(uint64_t entityID)
        {
            if (!s_Scene)
                return nullptr;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            return (entity && entity.HasComponent<SplineInstancerComponent>()) ? &entity.GetComponent<SplineInstancerComponent>() : nullptr;
        }
        float SplineInstancerGetSpacing(uint64_t entityID)
        {
            const SplineInstancerComponent* si = FindSplineInstancer(entityID);
            return si ? si->Spacing : 0.0f;
        }
        void SplineInstancerSetSpacing(uint64_t entityID, float spacing)
        {
            if (SplineInstancerComponent* si = FindSplineInstancer(entityID))
            {
                si->Spacing = std::max(spacing, 1.0f);
                si->Dirty = true;
            }
        }
        int32_t SplineInstancerGetCount(uint64_t entityID)
        {
            const SplineInstancerComponent* si = FindSplineInstancer(entityID);
            return si ? static_cast<int32_t>(si->Count) : 0;
        }
        void SplineInstancerSetCount(uint64_t entityID, int32_t count)
        {
            if (SplineInstancerComponent* si = FindSplineInstancer(entityID))
            {
                si->Count = static_cast<uint32_t>(std::max(count, 0));
                si->Dirty = true;
            }
        }
        int32_t SplineInstancerGetActiveCount(uint64_t entityID)
        {
            const SplineInstancerComponent* si = FindSplineInstancer(entityID);
            return si ? static_cast<int32_t>(si->SpawnedEntities.size()) : 0;
        }
        void SplineInstancerRebuild(uint64_t entityID)
        {
            if (SplineInstancerComponent* si = FindSplineInstancer(entityID))
                si->Dirty = true;
        }

        // ---------------------------------------------------------------------
        // Navigation Mesh Internal Calls (NavMesh + NavAgentComponent)
        // ---------------------------------------------------------------------
        uint32_t NavMeshIsBaked(uint32_t profile)
        {
            const auto nav = s_Scene ? s_Scene->GetNavWorld() : nullptr;
            return (nav && nav->IsBaked(profile)) ? 1u : 0u;
        }
        int32_t NavMeshGetTileCount(uint32_t profile)
        {
            const auto nav = s_Scene ? s_Scene->GetNavWorld() : nullptr;
            return nav ? static_cast<int32_t>(nav->GetTileCount(profile)) : 0;
        }
        uint32_t NavMeshBake(uint32_t async)
        {
            return (s_Scene && s_Scene->BakeNavMesh(async != 0, false)) ? 1u : 0u;
        }
        void NavMeshClear()
        {
            if (s_Scene)
                s_Scene->ClearNavMesh();
        }
        uint32_t NavMeshSamplePosition(uint32_t profile, const glm::vec3* pos, float radius, glm::vec3* outNearest)
        {
            const auto nav = s_Scene ? s_Scene->GetNavWorld() : nullptr;
            if (!nav || !pos)
                return 0u;
            const NavSampleResult res = nav->FindNearestPoint(profile, glm::dvec3(*pos), glm::dvec3(std::max(radius, 1.0f)));
            if (!res.Valid)
                return 0u;
            if (outNearest)
                *outNearest = glm::vec3(res.Position);
            return 1u;
        }
        int32_t NavMeshFindPath(uint32_t profile, const glm::vec3* start, const glm::vec3* end, glm::vec3* outPoints, int32_t capacity)
        {
            const auto nav = s_Scene ? s_Scene->GetNavWorld() : nullptr;
            if (!nav || !start || !end)
                return 0;
            const NavPathResult res = nav->FindPath(profile, glm::dvec3(*start), glm::dvec3(*end));
            if (!res.Valid)
                return 0;
            const int32_t total = static_cast<int32_t>(res.Points.size());
            if (outPoints && capacity > 0)
            {
                const int32_t n = std::min(total, capacity);
                for (int32_t i = 0; i < n; ++i)
                    outPoints[i] = glm::vec3(res.Points[static_cast<size_t>(i)]);
            }
            return total;
        }
        uint32_t NavMeshRaycast(uint32_t profile, const glm::vec3* start, const glm::vec3* end, glm::vec3* outHitPos, glm::vec3* outHitNormal, float* outHitFraction)
        {
            const auto nav = s_Scene ? s_Scene->GetNavWorld() : nullptr;
            if (!nav || !start || !end)
                return 0u;
            const NavRaycastResult res = nav->Raycast(profile, glm::dvec3(*start), glm::dvec3(*end));
            if (!res.Valid)
                return 0u;
            if (outHitPos) *outHitPos = glm::vec3(res.HitPosition);
            if (outHitNormal) *outHitNormal = res.HitNormal;
            if (outHitFraction) *outHitFraction = res.HitFraction;
            return res.Hit ? 1u : 0u;
        }
        uint32_t NavMeshAddBoxObstacle(uint32_t profile, const glm::vec3* center, const glm::vec3* halfExtents, float yawRad)
        {
            const auto nav = s_Scene ? s_Scene->GetNavWorld() : nullptr;
            if (!nav || !center || !halfExtents)
                return 0u;
            return nav->AddBoxObstacle(profile, glm::dvec3(*center), glm::dvec3(*halfExtents), yawRad);
        }
        uint32_t NavMeshAddCylinderObstacle(uint32_t profile, const glm::vec3* pos, float radius, float height)
        {
            const auto nav = s_Scene ? s_Scene->GetNavWorld() : nullptr;
            if (!nav || !pos)
                return 0u;
            return nav->AddCylinderObstacle(profile, glm::dvec3(*pos), radius, height);
        }
        void NavMeshRemoveObstacle(uint32_t profile, uint32_t id)
        {
            if (const auto nav = s_Scene ? s_Scene->GetNavWorld() : nullptr)
                nav->RemoveObstacle(profile, id);
        }
        uint32_t NavMeshUpdateObstacles(uint32_t profile)
        {
            const auto nav = s_Scene ? s_Scene->GetNavWorld() : nullptr;
            return (nav && nav->UpdateObstacles(profile, 64)) ? 1u : 0u;
        }

        NavAgentComponent* FindNavAgent(uint64_t entityID)
        {
            if (!s_Scene)
                return nullptr;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            return (entity && entity.HasComponent<NavAgentComponent>()) ? &entity.GetComponent<NavAgentComponent>() : nullptr;
        }
        float NavAgentGetSpeed(uint64_t entityID)
        {
            const NavAgentComponent* ag = FindNavAgent(entityID);
            return ag ? ag->Speed : 0.0f;
        }
        void NavAgentSetSpeed(uint64_t entityID, float speed)
        {
            if (NavAgentComponent* ag = FindNavAgent(entityID))
                ag->Speed = std::max(speed, 1.0f);
        }
        float NavAgentGetStoppingDistance(uint64_t entityID)
        {
            const NavAgentComponent* ag = FindNavAgent(entityID);
            return ag ? ag->StoppingDistance : 0.0f;
        }
        void NavAgentSetStoppingDistance(uint64_t entityID, float dist)
        {
            if (NavAgentComponent* ag = FindNavAgent(entityID))
                ag->StoppingDistance = std::max(dist, 0.0f);
        }
        uint32_t NavAgentGetEnabled(uint64_t entityID)
        {
            const NavAgentComponent* ag = FindNavAgent(entityID);
            return (ag && ag->Enabled) ? 1u : 0u;
        }
        void NavAgentSetEnabled(uint64_t entityID, uint32_t enabled)
        {
            if (NavAgentComponent* ag = FindNavAgent(entityID))
                ag->Enabled = enabled != 0;
        }
        void NavAgentGetDesiredVelocity(uint64_t entityID, glm::vec3* outVel)
        {
            const NavAgentComponent* ag = FindNavAgent(entityID);
            if (outVel)
                *outVel = ag ? ag->DesiredVelocity : glm::vec3(0.0f);
        }
        float NavAgentGetRemainingDistance(uint64_t entityID)
        {
            const NavAgentComponent* ag = FindNavAgent(entityID);
            return ag ? ag->RemainingDistance : 0.0f;
        }
        uint32_t NavAgentGetArrived(uint64_t entityID)
        {
            const NavAgentComponent* ag = FindNavAgent(entityID);
            return (ag && ag->Arrived) ? 1u : 0u;
        }
        uint32_t NavAgentGetHasDestination(uint64_t entityID)
        {
            const NavAgentComponent* ag = FindNavAgent(entityID);
            return (ag && ag->HasDestination) ? 1u : 0u;
        }
        void NavAgentSetDestination(uint64_t entityID, const glm::vec3* dest)
        {
            if (NavAgentComponent* ag = FindNavAgent(entityID); ag && dest)
            {
                ag->Destination = glm::dvec3(*dest);
                ag->HasDestination = true;
                ag->DestinationDirty = true;
                ag->Arrived = false;
            }
        }
        void NavAgentStop(uint64_t entityID)
        {
            if (NavAgentComponent* ag = FindNavAgent(entityID))
            {
                ag->HasDestination = false;
                ag->DestinationDirty = true;
                ag->DesiredVelocity = glm::vec3(0.0f);
                ag->RemainingDistance = 0.0f;
            }
        }
        void NavAgentWarp(uint64_t entityID, const glm::vec3* pos)
        {
            if (!s_Scene || !pos)
                return;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity || !entity.HasComponent<NavAgentComponent>())
                return;
            auto& ag = entity.GetComponent<NavAgentComponent>();
            auto& tc = entity.GetComponent<TransformComponent>();
            tc.Translation = glm::dvec3(*pos);
            if (entity.HasComponent<DirtyTransformComponent>())
                entity.GetComponent<DirtyTransformComponent>().isDirty = true;
            if (const auto nav = s_Scene->GetNavWorld(); nav && ag.RuntimeCrowdAgent != kInvalidNavCrowdAgent)
            {
                nav->RemoveCrowdAgent(ag.ProfileIndex, ag.RuntimeCrowdAgent);
                ag.RuntimeCrowdAgent = kInvalidNavCrowdAgent;
            }
        }

        // ---------------------------------------------------------------------
        // NoxUI Game UI Internal Calls (UIDocumentComponent + static UI class)
        // ---------------------------------------------------------------------
        UIDocumentComponent* FindUIDocument(uint64_t entityID)
        {
            if (!s_Scene)
                return nullptr;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity || !entity.HasComponent<UIDocumentComponent>())
                return nullptr;
            return &entity.GetComponent<UIDocumentComponent>();
        }

        void UISetCallbackDispatcher(void* fnPtr)
        {
            s_ManagedUICallback = reinterpret_cast<ManagedUICallbackFn>(fnPtr);
        }

        Coral::Bool32 UIGetVisible(uint64_t entityID)
        {
            const UIDocumentComponent* comp = FindUIDocument(entityID);
            return comp ? comp->Visible : false;
        }

        void UISetVisible(uint64_t entityID, Coral::Bool32 visible)
        {
            if (!OnMainThread("UIDocumentComponent.Visible")) return;
            if (UIDocumentComponent* comp = FindUIDocument(entityID))
                comp->Visible = static_cast<bool>(visible);
        }

        int32_t UIGetSortOrder(uint64_t entityID)
        {
            const UIDocumentComponent* comp = FindUIDocument(entityID);
            return comp ? comp->SortOrder : 0;
        }

        void UISetSortOrder(uint64_t entityID, int32_t sortOrder)
        {
            if (!OnMainThread("UIDocumentComponent.SortOrder")) return;
            if (UIDocumentComponent* comp = FindUIDocument(entityID))
                comp->SortOrder = sortOrder;
        }

        Coral::Bool32 UIGetInteractable(uint64_t entityID)
        {
            const UIDocumentComponent* comp = FindUIDocument(entityID);
            return comp ? comp->Interactable : false;
        }

        void UISetInteractable(uint64_t entityID, Coral::Bool32 interactable)
        {
            if (!OnMainThread("UIDocumentComponent.Interactable")) return;
            if (UIDocumentComponent* comp = FindUIDocument(entityID))
                comp->Interactable = static_cast<bool>(interactable);
        }

        Coral::Bool32 UILoadDocument(uint64_t entityID, Coral::String path)
        {
            if (!OnMainThread("UIDocumentComponent.LoadDocument") || !s_Scene)
                return false;
            return s_Scene->GetGameUI().LoadDocument(*s_Scene, UUID(entityID), std::filesystem::path(std::string(path)));
        }

        void UIUnloadDocument(uint64_t entityID)
        {
            if (!OnMainThread("UIDocumentComponent.UnloadDocument") || !s_Scene)
                return;
            s_Scene->GetGameUI().UnloadDocument(UUID(entityID));
        }

        void UISetBinding(uint64_t entityID, Coral::String key, Coral::String value)
        {
            if (!OnMainThread("UIDocumentComponent.SetBinding") || !s_Scene)
                return;
            s_Scene->GetGameUI().SetBinding(UUID(entityID), std::string(key), std::string(value));
        }

        int32_t UIGetBinding(uint64_t entityID, Coral::String key, uint8_t* buffer, int32_t capacity)
        {
            if (!s_Scene)
                return 0;
            const std::string value = s_Scene->GetGameUI().GetBinding(UUID(entityID), std::string(key));
            if (buffer && capacity > 0 && !value.empty())
                std::memcpy(buffer, value.data(), std::min<size_t>(value.size(), static_cast<size_t>(capacity)));
            return static_cast<int32_t>(value.size());
        }

        void UIBindCommand(uint64_t entityID, Coral::String commandName, uint64_t callbackId)
        {
            if (!OnMainThread("UIDocumentComponent.BindCommand") || !s_Scene)
                return;
            s_Scene->GetGameUI().BindCommand(UUID(entityID), std::string(commandName),
                [callbackId](const std::string& param)
                {
                    if (s_ManagedUICallback)
                        s_ManagedUICallback(callbackId,
                                            reinterpret_cast<const uint8_t*>(param.data()),
                                            static_cast<int32_t>(param.size()));
                });
        }

        void UIOnClick(uint64_t entityID, Coral::String elementName, uint64_t callbackId)
        {
            if (!OnMainThread("UIDocumentComponent.OnClick") || !s_Scene)
                return;
            s_Scene->GetGameUI().OnClick(UUID(entityID), std::string(elementName),
                [callbackId]()
                {
                    if (s_ManagedUICallback)
                        s_ManagedUICallback(callbackId, nullptr, 0);
                });
        }

        Coral::Bool32 UISetText(uint64_t entityID, Coral::String elementName, Coral::String text)
        {
            if (!OnMainThread("UIDocumentComponent.SetText") || !s_Scene)
                return false;
            return s_Scene->GetGameUI().SetElementText(UUID(entityID), std::string(elementName), std::string(text));
        }

        Coral::Bool32 UISetElementVisible(uint64_t entityID, Coral::String elementName, Coral::Bool32 visible)
        {
            if (!OnMainThread("UIDocumentComponent.SetElementVisible") || !s_Scene)
                return false;
            return s_Scene->GetGameUI().SetElementVisible(UUID(entityID), std::string(elementName), static_cast<bool>(visible));
        }

        Coral::Bool32 UISetOpacity(uint64_t entityID, Coral::String elementName, float opacity)
        {
            if (!OnMainThread("UIDocumentComponent.SetOpacity") || !s_Scene)
                return false;
            return s_Scene->GetGameUI().SetElementOpacity(UUID(entityID), std::string(elementName), opacity);
        }

        Coral::Bool32 UISetProgress(uint64_t entityID, Coral::String elementName, float value)
        {
            if (!OnMainThread("UIDocumentComponent.SetProgress") || !s_Scene)
                return false;
            return s_Scene->GetGameUI().SetElementProgress(UUID(entityID), std::string(elementName), value);
        }

        Coral::Bool32 UIPlayStoryboard(uint64_t entityID, Coral::String storyboardName, Coral::Bool32 restart)
        {
            if (!OnMainThread("UIDocumentComponent.PlayStoryboard") || !s_Scene)
                return false;
            return s_Scene->GetGameUI().PlayStoryboard(UUID(entityID), std::string(storyboardName), static_cast<bool>(restart));
        }

        Coral::Bool32 UIStopStoryboard(uint64_t entityID, Coral::String storyboardName)
        {
            if (!OnMainThread("UIDocumentComponent.StopStoryboard") || !s_Scene)
                return false;
            return s_Scene->GetGameUI().StopStoryboard(UUID(entityID), std::string(storyboardName));
        }

        uint64_t UIFindPrimaryScreen()
        {
            if (!s_Scene)
                return 0;
            return static_cast<uint64_t>(s_Scene->GetGameUI().FindPrimaryScreenEntity(*s_Scene));
        }

        // The Animator's graph parameters (Nox.AnimatorComponent.SetFloat/SetBool/...). Written into the
        // component's GraphInstance.Parameters, which the animation graph's GetParameter nodes read next frame.
        AnimatorComponent* FindAnimator(uint64_t entityID)
        {
            if (!s_Scene) return nullptr;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            return entity && entity.HasComponent<AnimatorComponent>() ? &entity.GetComponent<AnimatorComponent>() : nullptr;
        }

        void AnimatorSetFloat(uint64_t entityID, Coral::String name, float value)
        {
            if (AnimatorComponent* animator = FindAnimator(entityID))
                animator->GraphInstance.SetFloat(std::string(name), value);
        }

        float WorldUnitsPerMeter()
        {
            return WorldUnits::PerMeter();
        }

        float AnimatorGetFloat(uint64_t entityID, Coral::String name)
        {
            AnimatorComponent* animator = FindAnimator(entityID);
            return animator ? animator->GraphInstance.GetFloat(std::string(name)) : 0.0f;
        }

        void AnimatorSetBool(uint64_t entityID, Coral::String name, Coral::Bool32 value)
        {
            if (AnimatorComponent* animator = FindAnimator(entityID))
                animator->GraphInstance.SetBool(std::string(name), value != 0);
        }

        Coral::Bool32 AnimatorGetBool(uint64_t entityID, Coral::String name)
        {
            AnimatorComponent* animator = FindAnimator(entityID);
            return animator && animator->GraphInstance.GetBool(std::string(name));
        }

        // Active (Nox.Entity.Active / ActiveInHierarchy / SetActive; Unity's activeSelf / activeInHierarchy / SetActive): the Inspector's
        // Active switch (the Hierarchy's eye only hides in the editor's view). Switched off, the entity and everything under it are out of the game (InactiveComponent).
        Coral::Bool32 EntityGetActive(uint64_t entityID)
        {
            if (!s_Scene) return false;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            return entity && !entity.HasComponent<InactiveComponent>();
        }

        Coral::Bool32 EntityGetActiveInHierarchy(uint64_t entityID)
        {
            // Walked here rather than read from the cached tag: a SetActive earlier this frame counts at once.
            if (!s_Scene) return false;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity)
                return false;
            for (Entity up = entity; up; up = up.GetParent())
                if (up.HasComponent<InactiveComponent>())
                    return false;
            return true;
        }

        void EntitySetActive(uint64_t entityID, Coral::Bool32 active)
        {
            if (!s_Scene || !OnMainThread("Entity.SetActive")) return;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity)
                return;
            if (active && entity.HasComponent<InactiveComponent>())
                entity.RemoveComponent<InactiveComponent>();
            else if (!active && !entity.HasComponent<InactiveComponent>())
                entity.AddComponent<InactiveComponent>();
        }

        // IK targets (Nox.AnimatorComponent.SetIKTarget / ClearIKTarget): world positions the graph's Two Bone IK and Look At nodes
        // reach for, by name.
        void AnimatorSetIKTarget(uint64_t entityID, Coral::String name, double x, double y, double z, float weight)
        {
            if (AnimatorComponent* animator = FindAnimator(entityID))
                animator->IKTargets[std::string(name)] = { glm::dvec3(x, y, z), std::clamp(weight, 0.0f, 1.0f) };
        }

        void AnimatorClearIKTarget(uint64_t entityID, Coral::String name)
        {
            if (AnimatorComponent* animator = FindAnimator(entityID))
                animator->IKTargets.erase(std::string(name));
        }

        // Montages (Nox.AnimatorComponent.PlayMontage): the clip by its path relative to the asset folder.
        Coral::Bool32 AnimatorPlayMontage(uint64_t entityID, Coral::String clipPath, Coral::String slot, float blendIn, float blendOut, float rate)
        {
            AnimatorComponent* animator = FindAnimator(entityID);
            if (!animator)
                return false;
            const std::string path = std::string(clipPath);
            const AssetHandle clip = AssetManager::ResolvePath(path, AssetType::AnimationSequence);
            if (clip == 0)
            {
                NOX_CORE_WARN("PlayMontage: no animation clip at '{}'", path);
                return false;
            }
            AssetManager::RequestAsset(clip);
            animator->GraphInstance.PlayMontage(clip, std::string(slot), rate, blendIn, blendOut);
            return true;
        }

        void AnimatorStopMontage(uint64_t entityID, Coral::String slot, float blendOut)
        {
            if (AnimatorComponent* animator = FindAnimator(entityID))
                animator->GraphInstance.StopMontage(std::string(slot), blendOut);
        }

        Coral::Bool32 AnimatorIsMontagePlaying(uint64_t entityID, Coral::String slot)
        {
            AnimatorComponent* animator = FindAnimator(entityID);
            return animator && animator->GraphInstance.IsMontagePlaying(std::string(slot));
        }

        // Nox.MeshComponent's morph target weights (MeshComponent::MorphWeights: they win over animation and the sequencer).
        MeshComponent* FindMesh(uint64_t entityID)
        {
            if (!s_Scene) return nullptr;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            return entity && entity.HasComponent<MeshComponent>() ? &entity.GetComponent<MeshComponent>() : nullptr;
        }

        void MeshSetMorphWeight(uint64_t entityID, Coral::String target, float weight)
        {
            if (MeshComponent* mesh = FindMesh(entityID))
                mesh->MorphWeights[std::string(target)] = weight;
        }

        float MeshGetMorphWeight(uint64_t entityID, Coral::String target)
        {
            const MeshComponent* mesh = FindMesh(entityID);
            if (!mesh)
                return 0.0f;
            const std::string name(target);
            for (const std::map<std::string, float>* weights : { &mesh->MorphWeights, &mesh->SequencerMorphWeights, &mesh->AnimatedMorphWeights })
                if (const auto found = weights->find(name); found != weights->end())
                    return found->second;
            for (const auto& [targetName, weight] : GetMeshMorphTargets(mesh->Mesh))
                if (targetName == name)
                    return weight;
            return 0.0f;
        }

        void MeshClearMorphWeight(uint64_t entityID, Coral::String target)
        {
            if (MeshComponent* mesh = FindMesh(entityID))
            {
                const std::string name(target);
                if (name.empty())
                    mesh->MorphWeights.clear();
                else
                    mesh->MorphWeights.erase(name);
            }
        }

        // Nox.MeshComponent's material graph parameters (MaterialComponent::GraphParameters: Unreal's SetScalarParameterValue and friends on
        // a dynamic material instance). `slot` < 0: every slot of the entity's mesh. The entity draws with material records of its own from
        // the next frame (Scene step 7), its slot materials' other values unchanged.
        uint32_t ScriptSlot(int32_t slot)
        {
            return slot < 0 ? UINT32_MAX : static_cast<uint32_t>(slot);
        }

        MaterialComponent* FindOrAddMaterials(uint64_t entityID)
        {
            if (!s_Scene) return nullptr;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity || !entity.HasComponent<MeshComponent>())
                return nullptr; // (nothing drawn to set it on)
            return entity.HasComponent<MaterialComponent>() ? &entity.GetComponent<MaterialComponent>() : &entity.AddComponent<MaterialComponent>();
        }

        void MeshSetGraphParameter(uint64_t entityID, Coral::String name, float x, float y, float z, float w, int32_t slot)
        {
            MaterialComponent* materials = FindOrAddMaterials(entityID);
            const std::string parameterName(name);
            if (!materials || parameterName.empty())
                return;
            MaterialComponent::GraphParameter* parameter = materials->FindGraphParameter(parameterName, false, ScriptSlot(slot));
            if (!parameter)
                parameter = &materials->GraphParameters.emplace_back(MaterialComponent::GraphParameter{ parameterName, false, glm::vec4(0.0f), {}, ScriptSlot(slot) });
            parameter->Value = glm::vec4(x, y, z, w);
        }

        void MeshSetGraphTexture(uint64_t entityID, Coral::String name, Coral::String texture, int32_t slot)
        {
            MaterialComponent* materials = FindOrAddMaterials(entityID);
            const std::string parameterName(name);
            if (!materials || parameterName.empty())
                return;
            MaterialComponent::GraphParameter* parameter = materials->FindGraphParameter(parameterName, true, ScriptSlot(slot));
            if (!parameter)
                parameter = &materials->GraphParameters.emplace_back(MaterialComponent::GraphParameter{ parameterName, true, glm::vec4(0.0f), {}, ScriptSlot(slot) });
            parameter->Texture = std::filesystem::path(std::string(texture)).generic_string();
        }

        // The value a scalar / vector graph parameter has on the entity now (4 floats, a scalar's in [0]): its own (the last entry for that
        // slot or every slot), else the slot material's (.nmat override, else the graph's default -- once the graph is built). False when
        // nothing has that name.
        Coral::Bool32 MeshGetGraphParameter(uint64_t entityID, Coral::String name, int32_t slot, float* outValue)
        {
            if (!s_Scene || !outValue) return false;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity || !entity.HasComponent<MeshComponent>())
                return false;
            const std::string parameterName(name);
            const MeshComponent& mesh = entity.GetComponent<MeshComponent>();
            const uint32_t drawnSlot = slot < 0 ? mesh.SubmeshIndex : static_cast<uint32_t>(slot);
            auto write = [&](const glm::vec4& value)
            {
                for (int i = 0; i < 4; ++i)
                    outValue[i] = value[i];
                return true;
            };
            const MaterialComponent* materials = entity.HasComponent<MaterialComponent>() ? &entity.GetComponent<MaterialComponent>() : nullptr;
            if (materials)
                for (auto parameter = materials->GraphParameters.rbegin(); parameter != materials->GraphParameters.rend(); ++parameter)
                    if (!parameter->IsTexture && parameter->Name == parameterName && (parameter->Slot == UINT32_MAX || parameter->Slot == drawnSlot))
                        return write(parameter->Value);
            // The slot's material: the entity's override, else the mesh's own .nmat.
            AssetHandle material = materials && drawnSlot < materials->MaterialAssets.size() ? materials->MaterialAssets[drawnSlot] : AssetHandle(0);
            if (material == 0 && mesh.Mesh != 0)
            {
                const AssetType type = AssetManager::GetAssetType(mesh.Mesh);
                const std::vector<AssetHandle>* meshMaterials = nullptr;
                if (const StaticMesh* staticMesh = type == AssetType::StaticMesh ? AssetManager::FindLoadedAsset<StaticMesh>(mesh.Mesh) : nullptr)
                    meshMaterials = &staticMesh->GetMaterialAssets();
                else if (const Mesh* skinned = type == AssetType::Mesh ? AssetManager::FindLoadedAsset<Mesh>(mesh.Mesh) : nullptr)
                    meshMaterials = &skinned->GetMaterialAssets();
                if (meshMaterials && drawnSlot < meshMaterials->size())
                    material = (*meshMaterials)[drawnSlot];
            }
            const Material* loaded = material != 0 && AssetManager::IsAssetHandleValid(material) ? AssetManager::FindLoadedAsset<Material>(material) : nullptr;
            if (!loaded)
                return false;
            const MaterialData& data = loaded->GetData();
            for (const MaterialGraphParameterValue& value : data.GraphParameters)
                if (!value.IsTexture && value.Name == parameterName)
                    return write(value.Value);
            const MaterialGraphProgram* program = nullptr;
            if (data.SurfaceGraph.empty() || Renderer::FindMaterialGraph(data.SurfaceGraph, &program) == 0xFFFFFFFFu || !program)
                return false;
            for (const MaterialGraphParameter& parameter : program->Parameters)
                if (parameter.Type != MaterialGraphParameter::Kind::Texture && parameter.Name == parameterName)
                    return write(parameter.Default);
            return false;
        }

        // Gives the parameter (scalar, vector and texture of that name) back to the slot material; an empty name: every one.
        void MeshClearGraphParameter(uint64_t entityID, Coral::String name, int32_t slot)
        {
            if (!s_Scene) return;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity || !entity.HasComponent<MaterialComponent>())
                return;
            const std::string parameterName(name);
            std::vector<MaterialComponent::GraphParameter>& parameters = entity.GetComponent<MaterialComponent>().GraphParameters;
            std::erase_if(parameters, [&](const MaterialComponent::GraphParameter& parameter)
            {
                return (parameterName.empty() || parameter.Name == parameterName) && (slot < 0 || parameter.Slot == static_cast<uint32_t>(slot));
            });
        }

        // Nox.Entity's metadata (MetadataComponent). A value comes back as UTF-8 into the caller's buffer: its length in bytes (what
        // to allocate when it is more than `capacity`), -1 when the entity has no such key.
        int32_t EntityGetMetadata(uint64_t entityID, Coral::String key, uint8_t* buffer, int32_t capacity)
        {
            if (!s_Scene) return -1;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity || !entity.HasComponent<MetadataComponent>())
                return -1;
            const std::string* value = entity.GetComponent<MetadataComponent>().Find(std::string(key));
            if (!value)
                return -1;
            if (buffer && capacity > 0)
                std::memcpy(buffer, value->data(), std::min<size_t>(value->size(), static_cast<size_t>(capacity)));
            return static_cast<int32_t>(value->size());
        }

        void EntitySetMetadata(uint64_t entityID, Coral::String key, Coral::String value)
        {
            if (!s_Scene) return;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity)
                return;
            auto& metadata = entity.HasComponent<MetadataComponent>() ? entity.GetComponent<MetadataComponent>()
                                                                      : entity.AddComponent<MetadataComponent>();
            const std::string name(key);
            for (auto& [existing, text] : metadata.Values)
            {
                if (existing == name)
                {
                    text = std::string(value);
                    return;
                }
            }
            metadata.Values.emplace_back(name, std::string(value));
        }

        Coral::Bool32 EntityRemoveMetadata(uint64_t entityID, Coral::String key)
        {
            if (!s_Scene) return false;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity || !entity.HasComponent<MetadataComponent>())
                return false;
            const std::string name(key);
            return std::erase_if(entity.GetComponent<MetadataComponent>().Values, [&](const auto& pair) { return pair.first == name; }) > 0;
        }

        // Nox.Entity's material variants (MaterialVariants: the entity and everything below it, a model's whole set).
        Coral::Bool32 EntitySetMaterialVariant(uint64_t entityID, Coral::String variant)
        {
            if (!s_Scene) return false;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            return entity && MaterialVariants::Select(*s_Scene, entity, std::string(variant));
        }

        // By index into the list (-1: the meshes' own materials).
        Coral::Bool32 EntitySetMaterialVariantIndex(uint64_t entityID, int32_t index)
        {
            if (!s_Scene) return false;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity)
                return false;
            if (index < 0)
                return MaterialVariants::Select(*s_Scene, entity, "");
            const std::vector<std::string> variants = MaterialVariants::List(*s_Scene, entity);
            return index < static_cast<int32_t>(variants.size()) && MaterialVariants::Select(*s_Scene, entity, variants[index]);
        }

        int32_t EntityGetMaterialVariantCount(uint64_t entityID)
        {
            if (!s_Scene) return 0;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            return entity ? static_cast<int32_t>(MaterialVariants::List(*s_Scene, entity).size()) : 0;
        }

        // The variant shown now: its index, -1 for the meshes' own materials, -2 for anything else (slots set by hand).
        int32_t EntityGetMaterialVariantIndex(uint64_t entityID)
        {
            if (!s_Scene) return -1;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity)
                return -1;
            const std::optional<std::string> current = MaterialVariants::Current(*s_Scene, entity);
            if (!current)
                return -2;
            if (current->empty())
                return -1;
            const std::vector<std::string> variants = MaterialVariants::List(*s_Scene, entity);
            const auto found = std::find(variants.begin(), variants.end(), *current);
            return found != variants.end() ? static_cast<int32_t>(found - variants.begin()) : -2;
        }

        // The Timeline Player (Nox.TimelinePlayerComponent): the next update plays from Time (Scene::UpdateTimelines).
        TimelinePlayerComponent* FindTimelinePlayer(uint64_t entityID)
        {
            if (!s_Scene) return nullptr;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            return entity && entity.HasComponent<TimelinePlayerComponent>() ? &entity.GetComponent<TimelinePlayerComponent>() : nullptr;
        }

        void TimelinePlay(uint64_t entityID, Coral::Bool32 fromStart)
        {
            if (TimelinePlayerComponent* player = FindTimelinePlayer(entityID))
            {
                if (fromStart)
                    player->Time = 0.0f;
                player->Playing = true;
            }
        }

        void TimelineStop(uint64_t entityID)
        {
            if (TimelinePlayerComponent* player = FindTimelinePlayer(entityID))
                player->Playing = false;
        }

        Coral::Bool32 TimelineIsPlaying(uint64_t entityID)
        {
            TimelinePlayerComponent* player = FindTimelinePlayer(entityID);
            return player && player->Playing;
        }

        float TimelineGetTime(uint64_t entityID)
        {
            TimelinePlayerComponent* player = FindTimelinePlayer(entityID);
            return player ? player->Time : 0.0f;
        }

        void TimelineSetTime(uint64_t entityID, float time)
        {
            if (TimelinePlayerComponent* player = FindTimelinePlayer(entityID))
                player->Time = std::max(time, 0.0f);
        }

        void TimelineSetSpeed(uint64_t entityID, float speed)
        {
            if (TimelinePlayerComponent* player = FindTimelinePlayer(entityID))
                player->Speed = speed;
        }

        // Audio (Nox.Audio, Nox.AudioSourceComponent; docs/Audio_Architecture_Plan_2026.md §9). A sound -- an audio clip or an audio
        // graph -- by its path under the asset directory, its extension optional ("Sounds/Explosion" finds Sounds/Explosion.wav /
        // .ogg / .flac / .mp3 / .naudiograph).
        AssetHandle FindSound(const std::string& path, const char* call)
        {
            const std::filesystem::path soundPath(path);
            AssetHandle sound = AssetManager::ResolvePath(soundPath, AssetType::AudioClip);
            if (sound == 0)
                sound = AssetManager::ResolvePath(soundPath, AssetType::AudioGraph);
            for (const char* extension : { ".wav", ".ogg", ".flac", ".mp3", ".naudiograph" })
            {
                if (sound != 0 || soundPath.has_extension())
                    break;
                const std::filesystem::path candidate(path + extension);
                sound = AssetManager::ResolvePath(candidate, std::string_view(extension) == ".naudiograph" ? AssetType::AudioGraph : AssetType::AudioClip);
            }
            if (sound != 0 || !Project::GetActive())
            {
                if (sound == 0)
                    NOX_CORE_ERROR("[C#] {}: no sound '{}' in the asset registry", call, path);
                return sound;
            }
            // Not at that exact spelling: the same path in another letter case (Windows folders ignore it), else say where sounds of that
            // name are -- paths start at the asset folder ("Sounds/Footsteps" is Assets/Sounds/Footsteps.naudiograph).
            auto lower = [](std::string text)
            {
                std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                return text;
            };
            const std::string wanted = lower(soundPath.has_extension() ? soundPath.generic_string()
                                                                       : (soundPath.parent_path() / soundPath.stem()).generic_string());
            const std::string wantedName = lower(soundPath.stem().string());
            std::vector<std::string> sameName;
            for (const auto& [handle, metadata] : Project::GetActive()->GetEditorAssetManager()->GetAssetRegistry())
            {
                if (metadata.Type != AssetType::AudioClip && metadata.Type != AssetType::AudioGraph)
                    continue;
                const std::filesystem::path& file = metadata.FilePath;
                const std::string withoutExtension = lower((file.parent_path() / file.stem()).generic_string());
                if (withoutExtension == wanted || lower(file.generic_string()) == wanted)
                    return handle;
                if (lower(file.stem().string()) == wantedName)
                    sameName.push_back((file.parent_path() / file.stem()).generic_string());
            }
            if (sameName.empty())
                NOX_CORE_ERROR("[C#] {}: no sound '{}' in the asset registry (paths start at the asset folder, e.g. \"Sounds/Footsteps\")", call, path);
            else
            {
                std::string list;
                for (const std::string& candidate : sameName)
                    list += (list.empty() ? "\"" : ", \"") + candidate + "\"";
                NOX_CORE_ERROR("[C#] {}: no sound '{}'; a sound of that name is at {} -- use that path", call, path, list);
            }
            return 0;
        }

        // A mixer bus by its name ("Music", any letter case); a name that is no bus is reported (with the buses there are), not taken
        // as Master.
        bool FindAudioBus(const std::string& name, uint64_t& outBus, const char* call)
        {
            if (const AudioMixerBus* bus = AudioMixer::FindBus(name))
            {
                outBus = bus->Id;
                return true;
            }
            std::string list;
            for (const AudioMixerBus& bus : AudioMixer::GetData().Buses)
                list += (list.empty() ? "" : ", ") + bus.Name;
            NOX_CORE_ERROR("[C#] {}: no bus '{}' in the mixer ({})", call, name, list);
            return false;
        }

        void AudioPlayOneShot(Coral::String path, double x, double y, double z, float volume, Coral::Bool32 spatial, Coral::String busName)
        {
            if (!s_Scene || !OnMainThread("Audio.PlayOneShot")) return;
            uint64_t bus = 0;
            if (!FindAudioBus(std::string(busName), bus, "Audio.PlayOneShot"))
                return;
            if (const AssetHandle sound = FindSound(std::string(path), "Audio.PlayOneShot"))
                s_Scene->PlayOneShot(sound, { x, y, z }, volume, spatial, bus);
        }

        void AudioSetBusVolume(Coral::String busName, float volume)
        {
            uint64_t bus = 0;
            if (OnMainThread("Audio.SetBusVolume") && FindAudioBus(std::string(busName), bus, "Audio.SetBusVolume"))
                AudioMixer::SetGameVolume(bus, volume); // on top of the mix (a game's options menu)
        }

        float AudioGetBusVolume(Coral::String busName)
        {
            uint64_t bus = 0;
            return FindAudioBus(std::string(busName), bus, "Audio.GetBusVolume") ? AudioMixer::GetGameVolume(bus) : 0.0f;
        }

        void AudioSetHeadphones(Coral::Bool32 headphones)
        {
            if (OnMainThread("Audio.SetHeadphones"))
                AudioMixer::SetGameHeadphones(headphones != 0);
        }

        Coral::Bool32 AudioGetHeadphones()
        {
            return AudioMixer::GetHeadphones();
        }

        Coral::Bool32 AudioSetSnapshot(Coral::String name, float seconds)
        {
            if (!OnMainThread("Audio.SetSnapshot"))
                return false;
            const std::string snapshot(name);
            if (AudioMixer::SetSnapshot(snapshot, seconds))
                return true;
            std::string list = "Default";
            for (const AudioMixerSnapshot& candidate : AudioMixer::GetData().Snapshots)
                list += ", " + candidate.Name;
            NOX_CORE_ERROR("[C#] Audio.SetSnapshot: no snapshot '{}' in the mixer ({})", snapshot, list);
            return false;
        }


        Entity FindAudioSourceEntity(uint64_t entityID)
        {
            if (!s_Scene) return {};
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            return entity && entity.HasComponent<AudioSourceComponent>() ? entity : Entity{};
        }

        void AudioSourcePlay(uint64_t entityID)
        {
            if (!OnMainThread("AudioSourceComponent.Play")) return;
            if (Entity entity = FindAudioSourceEntity(entityID))
                s_Scene->PlayAudioSource(entity);
        }

        void AudioSourceStop(uint64_t entityID, float fadeOut)
        {
            if (!OnMainThread("AudioSourceComponent.Stop")) return;
            if (Entity entity = FindAudioSourceEntity(entityID))
                s_Scene->StopAudioSource(entity, fadeOut);
        }

        Coral::Bool32 AudioSourceIsPlaying(uint64_t entityID)
        {
            Entity entity = FindAudioSourceEntity(entityID);
            return entity && s_Scene->IsAudioSourcePlaying(entity);
        }

        float AudioSourceGetFloat(uint64_t entityID, int32_t field)
        {
            Entity entity = FindAudioSourceEntity(entityID);
            if (!entity) return 0.0f;
            const auto& source = entity.GetComponent<AudioSourceComponent>();
            return field == 0 ? source.Volume : field == 1 ? source.Pitch : field == 2 ? (source.Loop ? 1.0f : 0.0f) : 0.0f;
        }

        // (applied to a playing sound by the next frame's Scene::UpdateAudio)
        void AudioSourceSetFloat(uint64_t entityID, int32_t field, float value)
        {
            Entity entity = FindAudioSourceEntity(entityID);
            if (!entity) return;
            auto& source = entity.GetComponent<AudioSourceComponent>();
            if (field == 0) source.Volume = std::max(value, 0.0f);
            else if (field == 1) source.Pitch = std::max(value, 0.0f);
            else if (field == 2) source.Loop = value != 0.0f;
        }

        // The sound it plays next (Play); false when there is no such sound.
        Coral::Bool32 AudioSourceSetSound(uint64_t entityID, Coral::String path)
        {
            Entity entity = FindAudioSourceEntity(entityID);
            if (!entity) return false;
            const AssetHandle sound = FindSound(std::string(path), "AudioSourceComponent.SetSound");
            if (sound == 0) return false;
            entity.GetComponent<AudioSourceComponent>().Sound = sound;
            return true;
        }

        // An audio graph parameter: type 0 float, 1 int, 2 bool.
        void AudioSourceSetParameter(uint64_t entityID, Coral::String name, float value, int32_t type)
        {
            if (!OnMainThread("AudioSourceComponent.SetFloat")) return;
            Entity entity = FindAudioSourceEntity(entityID);
            if (!entity) return;
            const NodeGraphValue typed = type == 1 ? NodeGraphValue(static_cast<int32_t>(value)) : type == 2 ? NodeGraphValue(value != 0.0f) : NodeGraphValue(value);
            s_Scene->SetAudioSourceParameter(entity, std::string(name), typed);
        }

        void AudioSourceFireParameter(uint64_t entityID, Coral::String name)
        {
            if (!OnMainThread("AudioSourceComponent.Trigger")) return;
            if (Entity entity = FindAudioSourceEntity(entityID))
                s_Scene->FireAudioSourceParameter(entity, std::string(name));
        }

        // The Character Controller 3D (Nox.CharacterControllerComponent): inputs are read by the next fixed physics
        // step, state is what the last step produced.
        CharacterController3DComponent* FindCharacter(uint64_t entityID)
        {
            if (!s_Scene) return nullptr;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            return entity && entity.HasComponent<CharacterController3DComponent>() ? &entity.GetComponent<CharacterController3DComponent>() : nullptr;
        }

        void CharacterSetMoveVelocity(uint64_t entityID, float x, float y, float z)
        {
            if (CharacterController3DComponent* character = FindCharacter(entityID))
                character->MoveVelocity = { x, y, z };
        }

        void CharacterJump(uint64_t entityID, float speed)
        {
            if (CharacterController3DComponent* character = FindCharacter(entityID))
                character->JumpSpeed = speed;
        }

        Coral::Bool32 CharacterIsGrounded(uint64_t entityID)
        {
            CharacterController3DComponent* character = FindCharacter(entityID);
            return character && character->IsGrounded;
        }

        void CharacterGetVelocity(uint64_t entityID, ManagedVector3* outVelocity)
        {
            CharacterController3DComponent* character = FindCharacter(entityID);
            const glm::vec3 velocity = character ? character->Velocity : glm::vec3(0.0f);
            *outVelocity = { velocity.x, velocity.y, velocity.z };
        }

        ManagedTransform ToManagedTransform(const TransformComponent& transform)
        {
            return {
                { transform.Translation.x, transform.Translation.y, transform.Translation.z },
                { transform.Rotation.x, transform.Rotation.y, transform.Rotation.z },
                { transform.Scale.x, transform.Scale.y, transform.Scale.z }
            };
        }

        TransformComponent FromManagedTransform(const ManagedTransform& transform)
        {
            TransformComponent result;
            result.Translation = { transform.Position.X, transform.Position.Y, transform.Position.Z };
            result.Rotation = { transform.Rotation.X, transform.Rotation.Y, transform.Rotation.Z };
            result.Scale = { transform.Scale.X, transform.Scale.Y, transform.Scale.Z };
            return result;
        }

        void GetLocalTransform(uint64_t entityID, ManagedTransform* value)
        {
            if (!s_Scene || !value) return;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity || !entity.HasComponent<TransformComponent>()) return;
            *value = ToManagedTransform(entity.GetComponent<TransformComponent>());
        }

        void SetLocalTransform(uint64_t entityID, const ManagedTransform* value)
        {
            if (!s_Scene || !value) return;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity || !entity.HasComponent<TransformComponent>()) return;
            entity.GetComponent<TransformComponent>() = FromManagedTransform(*value);
            entity.MarkTransformDirty();
        }

        void GetWorldTransform(uint64_t entityID, ManagedTransform* value)
        {
            if (!s_Scene || !value) return;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity || !entity.HasComponent<TransformComponent>()) return;
            // As it is now, not as last propagated: a script may have made or moved it (or a parent) this frame.
            const glm::dmat4 world = ComposeWorldMatrix(entity);
            TransformComponent transform;
            Math::DecomposeTransform(world, transform.Translation, transform.Rotation, transform.Scale);
            *value = ToManagedTransform(transform);
        }

        void SetWorldTransform(uint64_t entityID, const ManagedTransform* value)
        {
            if (!s_Scene || !value) return;
            Entity entity = s_Scene->GetEntityByUUID(UUID(entityID));
            if (!entity || !entity.HasComponent<TransformComponent>()) return;
            RefreshWorldMatrix(entity.GetParent());
            entity.SetWorldTransform(FromManagedTransform(*value).GetTransform());
        }
    }

    bool DotNetBackend::Initialize(const std::filesystem::path& runtimeDirectory)
    {
        // A game shipped with its own .NET runtime (dotnet/ next to it, File > Package Game "Self-contained .NET"): Coral looks
        // there first (NOX_DOTNET_ROOT, a patch in NoxCore/CMake/Dependencies.cmake), so no system-wide install is needed.
        if (const std::filesystem::path privateRuntime = runtimeDirectory / "dotnet"; std::filesystem::exists(privateRuntime / "host/fxr"))
        {
            // The C runtime's environment (Coral reads it with std::getenv; hostfxr reads DOTNET_ROOT for the shared framework).
            for (const char* name : { "NOX_DOTNET_ROOT", "DOTNET_ROOT" })
            {
#ifdef _WIN32
                _putenv_s(name, privateRuntime.string().c_str());
#else
                setenv(name, privateRuntime.string().c_str(), 1);
#endif
            }
            NOX_CORE_INFO("Scripts: using the .NET runtime shipped in {}", privateRuntime.generic_string());
        }

        Coral::HostSettings settings;
        settings.CoralDirectory = runtimeDirectory.string();
        // Coral says how serious each message is: "Added ALC ..." is Trace and "Loading assembly ..." Info -- they were all logged
        // as errors (red in the Output Log on every script reload).
        settings.MessageCallback = [](std::string_view message, Coral::MessageLevel level)
        {
            switch (level)
            {
            case Coral::MessageLevel::Error: NOX_CORE_ERROR("[Coral] {}", message); break;
            case Coral::MessageLevel::Warning: NOX_CORE_WARN("[Coral] {}", message); break;
            default: NOX_CORE_INFO("[Coral] {}", message); break;
            }
        };
        settings.ExceptionCallback = [](std::string_view message)
        {
            NOX_CORE_ERROR("[C# exception] {}", message);
        };
        return m_Host.Initialize(std::move(settings)) == Coral::CoralInitStatus::Success;
    }

    void DotNetBackend::Shutdown()
    {
        s_ManagedUICallback = nullptr;
        s_ManagedVoxelEdit = nullptr;
        WaitForJobs(2000);
        ClearModule();
        m_Host.Shutdown();
    }

    namespace
    {
        bool GetMemberBool(const Coral::ManagedObject& object, std::string_view name, bool isProperty)
        {
            if (!isProperty)
                return object.GetFieldValue<bool>(name);
            Coral::Bool32 value = 0;
            object.GetPropertyValueRaw(name, &value);
            return value != 0;
        }

        void SetMemberBool(Coral::ManagedObject& object, std::string_view name, bool isProperty, bool value)
        {
            if (!isProperty)
            {
                object.SetFieldValue(name, value);
                return;
            }
            // Coral's ManagedObject.SetPropertyValue calls Marshalling.MarshalPointer which reads 1 byte for bool.
            object.SetPropertyValueRaw(name, &value);
        }

        std::string GetMemberString(const Coral::ManagedObject& object, std::string_view name, bool isProperty)
        {
            if (!isProperty)
                return object.GetFieldValue<std::string>(name);
            Coral::String raw;
            object.GetPropertyValueRaw(name, &raw);
            std::string result = raw.Data() ? std::string(raw) : std::string();
            Coral::String::Free(raw);
            return result;
        }

        void SetMemberString(Coral::ManagedObject& object, std::string_view name, bool isProperty, const std::string& value)
        {
            if (!isProperty)
            {
                object.SetFieldValue(name, value);
                return;
            }
            Coral::String raw = Coral::String::New(value);
            object.SetPropertyValueRaw(name, &raw);
            Coral::String::Free(raw);
        }

        int64_t GetMemberEnum(const Coral::ManagedObject& object, std::string_view name, bool isProperty, uint8_t byteSize)
        {
            auto readRaw = [&](void* dst)
            {
                if (isProperty) object.GetPropertyValueRaw(name, dst);
                else object.GetFieldValueRaw(name, dst);
            };
            switch (byteSize)
            {
                case 1: { int8_t v = 0; readRaw(&v); return static_cast<int64_t>(v); }
                case 2: { int16_t v = 0; readRaw(&v); return static_cast<int64_t>(v); }
                case 8: { int64_t v = 0; readRaw(&v); return v; }
                default: { int32_t v = 0; readRaw(&v); return static_cast<int64_t>(v); }
            }
        }

        void SetMemberEnum(Coral::ManagedObject& object, std::string_view name, bool isProperty, int64_t value)
        {
            // Coral's Marshalling.MarshalEnum reads 1, 2, 4, or 8 bytes from the pointer (little-endian low bytes match).
            if (isProperty) object.SetPropertyValueRaw(name, &value);
            else object.SetFieldValueRaw(name, &value);
        }

        std::vector<std::pair<std::string, int64_t>> ParseEnumMembers(std::string_view encoded, uint8_t& outByteSize)
        {
            outByteSize = 4;
            std::vector<std::pair<std::string, int64_t>> options;
            size_t pos = 0;
            bool firstLine = true;
            while (pos < encoded.size())
            {
                size_t end = encoded.find('\n', pos);
                if (end == std::string_view::npos)
                    end = encoded.size();
                std::string_view line = encoded.substr(pos, end - pos);
                if (!line.empty() && line.back() == '\r')
                    line.remove_suffix(1);
                if (firstLine)
                {
                    firstLine = false;
                    int32_t sz = 4;
                    if (!line.empty() && line.find('=') == std::string_view::npos &&
                        std::from_chars(line.data(), line.data() + line.size(), sz).ec == std::errc{})
                    {
                        outByteSize = static_cast<uint8_t>(std::clamp(sz, 1, 8));
                        pos = end + 1;
                        continue;
                    }
                }
                const size_t eq = line.find('=');
                if (eq != std::string_view::npos && eq > 0 && eq + 1 < line.size())
                {
                    int64_t value = 0;
                    const char* first = line.data() + eq + 1;
                    const char* last = line.data() + line.size();
                    if (std::from_chars(first, last, value).ec == std::errc{})
                        options.emplace_back(std::string(line.substr(0, eq)), value);
                }
                pos = end + 1;
            }
            return options;
        }

        // SimScheduler internal calls (GS1)
        uint64_t SimGetCurrentTick() { return s_Scene ? s_Scene->GetSimScheduler().GetCurrentTick() : 0; }
        double SimGetFixedDelta() { return s_Scene ? s_Scene->GetSimScheduler().GetFixedDelta() : (1.0 / 60.0); }
        double SimGetElapsedTime() { return s_Scene ? s_Scene->GetSimScheduler().GetElapsedTime() : 0.0; }
        float SimGetInterpolationAlpha() { return s_Scene ? s_Scene->GetSimScheduler().GetInterpolationAlpha() : 0.0f; }
        uint32_t SimGetTickRate() { return s_Scene ? s_Scene->GetSimScheduler().GetTickRate() : SimScheduler::kDefaultTickRate; }
        void SimSetTickRate(uint32_t hz) { if (s_Scene && OnMainThread("Sim.TickRate")) s_Scene->GetSimScheduler().SetTickRate(hz); }
        float SimGetTimeScale() { return s_Scene ? s_Scene->GetSimScheduler().GetTimeScale() : 1.0f; }
        void SimSetTimeScale(float scale) { if (s_Scene && OnMainThread("Sim.TimeScale")) s_Scene->GetSimScheduler().SetTimeScale(scale); }
        Coral::Bool32 SimGetPaused() { return s_Scene && s_Scene->GetSimScheduler().IsPaused(); }
        void SimSetPaused(Coral::Bool32 paused) { if (s_Scene && OnMainThread("Sim.IsPaused")) s_Scene->GetSimScheduler().SetPaused(paused); }
        void SimStepOneTick() { if (s_Scene && OnMainThread("Sim.StepOneTick")) s_Scene->GetSimScheduler().StepOneTick(); }
        void SimSetTickPolicy(uint64_t id, uint8_t policy, uint32_t interval)
        {
            if (s_Scene && OnMainThread("Sim.SetTickPolicy"))
                s_Scene->GetSimScheduler().SetTickPolicy(id, static_cast<SimTickPolicy>(policy), interval);
        }
        void SimRemoveEntity(uint64_t id) { if (s_Scene && OnMainThread("Sim.RemoveEntity")) s_Scene->GetSimScheduler().RemoveEntity(id); }
        void SimSleep(uint64_t id) { if (s_Scene && OnMainThread("Sim.Sleep")) s_Scene->GetSimScheduler().Sleep(id); }
        void SimWake(uint64_t id) { if (s_Scene && OnMainThread("Sim.Wake")) s_Scene->GetSimScheduler().Wake(id); }
        Coral::Bool32 SimIsAwake(uint64_t id) { return s_Scene && s_Scene->GetSimScheduler().IsAwake(id); }
    }

    bool DotNetBackend::LoadModule(const std::filesystem::path& coreAssembly,
                                   const std::filesystem::path& gameAssembly,
                                   const std::filesystem::path& editorAssembly)
    {
        // Atomic hot-reload: Coral's per-ALC reflection caches let us load and validate the new context while the old one is
        // still alive. If anything fails (missing DLL, API mismatch), we unload only the new context and leave the running
        // module and its live instances untouched.
        std::string searchPath = coreAssembly.parent_path().string() + ";" +
                                 gameAssembly.parent_path().string();
        if (!editorAssembly.empty())
            searchPath += ";" + editorAssembly.parent_path().string();
        auto newLoadContext = std::make_unique<Coral::AssemblyLoadContext>(
            m_Host.CreateAssemblyLoadContext("NoxGameScripts-" + std::to_string(++m_LoadContextCount), searchPath));
        Coral::ManagedAssembly* newCore = &newLoadContext->LoadAssembly(coreAssembly.string());
        Coral::ManagedAssembly* newGame = &newLoadContext->LoadAssembly(gameAssembly.string());
        if (newCore->GetLoadStatus() != Coral::AssemblyLoadStatus::Success ||
            newGame->GetLoadStatus() != Coral::AssemblyLoadStatus::Success)
        {
            NOX_CORE_ERROR("Failed to load managed scripting assemblies '{}', '{}'", coreAssembly.string(), gameAssembly.string());
            m_Host.UnloadAssemblyLoadContext(*newLoadContext);
            return false;
        }

        const Coral::Type& api = static_cast<const Coral::ManagedAssembly*>(newCore)->GetLocalType("Nox.ScriptApi");
        {
            // The managed API this engine was written against (ScriptApi.cs): another version's internal calls do not match.
            const int32_t version = api ? api.InvokeStaticMethod<int32_t>("GetVersion") : 0;
            if (version != kScriptApiVersion)
            {
                NOX_CORE_ERROR("Nox.ScriptCore '{}' has script API version {}, the engine needs {}: rebuild NoxScriptCore (and the "
                               "game's scripts) with this engine", coreAssembly.string(), version, kScriptApiVersion);
                m_Host.UnloadAssemblyLoadContext(*newLoadContext);
                return false;
            }
        }

        RegisterInternalCalls(*newCore);

        // Discover runtime ISimulationSystem implementations from the gameplay assembly BEFORE loading any optional
        // editor-only assembly into the same ALC, so editor tools can never register runtime simulation systems.
        uint32_t newSimSystemCount = 0;
        if (const Coral::Type& simHost = static_cast<const Coral::ManagedAssembly*>(newCore)->GetLocalType("Nox.SimulationSystemHost"); simHost)
        {
            const int32_t count = simHost.InvokeStaticMethod<int32_t>("DiscoverSystems");
            if (count > 0)
                newSimSystemCount = static_cast<uint32_t>(count);
        }

        // Optional editor-only assembly (GS0: the scripts folder's Editor/*.csproj), loaded only by NoxEditor.
        Coral::ManagedAssembly* newEditor = nullptr;
        if (!editorAssembly.empty())
        {
            Coral::ManagedAssembly* loaded = &newLoadContext->LoadAssembly(editorAssembly.string());
            if (loaded->GetLoadStatus() == Coral::AssemblyLoadStatus::Success)
            {
                newEditor = loaded;
                NOX_CORE_INFO("Scripts: loaded editor assembly '{}'", editorAssembly.generic_string());
            }
            else
            {
                NOX_CORE_WARN("Scripts: failed to load optional editor assembly '{}' (runtime scripts still loaded)", editorAssembly.generic_string());
            }
        }

        std::unordered_map<std::string, const Coral::Type*> newTypes;
        std::unordered_map<std::string, std::vector<ScriptFieldInfo>> newExposedFields;
        std::unordered_map<std::string, std::vector<ScriptEventInfo>> newExposedEvents;
        std::unordered_map<std::string, std::vector<std::string>> newCallableMethods;

        auto& entityBehaviour = newCore->GetLocalType("Nox.EntityBehaviour");
        for (auto& type : newGame->GetLocalTypes())
        {
            if (type.IsSubclassOf(entityBehaviour))
                newTypes.emplace(std::string(type.GetFullName()), &type);
        }

        for (const auto& [className, type] : newTypes)
        {
            Coral::ManagedObject defaults = type->CreateInstance();
            auto& exposed = newExposedFields[className];

            auto reflectMember = [&](const std::string& name, Coral::Type& memberType,
                                     std::vector<Coral::Attribute> attributes, bool isProperty, bool forceReadOnly)
            {
                bool isExposed = false;
                bool disallowSelf = false;
                std::string unit;
                std::string tooltip;
                float minimum = 0.0f, maximum = 0.0f;
                bool readOnly = forceReadOnly;
                for (Coral::Attribute& attribute : attributes)
                {
                    const std::string attributeName(attribute.GetType().GetFullName());
                    if (attributeName == "Nox.ExposeAttribute")
                    {
                        isExposed = true;
                        unit = attribute.GetFieldValue<std::string>("Unit");
                        tooltip = attribute.GetFieldValue<std::string>("Tooltip");
                        minimum = attribute.GetFieldValue<float>("Min");
                        maximum = attribute.GetFieldValue<float>("Max");
                        readOnly = readOnly || attribute.GetFieldValue<bool>("ReadOnly");
                    }
                    else if (attributeName == "Nox.DisallowSelfAttribute")
                        disallowSelf = true;
                }
                if (!isExposed) return;

                const std::string memberTypeName(memberType.GetFullName());
                const size_t fieldCountBefore = exposed.size();
                if (memberTypeName == "System.Boolean")
                    exposed.push_back({name, ScriptFieldType::Bool, GetMemberBool(defaults, name, isProperty)});
                else if (memberTypeName == "System.Int32")
                    exposed.push_back({name, ScriptFieldType::Int, isProperty ? defaults.GetPropertyValue<int32_t>(name) : defaults.GetFieldValue<int32_t>(name)});
                else if (memberTypeName == "System.UInt32")
                    exposed.push_back({name, ScriptFieldType::UInt, isProperty ? defaults.GetPropertyValue<uint32_t>(name) : defaults.GetFieldValue<uint32_t>(name)});
                else if (memberTypeName == "System.Int64")
                    exposed.push_back({name, ScriptFieldType::Long, isProperty ? defaults.GetPropertyValue<int64_t>(name) : defaults.GetFieldValue<int64_t>(name)});
                else if (memberTypeName == "System.UInt64")
                    exposed.push_back({name, ScriptFieldType::ULong, isProperty ? defaults.GetPropertyValue<uint64_t>(name) : defaults.GetFieldValue<uint64_t>(name)});
                else if (memberTypeName == "System.Single")
                    exposed.push_back({name, ScriptFieldType::Float, isProperty ? defaults.GetPropertyValue<float>(name) : defaults.GetFieldValue<float>(name)});
                else if (memberTypeName == "System.Double")
                    exposed.push_back({name, ScriptFieldType::Double, isProperty ? defaults.GetPropertyValue<double>(name) : defaults.GetFieldValue<double>(name)});
                else if (memberTypeName == "System.String")
                    exposed.push_back({name, ScriptFieldType::String, GetMemberString(defaults, name, isProperty)});
                else if (memberTypeName == "Nox.Vector3")
                {
                    const ManagedVector3 value = isProperty ? defaults.GetPropertyValue<ManagedVector3>(name) : defaults.GetFieldValue<ManagedVector3>(name);
                    exposed.push_back({name, ScriptFieldType::Vector3, glm::vec3(value.X, value.Y, value.Z)});
                }
                else if (memberTypeName == "Nox.Entity")
                    exposed.push_back({name, ScriptFieldType::Entity, UUID(0)});
                else
                {
                    Coral::Type& baseType = memberType.GetBaseType();
                    if (baseType && std::string(baseType.GetFullName()) == "System.Enum")
                    {
                        uint8_t enumByteSize = 4;
                        std::vector<std::pair<std::string, int64_t>> options;
                        if (api)
                        {
                            Coral::String arg = Coral::String::New(memberTypeName);
                            Coral::String encoded = api.InvokeStaticMethod<Coral::String>("GetEnumMembers", arg);
                            Coral::String::Free(arg);
                            if (encoded.Data())
                                options = ParseEnumMembers(std::string(encoded), enumByteSize);
                            Coral::String::Free(encoded);
                        }
                        const int64_t defaultVal = GetMemberEnum(defaults, name, isProperty, enumByteSize);
                        ScriptFieldInfo info{name, ScriptFieldType::Enum, defaultVal};
                        info.EnumOptions = std::move(options);
                        info.EnumByteSize = enumByteSize;
                        exposed.push_back(std::move(info));
                    }
                    else
                    {
                        NOX_CORE_WARN("Unsupported [Expose] {} '{}.{}' of type '{}'",
                                      isProperty ? "property" : "field", className, name, memberTypeName);
                    }
                }

                if (exposed.size() != fieldCountBefore)
                {
                    exposed.back().DisallowSelf = disallowSelf;
                    exposed.back().Unit = unit;
                    exposed.back().Tooltip = tooltip;
                    exposed.back().Min = minimum;
                    exposed.back().Max = maximum;
                    exposed.back().ReadOnly = readOnly;
                    exposed.back().IsProperty = isProperty;
                }
            };

            for (Coral::FieldInfo field : type->GetFields())
            {
                if (field.IsStatic()) continue;
                reflectMember(std::string(field.GetName()), field.GetType(), field.GetAttributes(), false, false);
            }

            for (Coral::PropertyInfo prop : type->GetProperties())
            {
                if (prop.IsStatic() || !prop.HasGetter()) continue;
                const bool noPublicSetter = !prop.HasSetter() || prop.GetSetterAccessibility() != Coral::TypeAccessibility::Public;
                reflectMember(std::string(prop.GetName()), prop.GetType(), prop.GetAttributes(), true, noPublicSetter);
            }

            // Phase 5: Reflect [Expose] C# events (System.Action) and public parameterless void methods for Inspector wiring.
            auto& exposedEvents = newExposedEvents[className];
            for (Coral::EventInfo ev : type->GetEvents())
            {
                if (ev.IsStatic()) continue;
                bool isExposed = false;
                std::string tooltip;
                for (Coral::Attribute& attribute : ev.GetAttributes())
                {
                    if (std::string(attribute.GetType().GetFullName()) == "Nox.ExposeAttribute")
                    {
                        isExposed = true;
                        tooltip = attribute.GetFieldValue<std::string>("Tooltip");
                    }
                }
                if (!isExposed) continue;
                const std::string handlerType(ev.GetEventHandlerType().GetFullName());
                if (handlerType != "System.Action")
                {
                    NOX_CORE_WARN("Unsupported [Expose] event '{}.{}' of handler type '{}' (only System.Action is supported in Inspector)",
                                  className, std::string(ev.GetName()), handlerType);
                    continue;
                }
                exposedEvents.push_back({ std::string(ev.GetName()), handlerType, tooltip });
            }

            auto& callableMethods = newCallableMethods[className];
            constexpr int32_t kBindingFlagsDeclaredOnly = 2;
            for (Coral::MethodInfo method : type->GetMethods(kBindingFlagsDeclaredOnly))
            {
                if (method.GetAccessibility() != Coral::TypeAccessibility::Public) continue;
                if (!method.GetParameterTypes().empty()) continue;
                if (std::string(method.GetReturnType().GetFullName()) != "System.Void") continue;
                const std::string mname(method.GetName());
                if (mname.rfind("get_", 0) == 0 || mname.rfind("set_", 0) == 0 ||
                    mname.rfind("add_", 0) == 0 || mname.rfind("remove_", 0) == 0 ||
                    mname == "OnCreate" || mname == "OnUpdate" || mname == "OnDestroy" ||
                    mname == "OnFixedUpdate" || mname == "OnLateUpdate" || mname == "OnAfterReload")
                    continue;
                callableMethods.push_back(mname);
            }

            defaults.Destroy();
        }

        // Commit the new module and unload the previous context afterwards.
        StopSimulationSystems();
        for (auto& [_, instance] : m_Instances)
            if (instance->Object.IsValid()) instance->Object.Destroy();
        m_Instances.clear();
        m_CallbackMasks.clear();
        m_ReplicatedFieldCounts.clear();

        auto oldLoadContext = std::move(m_LoadContext);
        m_LoadContext = std::move(newLoadContext);
        m_CoreAssembly = newCore;
        m_GameAssembly = newGame;
        m_EditorAssembly = newEditor;
        m_SimulationSystemCount = newSimSystemCount;
        m_CorePath = coreAssembly;
        m_GamePath = gameAssembly;
        m_EditorPath = newEditor ? editorAssembly : std::filesystem::path();
        m_Types = std::move(newTypes);
        m_ExposedFields = std::move(newExposedFields);
        m_ExposedEvents = std::move(newExposedEvents);
        m_CallableMethods = std::move(newCallableMethods);
        // Handles of the module before (kept anywhere) no longer reach the new instances.
        ++m_Generation;

        if (oldLoadContext)
            m_Host.UnloadAssemblyLoadContext(*oldLoadContext);
        RegisterScriptConsoleCommands();

        NOX_CORE_INFO("Loaded {} C# script types ({} simulation systems)", m_Types.size(), m_SimulationSystemCount);
        return true;
    }

    bool DotNetBackend::WaitForDebugger(uint32_t timeoutMilliseconds)
    {
        if (!m_CoreAssembly)
            return false;
        const Coral::Type& api = static_cast<const Coral::ManagedAssembly*>(m_CoreAssembly)->GetLocalType("Nox.ScriptApi");
        if (!api)
            return false;
        NOX_CORE_INFO("Scripts: waiting up to {} s for a .NET debugger to attach to this process", timeoutMilliseconds / 1000);
        return api.InvokeStaticMethod<int32_t>("WaitForDebugger", static_cast<int32_t>(timeoutMilliseconds)) != 0;
    }

    bool DotNetBackend::WaitForJobs(uint32_t timeoutMilliseconds)
    {
        if (!m_CoreAssembly)
            return true;
        // Const: the non-const overload of InvokeStaticMethod returns nothing.
        const Coral::Type& jobs = m_CoreAssembly->GetLocalType("Nox.Jobs");
        if (!jobs)
            return true;
        const int32_t stillRunning = jobs.InvokeStaticMethod<int32_t>("WaitForAll", static_cast<int32_t>(timeoutMilliseconds));
        if (stillRunning > 0)
            NOX_CORE_WARN("{} script job(s) still running after {} ms", stillRunning, timeoutMilliseconds);
        return stillRunning <= 0;
    }

    void DotNetBackend::UnloadModule()
    {
        s_ManagedUICallback = nullptr;
        s_ManagedVoxelEdit = nullptr;
        WaitForJobs(2000);
        ClearModule();
    }

    void DotNetBackend::ClearModule()
    {
        StopSimulationSystems();
        m_ScriptCommands.clear();
        for (auto& [_, instance] : m_Instances)
            if (instance->Object.IsValid()) instance->Object.Destroy();
        m_Instances.clear();
        m_Types.clear();
        m_ExposedFields.clear();
        m_ExposedEvents.clear();
        m_CallableMethods.clear();
        m_CallbackMasks.clear();
        m_ReplicatedFieldCounts.clear();
        // Handles of the module going stop working (a new one is a new generation, also when the old one is loaded back).
        ++m_Generation;
        m_CoreAssembly = nullptr;
        m_GameAssembly = nullptr;
        m_EditorAssembly = nullptr;
        m_SimulationSystemCount = 0;
        m_EditorPath.clear();
        if (m_LoadContext)
        {
            m_Host.UnloadAssemblyLoadContext(*m_LoadContext);
            m_LoadContext.reset();
        }
    }

    void DotNetBackend::StartSimulationSystems()
    {
        if (!m_CoreAssembly || m_SimulationSystemCount == 0)
            return;
        if (Coral::Type& simHost = m_CoreAssembly->GetLocalType("Nox.SimulationSystemHost"); simHost)
            simHost.InvokeStaticMethod("StartAll");
    }

    void DotNetBackend::StepScriptClock(ScriptClockStep step, float scaledDelta, float unscaledDelta)
    {
        if (!m_CoreAssembly)
            return;
        if (Coral::Type& clock = m_CoreAssembly->GetLocalType("Nox.ScriptClock"); clock)
        {
            switch (step)
            {
            case ScriptClockStep::Tick: clock.InvokeStaticMethod("Tick", scaledDelta, unscaledDelta); break;
            case ScriptClockStep::ShowNew: clock.InvokeStaticMethod("ShowNew"); break;
            case ScriptClockStep::Clear: clock.InvokeStaticMethod("Clear"); break;
            }
        }
    }

    void DotNetBackend::TickSimulationSystems(SimPhase phase, const SimTickContext& ctx)
    {
        if (!m_CoreAssembly || m_SimulationSystemCount == 0)
            return;
        if (Coral::Type& simHost = m_CoreAssembly->GetLocalType("Nox.SimulationSystemHost"); simHost)
        {
            simHost.InvokeStaticMethod("TickPhase",
                                       static_cast<int32_t>(phase),
                                       ctx.TickIndex,
                                       ctx.FixedDelta,
                                       ctx.ElapsedTime,
                                       ctx.TimeScale,
                                       ctx.InterpolationAlpha);
        }
    }

    void DotNetBackend::StopSimulationSystems()
    {
        if (!m_CoreAssembly || m_SimulationSystemCount == 0)
            return;
        if (Coral::Type& simHost = m_CoreAssembly->GetLocalType("Nox.SimulationSystemHost"); simHost)
            simHost.InvokeStaticMethod("StopAll");
    }

    void DotNetBackend::RegisterInternalCalls(Coral::ManagedAssembly& assembly)
    {
        assembly.AddInternalCall("Nox.InternalCalls", "Log_Info", reinterpret_cast<void*>(&LogInfo));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_IsKeyDown", reinterpret_cast<void*>(&IsKeyDown));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_IsMouseButtonDown", reinterpret_cast<void*>(&IsMouseButtonDown));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_GetMouseDelta", reinterpret_cast<void*>(&InputGetMouseDelta));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_GetScrollDelta", reinterpret_cast<void*>(&InputGetScrollDelta));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_SetCursorLocked", reinterpret_cast<void*>(&InputSetCursorLocked));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_IsCursorLocked", reinterpret_cast<void*>(&InputIsCursorLocked));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_GetMousePosition", reinterpret_cast<void*>(&InputGetMousePosition));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_IsMouseInView", reinterpret_cast<void*>(&InputIsMouseInView));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_GetKeyState", reinterpret_cast<void*>(&InputGetKeyState));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_GetKeyValue", reinterpret_cast<void*>(&InputGetKeyValue));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_GetAnyKeyPressed", reinterpret_cast<void*>(&InputGetAnyKeyPressed));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_IsGamepadConnected", reinterpret_cast<void*>(&InputIsGamepadConnected));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_GetKeyName", reinterpret_cast<void*>(&InputGetKeyName));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_KeyFromName", reinterpret_cast<void*>(&InputKeyFromName));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_FindAction", reinterpret_cast<void*>(&InputFindAction));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_GetActionState", reinterpret_cast<void*>(&InputGetActionState));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_AddMappingContext", reinterpret_cast<void*>(&InputAddMappingContext));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_RemoveMappingContext", reinterpret_cast<void*>(&InputRemoveMappingContext));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_HasMappingContext", reinterpret_cast<void*>(&InputHasMappingContext));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_Rebind", reinterpret_cast<void*>(&InputRebind));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_ResetBinding", reinterpret_cast<void*>(&InputResetBinding));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_ResetAllBindings", reinterpret_cast<void*>(&InputResetAllBindings));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_GetBoundKey", reinterpret_cast<void*>(&InputGetBoundKey));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_FindBindingConflict", reinterpret_cast<void*>(&InputFindBindingConflict));
        assembly.AddInternalCall("Nox.InternalCalls", "Input_GetMappableKeys", reinterpret_cast<void*>(&InputGetMappableKeys));
        assembly.AddInternalCall("Nox.InternalCalls", "Game_GetInfo", reinterpret_cast<void*>(&GameGetInfo));
        assembly.AddInternalCall("Nox.InternalCalls", "Settings_Get", reinterpret_cast<void*>(&SettingsGet));
        assembly.AddInternalCall("Nox.InternalCalls", "Settings_Set", reinterpret_cast<void*>(&SettingsSet));
        assembly.AddInternalCall("Nox.InternalCalls", "Settings_GetQuality", reinterpret_cast<void*>(&SettingsGetQuality));
        assembly.AddInternalCall("Nox.InternalCalls", "Settings_SetQuality", reinterpret_cast<void*>(&SettingsSetQuality));
        assembly.AddInternalCall("Nox.InternalCalls", "Settings_GetValue", reinterpret_cast<void*>(&SettingsGetValue));
        assembly.AddInternalCall("Nox.InternalCalls", "Settings_SetValue", reinterpret_cast<void*>(&SettingsSetValue));
        assembly.AddInternalCall("Nox.InternalCalls", "Settings_DeleteValue", reinterpret_cast<void*>(&SettingsDeleteValue));
        assembly.AddInternalCall("Nox.InternalCalls", "Settings_GetKeys", reinterpret_cast<void*>(&SettingsGetKeys));
        assembly.AddInternalCall("Nox.InternalCalls", "Settings_Apply", reinterpret_cast<void*>(&SettingsApply));
        assembly.AddInternalCall("Nox.InternalCalls", "Settings_Save", reinterpret_cast<void*>(&SettingsSave));
        assembly.AddInternalCall("Nox.InternalCalls", "Settings_Reload", reinterpret_cast<void*>(&SettingsReload));
        assembly.AddInternalCall("Nox.InternalCalls", "Settings_Reset", reinterpret_cast<void*>(&SettingsReset));
        assembly.AddInternalCall("Nox.InternalCalls", "Settings_GetQualityLevels", reinterpret_cast<void*>(&SettingsGetQualityLevels));
        assembly.AddInternalCall("Nox.InternalCalls", "Display_GetResolutions", reinterpret_cast<void*>(&DisplayGetResolutions));
        assembly.AddInternalCall("Nox.InternalCalls", "Camera_GetViewSize", reinterpret_cast<void*>(&CameraGetViewSize));
        assembly.AddInternalCall("Nox.InternalCalls", "Camera_ScreenPointToRay", reinterpret_cast<void*>(&CameraScreenPointToRay));
        assembly.AddInternalCall("Nox.InternalCalls", "Scene_Instantiate", reinterpret_cast<void*>(&SceneInstantiate));
        assembly.AddInternalCall("Nox.InternalCalls", "Scene_Destroy", reinterpret_cast<void*>(&SceneDestroy));
        assembly.AddInternalCall("Nox.InternalCalls", "Scene_CreateEntity", reinterpret_cast<void*>(&SceneCreateEntity));
        assembly.AddInternalCall("Nox.InternalCalls", "Scene_LoadLevel", reinterpret_cast<void*>(&SceneLoadLevel));
        assembly.AddInternalCall("Nox.InternalCalls", "Scene_UnloadLevel", reinterpret_cast<void*>(&SceneUnloadLevel));
        assembly.AddInternalCall("Nox.InternalCalls", "Scene_GetLevelState", reinterpret_cast<void*>(&SceneGetLevelState));
        assembly.AddInternalCall("Nox.InternalCalls", "Scene_IsWorldStreamingCompleted", reinterpret_cast<void*>(&SceneIsWorldStreamingCompleted));
        assembly.AddInternalCall("Nox.InternalCalls", "Scene_GetWorldStreamingStats", reinterpret_cast<void*>(&SceneGetWorldStreamingStats));
        assembly.AddInternalCall("Nox.InternalCalls", "Diagnostics_GetMemoryStats", reinterpret_cast<void*>(&DiagnosticsGetMemoryStats));
        assembly.AddInternalCall("Nox.InternalCalls", "Mesh_Create", reinterpret_cast<void*>(&MeshCreate));
        assembly.AddInternalCall("Nox.InternalCalls", "Mesh_Destroy", reinterpret_cast<void*>(&MeshDestroy));
        assembly.AddInternalCall("Nox.InternalCalls", "Mesh_SetData", reinterpret_cast<void*>(&MeshSetData));
        assembly.AddInternalCall("Nox.InternalCalls", "Mesh_Clear", reinterpret_cast<void*>(&MeshClear));
        assembly.AddInternalCall("Nox.InternalCalls", "InstanceBatch_Create", reinterpret_cast<void*>(&InstanceBatchCreate));
        assembly.AddInternalCall("Nox.InternalCalls", "InstanceBatch_CreateFromPrefab", reinterpret_cast<void*>(&InstanceBatchCreateFromPrefab));
        assembly.AddInternalCall("Nox.InternalCalls", "InstanceBatch_Destroy", reinterpret_cast<void*>(&InstanceBatchDestroy));
        assembly.AddInternalCall("Nox.InternalCalls", "InstanceBatch_SetTransforms", reinterpret_cast<void*>(&InstanceBatchSetTransforms));
        assembly.AddInternalCall("Nox.InternalCalls", "InstanceBatch_GetCount", reinterpret_cast<void*>(&InstanceBatchGetCount));
        assembly.AddInternalCall("Nox.InternalCalls", "Mesh_SetColor", reinterpret_cast<void*>(&MeshSetColor));
        assembly.AddInternalCall("Nox.InternalCalls", "Mesh_SetMaterial", reinterpret_cast<void*>(&MeshSetMaterial));
        assembly.AddInternalCall("Nox.InternalCalls", "Entity_SetMesh", reinterpret_cast<void*>(&EntitySetMesh));
        assembly.AddInternalCall("Nox.InternalCalls", "Entity_SetMeshCollider", reinterpret_cast<void*>(&EntitySetMeshCollider));
        assembly.AddInternalCall("Nox.InternalCalls", "Physics_Raycast", reinterpret_cast<void*>(&PhysicsRaycast));
        assembly.AddInternalCall("Nox.InternalCalls", "Voxel_GetVoxelSize", reinterpret_cast<void*>(&VoxelGetVoxelSize));
        assembly.AddInternalCall("Nox.InternalCalls", "Voxel_Apply", reinterpret_cast<void*>(&VoxelApply));
        assembly.AddInternalCall("Nox.InternalCalls", "Voxel_LastRemoved", reinterpret_cast<void*>(&VoxelLastRemoved));
        assembly.AddInternalCall("Nox.InternalCalls", "Voxel_Raycast", reinterpret_cast<void*>(&VoxelRaycast));
        assembly.AddInternalCall("Nox.InternalCalls", "Voxel_GetMaterialAt", reinterpret_cast<void*>(&VoxelGetMaterialAt));
        assembly.AddInternalCall("Nox.InternalCalls", "Voxel_GetMaterialName", reinterpret_cast<void*>(&VoxelGetMaterialName));
        s_ManagedVoxelEdit = nullptr; // (a new assembly registers its own)
        assembly.AddInternalCall("Nox.InternalCalls", "Voxel_SetEditDispatcher", reinterpret_cast<void*>(&VoxelSetEditDispatcher));
        InstallVoxelEditHooks();
        assembly.AddInternalCall("Nox.InternalCalls", "RigidBody_SetLinearVelocity", reinterpret_cast<void*>(&RigidBodySetLinearVelocity));
        assembly.AddInternalCall("Nox.InternalCalls", "RigidBody_AddForce", reinterpret_cast<void*>(&RigidBodyAddForce));
        assembly.AddInternalCall("Nox.InternalCalls", "RigidBody_AddImpulse", reinterpret_cast<void*>(&RigidBodyAddImpulse));
        assembly.AddInternalCall("Nox.InternalCalls", "RigidBody_GetLinearVelocity", reinterpret_cast<void*>(&RigidBodyGetLinearVelocity));
        assembly.AddInternalCall("Nox.InternalCalls", "Entity_FindByName", reinterpret_cast<void*>(&FindEntityByName));
        assembly.AddInternalCall("Nox.InternalCalls", "Entity_FindChild", reinterpret_cast<void*>(&FindChild));
        assembly.AddInternalCall("Nox.InternalCalls", "Entity_HasComponent", reinterpret_cast<void*>(&HasComponent));
        assembly.AddInternalCall("Nox.InternalCalls", "Entity_GetActive", reinterpret_cast<void*>(&EntityGetActive));
        assembly.AddInternalCall("Nox.InternalCalls", "Entity_GetActiveInHierarchy", reinterpret_cast<void*>(&EntityGetActiveInHierarchy));
        assembly.AddInternalCall("Nox.InternalCalls", "Entity_SetActive", reinterpret_cast<void*>(&EntitySetActive));
        assembly.AddInternalCall("Nox.InternalCalls", "Animator_SetFloat", reinterpret_cast<void*>(&AnimatorSetFloat));
        assembly.AddInternalCall("Nox.InternalCalls", "Animator_GetFloat", reinterpret_cast<void*>(&AnimatorGetFloat));
        assembly.AddInternalCall("Nox.InternalCalls", "Animator_SetBool", reinterpret_cast<void*>(&AnimatorSetBool));
        assembly.AddInternalCall("Nox.InternalCalls", "Animator_SetIKTarget", reinterpret_cast<void*>(&AnimatorSetIKTarget));
        assembly.AddInternalCall("Nox.InternalCalls", "Animator_ClearIKTarget", reinterpret_cast<void*>(&AnimatorClearIKTarget));
        assembly.AddInternalCall("Nox.InternalCalls", "Animator_GetBool", reinterpret_cast<void*>(&AnimatorGetBool));
        assembly.AddInternalCall("Nox.InternalCalls", "Animator_PlayMontage", reinterpret_cast<void*>(&AnimatorPlayMontage));
        assembly.AddInternalCall("Nox.InternalCalls", "Animator_StopMontage", reinterpret_cast<void*>(&AnimatorStopMontage));
        assembly.AddInternalCall("Nox.InternalCalls", "Animator_IsMontagePlaying", reinterpret_cast<void*>(&AnimatorIsMontagePlaying));
        assembly.AddInternalCall("Nox.InternalCalls", "Timeline_Play", reinterpret_cast<void*>(&TimelinePlay));
        assembly.AddInternalCall("Nox.InternalCalls", "Timeline_Stop", reinterpret_cast<void*>(&TimelineStop));
        assembly.AddInternalCall("Nox.InternalCalls", "Timeline_IsPlaying", reinterpret_cast<void*>(&TimelineIsPlaying));
        assembly.AddInternalCall("Nox.InternalCalls", "Timeline_GetTime", reinterpret_cast<void*>(&TimelineGetTime));
        assembly.AddInternalCall("Nox.InternalCalls", "Timeline_SetTime", reinterpret_cast<void*>(&TimelineSetTime));
        assembly.AddInternalCall("Nox.InternalCalls", "Timeline_SetSpeed", reinterpret_cast<void*>(&TimelineSetSpeed));
        assembly.AddInternalCall("Nox.InternalCalls", "Audio_PlayOneShot", reinterpret_cast<void*>(&AudioPlayOneShot));
        assembly.AddInternalCall("Nox.InternalCalls", "Audio_SetBusVolume", reinterpret_cast<void*>(&AudioSetBusVolume));
        assembly.AddInternalCall("Nox.InternalCalls", "Audio_GetBusVolume", reinterpret_cast<void*>(&AudioGetBusVolume));
        assembly.AddInternalCall("Nox.InternalCalls", "Audio_SetSnapshot", reinterpret_cast<void*>(&AudioSetSnapshot));
        assembly.AddInternalCall("Nox.InternalCalls", "Audio_SetHeadphones", reinterpret_cast<void*>(&AudioSetHeadphones));
        assembly.AddInternalCall("Nox.InternalCalls", "Audio_GetHeadphones", reinterpret_cast<void*>(&AudioGetHeadphones));
        assembly.AddInternalCall("Nox.InternalCalls", "AudioSource_Play", reinterpret_cast<void*>(&AudioSourcePlay));
        assembly.AddInternalCall("Nox.InternalCalls", "AudioSource_Stop", reinterpret_cast<void*>(&AudioSourceStop));
        assembly.AddInternalCall("Nox.InternalCalls", "AudioSource_IsPlaying", reinterpret_cast<void*>(&AudioSourceIsPlaying));
        assembly.AddInternalCall("Nox.InternalCalls", "AudioSource_GetFloat", reinterpret_cast<void*>(&AudioSourceGetFloat));
        assembly.AddInternalCall("Nox.InternalCalls", "AudioSource_SetFloat", reinterpret_cast<void*>(&AudioSourceSetFloat));
        assembly.AddInternalCall("Nox.InternalCalls", "AudioSource_SetSound", reinterpret_cast<void*>(&AudioSourceSetSound));
        assembly.AddInternalCall("Nox.InternalCalls", "AudioSource_SetParameter", reinterpret_cast<void*>(&AudioSourceSetParameter));
        assembly.AddInternalCall("Nox.InternalCalls", "AudioSource_FireParameter", reinterpret_cast<void*>(&AudioSourceFireParameter));
        assembly.AddInternalCall("Nox.InternalCalls", "Particles_Play", reinterpret_cast<void*>(&ParticlesPlay));
        assembly.AddInternalCall("Nox.InternalCalls", "Particles_Stop", reinterpret_cast<void*>(&ParticlesStop));
        assembly.AddInternalCall("Nox.InternalCalls", "Particles_Emit", reinterpret_cast<void*>(&ParticlesEmit));
        assembly.AddInternalCall("Nox.InternalCalls", "Particles_IsEmitting", reinterpret_cast<void*>(&ParticlesIsEmitting));
        assembly.AddInternalCall("Nox.InternalCalls", "Vfx_Play", reinterpret_cast<void*>(&VfxPlay));
        assembly.AddInternalCall("Nox.InternalCalls", "Vfx_Stop", reinterpret_cast<void*>(&VfxStop));
        assembly.AddInternalCall("Nox.InternalCalls", "Vfx_IsPlaying", reinterpret_cast<void*>(&VfxIsPlaying));
        assembly.AddInternalCall("Nox.InternalCalls", "Vfx_GetScale", reinterpret_cast<void*>(&VfxGetScale));
        assembly.AddInternalCall("Nox.InternalCalls", "Vfx_SetScale", reinterpret_cast<void*>(&VfxSetScale));
        assembly.AddInternalCall("Nox.InternalCalls", "Vfx_SetColorTint", reinterpret_cast<void*>(&VfxSetColorTint));
        assembly.AddInternalCall("Nox.InternalCalls", "Vfx_SetFloat", reinterpret_cast<void*>(&VfxSetFloat));
        assembly.AddInternalCall("Nox.InternalCalls", "Vfx_SetVec3", reinterpret_cast<void*>(&VfxSetVec3));
        assembly.AddInternalCall("Nox.InternalCalls", "Vfx_SetColor", reinterpret_cast<void*>(&VfxSetColor));
        assembly.AddInternalCall("Nox.InternalCalls", "Vfx_Spawn", reinterpret_cast<void*>(&VfxSpawn));
        assembly.AddInternalCall("Nox.InternalCalls", "Mesh_SetMorphWeight", reinterpret_cast<void*>(&MeshSetMorphWeight));
        assembly.AddInternalCall("Nox.InternalCalls", "Mesh_GetMorphWeight", reinterpret_cast<void*>(&MeshGetMorphWeight));
        assembly.AddInternalCall("Nox.InternalCalls", "Mesh_ClearMorphWeight", reinterpret_cast<void*>(&MeshClearMorphWeight));
        assembly.AddInternalCall("Nox.InternalCalls", "Mesh_SetGraphParameter", reinterpret_cast<void*>(&MeshSetGraphParameter));
        assembly.AddInternalCall("Nox.InternalCalls", "Mesh_SetGraphTexture", reinterpret_cast<void*>(&MeshSetGraphTexture));
        assembly.AddInternalCall("Nox.InternalCalls", "Mesh_GetGraphParameter", reinterpret_cast<void*>(&MeshGetGraphParameter));
        assembly.AddInternalCall("Nox.InternalCalls", "Mesh_ClearGraphParameter", reinterpret_cast<void*>(&MeshClearGraphParameter));
        assembly.AddInternalCall("Nox.InternalCalls", "Entity_GetMetadata", reinterpret_cast<void*>(&EntityGetMetadata));
        assembly.AddInternalCall("Nox.InternalCalls", "Entity_SetMetadata", reinterpret_cast<void*>(&EntitySetMetadata));
        assembly.AddInternalCall("Nox.InternalCalls", "Entity_RemoveMetadata", reinterpret_cast<void*>(&EntityRemoveMetadata));
        assembly.AddInternalCall("Nox.InternalCalls", "Entity_SetMaterialVariant", reinterpret_cast<void*>(&EntitySetMaterialVariant));
        assembly.AddInternalCall("Nox.InternalCalls", "Entity_SetMaterialVariantIndex", reinterpret_cast<void*>(&EntitySetMaterialVariantIndex));
        assembly.AddInternalCall("Nox.InternalCalls", "Entity_GetMaterialVariantCount", reinterpret_cast<void*>(&EntityGetMaterialVariantCount));
        assembly.AddInternalCall("Nox.InternalCalls", "Entity_GetMaterialVariantIndex", reinterpret_cast<void*>(&EntityGetMaterialVariantIndex));
        assembly.AddInternalCall("Nox.InternalCalls", "Particles_GetCount", reinterpret_cast<void*>(&ParticlesGetCount));
        assembly.AddInternalCall("Nox.InternalCalls", "Character_SetMoveVelocity", reinterpret_cast<void*>(&CharacterSetMoveVelocity));
        assembly.AddInternalCall("Nox.InternalCalls", "Character_Jump", reinterpret_cast<void*>(&CharacterJump));
        assembly.AddInternalCall("Nox.InternalCalls", "Character_IsGrounded", reinterpret_cast<void*>(&CharacterIsGrounded));
        assembly.AddInternalCall("Nox.InternalCalls", "Character_GetVelocity", reinterpret_cast<void*>(&CharacterGetVelocity));
        assembly.AddInternalCall("Nox.InternalCalls", "Transform_GetLocal", reinterpret_cast<void*>(&GetLocalTransform));
        assembly.AddInternalCall("Nox.InternalCalls", "Transform_SetLocal", reinterpret_cast<void*>(&SetLocalTransform));
        assembly.AddInternalCall("Nox.InternalCalls", "Transform_GetWorld", reinterpret_cast<void*>(&GetWorldTransform));
        assembly.AddInternalCall("Nox.InternalCalls", "Transform_SetWorld", reinterpret_cast<void*>(&SetWorldTransform));
        assembly.AddInternalCall("Nox.InternalCalls", "WorldUnits_PerMeter", reinterpret_cast<void*>(&WorldUnitsPerMeter));
        assembly.AddInternalCall("Nox.InternalCalls", "Network_GetMode", reinterpret_cast<void*>(&NetworkGetMode));
        assembly.AddInternalCall("Nox.InternalCalls", "Network_GetLocalClientId", reinterpret_cast<void*>(&NetworkGetLocalClientId));
        assembly.AddInternalCall("Nox.InternalCalls", "Network_IsDedicatedServer", reinterpret_cast<void*>(&NetworkIsDedicatedServer));
        assembly.AddInternalCall("Nox.InternalCalls", "Network_GetOwner", reinterpret_cast<void*>(&NetworkGetOwner));
        assembly.AddInternalCall("Nox.InternalCalls", "Network_SetOwner", reinterpret_cast<void*>(&NetworkSetOwner));
        assembly.AddInternalCall("Nox.InternalCalls", "Network_Spawn", reinterpret_cast<void*>(&NetworkSpawn));
        assembly.AddInternalCall("Nox.InternalCalls", "Network_SendRpc", reinterpret_cast<void*>(&NetworkSendRpc));
        assembly.AddInternalCall("Nox.InternalCalls", "Network_GetViewTick", reinterpret_cast<void*>(&NetworkGetViewTick));
        assembly.AddInternalCall("Nox.InternalCalls", "Network_RaycastLagCompensated", reinterpret_cast<void*>(&NetworkRaycastLagCompensated));
        assembly.AddInternalCall("Nox.InternalCalls", "Network_GetDormancy", reinterpret_cast<void*>(&NetworkGetDormancy));
        assembly.AddInternalCall("Nox.InternalCalls", "Network_SetDormancy", reinterpret_cast<void*>(&NetworkSetDormancy));
        assembly.AddInternalCall("Nox.InternalCalls", "Network_FlushDormancy", reinterpret_cast<void*>(&NetworkFlushDormancy));
        s_ManagedUICallback = nullptr;
        assembly.AddInternalCall("Nox.InternalCalls", "UI_SetCallbackDispatcher", reinterpret_cast<void*>(&UISetCallbackDispatcher));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_GetVisible", reinterpret_cast<void*>(&UIGetVisible));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_SetVisible", reinterpret_cast<void*>(&UISetVisible));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_GetSortOrder", reinterpret_cast<void*>(&UIGetSortOrder));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_SetSortOrder", reinterpret_cast<void*>(&UISetSortOrder));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_GetInteractable", reinterpret_cast<void*>(&UIGetInteractable));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_SetInteractable", reinterpret_cast<void*>(&UISetInteractable));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_LoadDocument", reinterpret_cast<void*>(&UILoadDocument));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_UnloadDocument", reinterpret_cast<void*>(&UIUnloadDocument));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_SetBinding", reinterpret_cast<void*>(&UISetBinding));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_GetBinding", reinterpret_cast<void*>(&UIGetBinding));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_BindCommand", reinterpret_cast<void*>(&UIBindCommand));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_OnClick", reinterpret_cast<void*>(&UIOnClick));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_SetText", reinterpret_cast<void*>(&UISetText));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_SetElementVisible", reinterpret_cast<void*>(&UISetElementVisible));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_SetOpacity", reinterpret_cast<void*>(&UISetOpacity));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_SetProgress", reinterpret_cast<void*>(&UISetProgress));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_PlayStoryboard", reinterpret_cast<void*>(&UIPlayStoryboard));
        assembly.AddInternalCall("Nox.InternalCalls", "Spline_GetLength", reinterpret_cast<void*>(&SplineGetLength));
        assembly.AddInternalCall("Nox.InternalCalls", "Spline_GetKnotCount", reinterpret_cast<void*>(&SplineGetKnotCount));
        assembly.AddInternalCall("Nox.InternalCalls", "Spline_GetClosed", reinterpret_cast<void*>(&SplineGetClosed));
        assembly.AddInternalCall("Nox.InternalCalls", "Spline_SetClosed", reinterpret_cast<void*>(&SplineSetClosed));
        assembly.AddInternalCall("Nox.InternalCalls", "Spline_EvaluateFrame", reinterpret_cast<void*>(&SplineEvaluateFrame));
        assembly.AddInternalCall("Nox.InternalCalls", "Spline_EvaluateCurvature", reinterpret_cast<void*>(&SplineEvaluateCurvature));
        assembly.AddInternalCall("Nox.InternalCalls", "Spline_EvaluateSlope", reinterpret_cast<void*>(&SplineEvaluateSlope));
        assembly.AddInternalCall("Nox.InternalCalls", "Spline_FindClosestDistance", reinterpret_cast<void*>(&SplineFindClosestDistance));
        assembly.AddInternalCall("Nox.InternalCalls", "Spline_AddKnot", reinterpret_cast<void*>(&SplineAddKnot));
        assembly.AddInternalCall("Nox.InternalCalls", "Spline_SetKnotPosition", reinterpret_cast<void*>(&SplineSetKnotPosition));
        assembly.AddInternalCall("Nox.InternalCalls", "Spline_RemoveKnot", reinterpret_cast<void*>(&SplineRemoveKnot));
        assembly.AddInternalCall("Nox.InternalCalls", "Spline_Clear", reinterpret_cast<void*>(&SplineClear));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_GetNodeCount", reinterpret_cast<void*>(&SplineGraphGetNodeCount));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_GetEdgeCount", reinterpret_cast<void*>(&SplineGraphGetEdgeCount));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_Clear", reinterpret_cast<void*>(&SplineGraphClear));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_AddNode", reinterpret_cast<void*>(&SplineGraphAddNode));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_RemoveNode", reinterpret_cast<void*>(&SplineGraphRemoveNode));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_ConnectLine", reinterpret_cast<void*>(&SplineGraphConnectLine));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_ConnectSmooth", reinterpret_cast<void*>(&SplineGraphConnectSmooth));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_SplitEdge", reinterpret_cast<void*>(&SplineGraphSplitEdge));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_MergePassThroughNode", reinterpret_cast<void*>(&SplineGraphMergePassThroughNode));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_RemoveEdge", reinterpret_cast<void*>(&SplineGraphRemoveEdge));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_GetEdgeLength", reinterpret_cast<void*>(&SplineGraphGetEdgeLength));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_SetEdgeBlocked", reinterpret_cast<void*>(&SplineGraphSetEdgeBlocked));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_SetEdgeCost", reinterpret_cast<void*>(&SplineGraphSetEdgeCost));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_SetTransitionAllowed", reinterpret_cast<void*>(&SplineGraphSetTransitionAllowed));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_IsTransitionAllowed", reinterpret_cast<void*>(&SplineGraphIsTransitionAllowed));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_FindNearestNode", reinterpret_cast<void*>(&SplineGraphFindNearestNode));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_FindNearestPoint", reinterpret_cast<void*>(&SplineGraphFindNearestPoint));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_FindPath", reinterpret_cast<void*>(&SplineGraphFindPath));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_AdvanceCursor", reinterpret_cast<void*>(&SplineGraphAdvanceCursor));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_EvaluateCursorFrame", reinterpret_cast<void*>(&SplineGraphEvaluateCursorFrame));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_AddOccupancy", reinterpret_cast<void*>(&SplineGraphAddOccupancy));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_RemoveOccupancyOwner", reinterpret_cast<void*>(&SplineGraphRemoveOccupancyOwner));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_DistanceToNextOccupant", reinterpret_cast<void*>(&SplineGraphDistanceToNextOccupant));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_TryReserveNode", reinterpret_cast<void*>(&SplineGraphTryReserveNode));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineGraph_ReleaseNode", reinterpret_cast<void*>(&SplineGraphReleaseNode));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineFollower_GetSplineEntity", reinterpret_cast<void*>(&SplineFollowerGetSplineEntity));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineFollower_SetSplineEntity", reinterpret_cast<void*>(&SplineFollowerSetSplineEntity));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineFollower_GetDistance", reinterpret_cast<void*>(&SplineFollowerGetDistance));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineFollower_SetDistance", reinterpret_cast<void*>(&SplineFollowerSetDistance));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineFollower_GetSpeed", reinterpret_cast<void*>(&SplineFollowerGetSpeed));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineFollower_SetSpeed", reinterpret_cast<void*>(&SplineFollowerSetSpeed));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineFollower_GetPlaying", reinterpret_cast<void*>(&SplineFollowerGetPlaying));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineFollower_SetPlaying", reinterpret_cast<void*>(&SplineFollowerSetPlaying));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineFollower_GetMode", reinterpret_cast<void*>(&SplineFollowerGetMode));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineFollower_SetMode", reinterpret_cast<void*>(&SplineFollowerSetMode));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineMesh_GetProfile", reinterpret_cast<void*>(&SplineMeshGetProfile));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineMesh_SetProfile", reinterpret_cast<void*>(&SplineMeshSetProfile));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineMesh_GetWidth", reinterpret_cast<void*>(&SplineMeshGetWidth));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineMesh_SetWidth", reinterpret_cast<void*>(&SplineMeshSetWidth));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineMesh_GetHeight", reinterpret_cast<void*>(&SplineMeshGetHeight));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineMesh_SetHeight", reinterpret_cast<void*>(&SplineMeshSetHeight));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineMesh_GetGenerateCollision", reinterpret_cast<void*>(&SplineMeshGetGenerateCollision));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineMesh_SetGenerateCollision", reinterpret_cast<void*>(&SplineMeshSetGenerateCollision));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineMesh_Rebuild", reinterpret_cast<void*>(&SplineMeshRebuild));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineInstancer_GetSpacing", reinterpret_cast<void*>(&SplineInstancerGetSpacing));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineInstancer_SetSpacing", reinterpret_cast<void*>(&SplineInstancerSetSpacing));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineInstancer_GetCount", reinterpret_cast<void*>(&SplineInstancerGetCount));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineInstancer_SetCount", reinterpret_cast<void*>(&SplineInstancerSetCount));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineInstancer_GetActiveCount", reinterpret_cast<void*>(&SplineInstancerGetActiveCount));
        assembly.AddInternalCall("Nox.InternalCalls", "SplineInstancer_Rebuild", reinterpret_cast<void*>(&SplineInstancerRebuild));
        assembly.AddInternalCall("Nox.InternalCalls", "NavMesh_IsBaked", reinterpret_cast<void*>(&NavMeshIsBaked));
        assembly.AddInternalCall("Nox.InternalCalls", "NavMesh_GetTileCount", reinterpret_cast<void*>(&NavMeshGetTileCount));
        assembly.AddInternalCall("Nox.InternalCalls", "NavMesh_Bake", reinterpret_cast<void*>(&NavMeshBake));
        assembly.AddInternalCall("Nox.InternalCalls", "NavMesh_Clear", reinterpret_cast<void*>(&NavMeshClear));
        assembly.AddInternalCall("Nox.InternalCalls", "NavMesh_SamplePosition", reinterpret_cast<void*>(&NavMeshSamplePosition));
        assembly.AddInternalCall("Nox.InternalCalls", "NavMesh_FindPath", reinterpret_cast<void*>(&NavMeshFindPath));
        assembly.AddInternalCall("Nox.InternalCalls", "NavMesh_Raycast", reinterpret_cast<void*>(&NavMeshRaycast));
        assembly.AddInternalCall("Nox.InternalCalls", "NavMesh_AddBoxObstacle", reinterpret_cast<void*>(&NavMeshAddBoxObstacle));
        assembly.AddInternalCall("Nox.InternalCalls", "NavMesh_AddCylinderObstacle", reinterpret_cast<void*>(&NavMeshAddCylinderObstacle));
        assembly.AddInternalCall("Nox.InternalCalls", "NavMesh_RemoveObstacle", reinterpret_cast<void*>(&NavMeshRemoveObstacle));
        assembly.AddInternalCall("Nox.InternalCalls", "NavMesh_UpdateObstacles", reinterpret_cast<void*>(&NavMeshUpdateObstacles));
        assembly.AddInternalCall("Nox.InternalCalls", "NavAgent_GetSpeed", reinterpret_cast<void*>(&NavAgentGetSpeed));
        assembly.AddInternalCall("Nox.InternalCalls", "NavAgent_SetSpeed", reinterpret_cast<void*>(&NavAgentSetSpeed));
        assembly.AddInternalCall("Nox.InternalCalls", "NavAgent_GetStoppingDistance", reinterpret_cast<void*>(&NavAgentGetStoppingDistance));
        assembly.AddInternalCall("Nox.InternalCalls", "NavAgent_SetStoppingDistance", reinterpret_cast<void*>(&NavAgentSetStoppingDistance));
        assembly.AddInternalCall("Nox.InternalCalls", "NavAgent_GetEnabled", reinterpret_cast<void*>(&NavAgentGetEnabled));
        assembly.AddInternalCall("Nox.InternalCalls", "NavAgent_SetEnabled", reinterpret_cast<void*>(&NavAgentSetEnabled));
        assembly.AddInternalCall("Nox.InternalCalls", "NavAgent_GetDesiredVelocity", reinterpret_cast<void*>(&NavAgentGetDesiredVelocity));
        assembly.AddInternalCall("Nox.InternalCalls", "NavAgent_GetRemainingDistance", reinterpret_cast<void*>(&NavAgentGetRemainingDistance));
        assembly.AddInternalCall("Nox.InternalCalls", "NavAgent_GetArrived", reinterpret_cast<void*>(&NavAgentGetArrived));
        assembly.AddInternalCall("Nox.InternalCalls", "NavAgent_GetHasDestination", reinterpret_cast<void*>(&NavAgentGetHasDestination));
        assembly.AddInternalCall("Nox.InternalCalls", "NavAgent_SetDestination", reinterpret_cast<void*>(&NavAgentSetDestination));
        assembly.AddInternalCall("Nox.InternalCalls", "NavAgent_Stop", reinterpret_cast<void*>(&NavAgentStop));
        assembly.AddInternalCall("Nox.InternalCalls", "NavAgent_Warp", reinterpret_cast<void*>(&NavAgentWarp));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_StopStoryboard", reinterpret_cast<void*>(&UIStopStoryboard));
        assembly.AddInternalCall("Nox.InternalCalls", "UI_FindPrimaryScreen", reinterpret_cast<void*>(&UIFindPrimaryScreen));
        assembly.AddInternalCall("Nox.InternalCalls", "Sim_GetCurrentTick", reinterpret_cast<void*>(&SimGetCurrentTick));
        assembly.AddInternalCall("Nox.InternalCalls", "Sim_GetFixedDelta", reinterpret_cast<void*>(&SimGetFixedDelta));
        assembly.AddInternalCall("Nox.InternalCalls", "Sim_GetElapsedTime", reinterpret_cast<void*>(&SimGetElapsedTime));
        assembly.AddInternalCall("Nox.InternalCalls", "Sim_GetInterpolationAlpha", reinterpret_cast<void*>(&SimGetInterpolationAlpha));
        assembly.AddInternalCall("Nox.InternalCalls", "Sim_GetTickRate", reinterpret_cast<void*>(&SimGetTickRate));
        assembly.AddInternalCall("Nox.InternalCalls", "Sim_SetTickRate", reinterpret_cast<void*>(&SimSetTickRate));
        assembly.AddInternalCall("Nox.InternalCalls", "Sim_GetTimeScale", reinterpret_cast<void*>(&SimGetTimeScale));
        assembly.AddInternalCall("Nox.InternalCalls", "Sim_SetTimeScale", reinterpret_cast<void*>(&SimSetTimeScale));
        assembly.AddInternalCall("Nox.InternalCalls", "Sim_GetPaused", reinterpret_cast<void*>(&SimGetPaused));
        assembly.AddInternalCall("Nox.InternalCalls", "Sim_SetPaused", reinterpret_cast<void*>(&SimSetPaused));
        assembly.AddInternalCall("Nox.InternalCalls", "Sim_StepOneTick", reinterpret_cast<void*>(&SimStepOneTick));
        assembly.AddInternalCall("Nox.InternalCalls", "Sim_SetTickPolicy", reinterpret_cast<void*>(&SimSetTickPolicy));
        assembly.AddInternalCall("Nox.InternalCalls", "Sim_RemoveEntity", reinterpret_cast<void*>(&SimRemoveEntity));
        assembly.AddInternalCall("Nox.InternalCalls", "Sim_Sleep", reinterpret_cast<void*>(&SimSleep));
        assembly.AddInternalCall("Nox.InternalCalls", "Sim_Wake", reinterpret_cast<void*>(&SimWake));
        assembly.AddInternalCall("Nox.InternalCalls", "Sim_IsAwake", reinterpret_cast<void*>(&SimIsAwake));
        ScriptBindings::RegisterSprites2D(assembly);
        ScriptBindings::RegisterTilemaps(assembly);
        ScriptBindings::RegisterPhysics2D(assembly);
        ScriptBindings::RegisterAudioExtras(assembly);
        ScriptBindings::RegisterEntityExtras(assembly);
        ScriptBindings::RegisterUIExtras(assembly);
        ScriptBindings::RegisterGame(assembly);
        assembly.UploadInternalCalls();
    }

    Scene* ScriptBindings::GetScene() { return s_Scene; }
    bool ScriptBindings::OnMainThread(const char* call) { return Nox::OnMainThread(call); }
    AssetHandle ScriptBindings::FindSound(const std::string& path, const char* call) { return Nox::FindSound(path, call); }
    bool ScriptBindings::FindAudioBus(const std::string& name, uint64_t& outBus, const char* call) { return Nox::FindAudioBus(name, outBus, call); }

    bool DotNetBackend::HasType(std::string_view fullName) const
    {
        return m_Types.contains(std::string(fullName));
    }

    std::vector<ScriptFieldInfo> DotNetBackend::GetExposedFields(std::string_view fullName) const
    {
        auto it = m_ExposedFields.find(std::string(fullName));
        return it == m_ExposedFields.end() ? std::vector<ScriptFieldInfo>{} : it->second;
    }

    std::vector<ScriptEventInfo> DotNetBackend::GetExposedEvents(std::string_view fullName) const
    {
        auto it = m_ExposedEvents.find(std::string(fullName));
        return it == m_ExposedEvents.end() ? std::vector<ScriptEventInfo>{} : it->second;
    }

    std::vector<std::string> DotNetBackend::GetCallableMethods(std::string_view fullName) const
    {
        auto it = m_CallableMethods.find(std::string(fullName));
        return it == m_CallableMethods.end() ? std::vector<std::string>{} : it->second;
    }

    bool DotNetBackend::SubscribeEvent(ScriptInstanceHandle source, std::string_view eventName,
                                       ScriptInstanceHandle target, std::string_view targetMethod)
    {
        if (!m_CoreAssembly)
            return false;
        auto srcIt = m_Instances.find(source.ID);
        auto dstIt = m_Instances.find(target.ID);
        if (srcIt == m_Instances.end() || srcIt->second->Generation != m_Generation ||
            dstIt == m_Instances.end() || dstIt->second->Generation != m_Generation)
            return false;
        if (!srcIt->second->Object.IsValid() || !dstIt->second->Object.IsValid())
            return false;

        const Coral::Type& api = static_cast<const Coral::ManagedAssembly*>(m_CoreAssembly)->GetLocalType("Nox.ScriptApi");
        if (!api)
            return false;

        const int64_t srcHandle = reinterpret_cast<int64_t>(srcIt->second->Object.m_Handle);
        const int64_t dstHandle = reinterpret_cast<int64_t>(dstIt->second->Object.m_Handle);
        Coral::String evName = Coral::String::New(eventName);
        Coral::String mName = Coral::String::New(targetMethod);
        const int32_t ok = api.InvokeStaticMethod<int32_t>("SubscribeEvent", srcHandle, evName, dstHandle, mName);
        Coral::String::Free(evName);
        Coral::String::Free(mName);
        return ok != 0;
    }

    ScriptInstanceHandle DotNetBackend::CreateInstance(std::string_view fullName, UUID entity)
    {
        auto it = m_Types.find(std::string(fullName));
        if (it == m_Types.end()) return {};
        auto instance = std::make_unique<Instance>();
        instance->Generation = m_Generation;
        instance->ClassName = it->first;
        instance->Object = it->second->CreateInstance();
        instance->Object.SetFieldValue("EntityID", static_cast<uint64_t>(entity));
        auto mask = m_CallbackMasks.find(instance->ClassName);
        if (mask == m_CallbackMasks.end())
            mask = m_CallbackMasks.emplace(instance->ClassName, instance->Object.InvokeMethod<int32_t>("GetCallbackMask")).first;
        instance->CallbackMask = mask->second;
        instance->Object.InvokeMethod("RegisterScript"); // (Entity.GetScript finds it from here on, also in its own OnCreate)
        const uint64_t id = m_NextInstanceID++;
        m_Instances.emplace(id, std::move(instance));
        return { id, m_Generation };
    }

    const ScriptFieldInfo* DotNetBackend::FindExposedField(std::string_view className, std::string_view fieldName) const
    {
        auto it = m_ExposedFields.find(std::string(className));
        if (it == m_ExposedFields.end())
            return nullptr;
        for (const ScriptFieldInfo& info : it->second)
            if (info.Name == fieldName)
                return &info;
        return nullptr;
    }

    void DotNetBackend::SetEntityField(ScriptInstanceHandle handle, std::string_view fieldName, UUID entity)
    {
        auto it = m_Instances.find(handle.ID);
        if (it == m_Instances.end() || handle.Generation != m_Generation)
            return;

        const ScriptFieldInfo* info = FindExposedField(it->second->ClassName, fieldName);
        if (info && info->ReadOnly)
            return;
        const bool isProperty = info && info->IsProperty;

        struct ManagedEntity { uint64_t ID; };
        const ManagedEntity managed{ static_cast<uint64_t>(entity) };
        if (isProperty) it->second->Object.SetPropertyValue(fieldName, managed);
        else it->second->Object.SetFieldValue(fieldName, managed);
    }

    void DotNetBackend::SetFieldValue(ScriptInstanceHandle handle, std::string_view fieldName, const ScriptValue& value)
    {
        auto it = m_Instances.find(handle.ID);
        if (it == m_Instances.end() || handle.Generation != m_Generation) return;
        const ScriptFieldInfo* info = FindExposedField(it->second->ClassName, fieldName);
        if (info && info->ReadOnly) return;
        const bool isProperty = info && info->IsProperty;
        auto& object = it->second->Object;

        if (info && info->Type == ScriptFieldType::Enum)
        {
            if (const int64_t* v64 = std::get_if<int64_t>(&value))
                SetMemberEnum(object, fieldName, isProperty, *v64);
            else if (const int32_t* v32 = std::get_if<int32_t>(&value))
                SetMemberEnum(object, fieldName, isProperty, static_cast<int64_t>(*v32));
            return;
        }

        std::visit([&](const auto& data)
        {
            using T = std::decay_t<decltype(data)>;
            if constexpr (std::is_same_v<T, bool>)
                SetMemberBool(object, fieldName, isProperty, data);
            else if constexpr (std::is_same_v<T, std::string>)
                SetMemberString(object, fieldName, isProperty, data);
            else if constexpr (std::is_same_v<T, glm::vec3>)
            {
                const ManagedVector3 mv{data.x, data.y, data.z};
                if (isProperty) object.SetPropertyValue(fieldName, mv);
                else object.SetFieldValue(fieldName, mv);
            }
            else if constexpr (!std::is_same_v<T, std::monostate> && !std::is_same_v<T, UUID>)
            {
                if (isProperty) object.SetPropertyValue(fieldName, data);
                else object.SetFieldValue(fieldName, data);
            }
        }, value);
    }

    ScriptValue DotNetBackend::GetFieldValue(ScriptInstanceHandle handle, std::string_view fieldName, ScriptFieldType type) const
    {
        auto it = m_Instances.find(handle.ID);
        if (it == m_Instances.end() || handle.Generation != m_Generation)
            return {};
        const ScriptFieldInfo* info = FindExposedField(it->second->ClassName, fieldName);
        const bool isProperty = info && info->IsProperty;
        const Coral::ManagedObject& object = it->second->Object;
        switch (type)
        {
            case ScriptFieldType::Bool: return GetMemberBool(object, fieldName, isProperty);
            case ScriptFieldType::Int: return isProperty ? object.GetPropertyValue<int32_t>(fieldName) : object.GetFieldValue<int32_t>(fieldName);
            case ScriptFieldType::UInt: return isProperty ? object.GetPropertyValue<uint32_t>(fieldName) : object.GetFieldValue<uint32_t>(fieldName);
            case ScriptFieldType::Long: return isProperty ? object.GetPropertyValue<int64_t>(fieldName) : object.GetFieldValue<int64_t>(fieldName);
            case ScriptFieldType::ULong: return isProperty ? object.GetPropertyValue<uint64_t>(fieldName) : object.GetFieldValue<uint64_t>(fieldName);
            case ScriptFieldType::Float: return isProperty ? object.GetPropertyValue<float>(fieldName) : object.GetFieldValue<float>(fieldName);
            case ScriptFieldType::Double: return isProperty ? object.GetPropertyValue<double>(fieldName) : object.GetFieldValue<double>(fieldName);
            case ScriptFieldType::String: return GetMemberString(object, fieldName, isProperty);
            case ScriptFieldType::Vector3:
            {
                const ManagedVector3 value = isProperty ? object.GetPropertyValue<ManagedVector3>(fieldName) : object.GetFieldValue<ManagedVector3>(fieldName);
                return glm::vec3(value.X, value.Y, value.Z);
            }
            case ScriptFieldType::Entity:
            {
                struct ManagedEntity { uint64_t ID; };
                const ManagedEntity value = isProperty ? object.GetPropertyValue<ManagedEntity>(fieldName) : object.GetFieldValue<ManagedEntity>(fieldName);
                return UUID(value.ID);
            }
            case ScriptFieldType::Enum:
                return GetMemberEnum(object, fieldName, isProperty, info ? info->EnumByteSize : 4);
        }
        return {};
    }

    std::string DotNetBackend::GetInstanceClass(ScriptInstanceHandle handle) const
    {
        auto it = m_Instances.find(handle.ID);
        return it == m_Instances.end() || handle.Generation != m_Generation ? std::string() : it->second->ClassName;
    }

    void DotNetBackend::DestroyInstance(ScriptInstanceHandle handle)
    {
        auto it = m_Instances.find(handle.ID);
        if (it == m_Instances.end()) return;
        it->second->Object.InvokeMethod("OnDestroy");
        it->second->Object.InvokeMethod("UnregisterScript");
        it->second->Object.Destroy();
        m_Instances.erase(it);
    }

    void DotNetBackend::Invoke(ScriptInstanceHandle handle, ScriptCallback callback, float argument)
    {
        auto it = m_Instances.find(handle.ID);
        if (it == m_Instances.end() || handle.Generation != m_Generation) return;
        switch (callback)
        {
            case ScriptCallback::Create: it->second->Object.InvokeMethod("OnCreate"); break;
            case ScriptCallback::Update: it->second->Object.InvokeMethod("OnUpdate", argument); break;
            case ScriptCallback::Destroy: it->second->Object.InvokeMethod("OnDestroy"); break;
            case ScriptCallback::AfterReload: it->second->Object.InvokeMethod("OnAfterReload"); break;
            case ScriptCallback::FixedUpdate:
                if (it->second->CallbackMask & 1)
                    it->second->Object.InvokeMethod("OnFixedUpdate", argument);
                break;
            case ScriptCallback::LateUpdate:
                if (it->second->CallbackMask & 2)
                    it->second->Object.InvokeMethod("OnLateUpdate", argument);
                break;
        }
    }

    bool DotNetBackend::Implements(ScriptInstanceHandle handle, ScriptCallback callback) const
    {
        auto it = m_Instances.find(handle.ID);
        if (it == m_Instances.end() || handle.Generation != m_Generation)
            return false;
        if (callback == ScriptCallback::FixedUpdate)
            return (it->second->CallbackMask & 1) != 0;
        if (callback == ScriptCallback::LateUpdate)
            return (it->second->CallbackMask & 2) != 0;
        return true;
    }

    void DotNetBackend::InvokeWithString(ScriptInstanceHandle handle, std::string_view method, std::string_view argument)
    {
        auto it = m_Instances.find(handle.ID);
        if (it == m_Instances.end() || handle.Generation != m_Generation) return;
        Coral::String value = Coral::String::New(argument);
        it->second->Object.InvokeMethod(method, value);
        Coral::String::Free(value);
    }

    void DotNetBackend::InvokePhysicsEvent(ScriptInstanceHandle handle, PhysicsScriptEvent event, UUID other, const glm::dvec3& point,
                                           const glm::vec3& normal, float impactSpeed)
    {
        auto it = m_Instances.find(handle.ID);
        if (it == m_Instances.end() || handle.Generation != m_Generation || (it->second->CallbackMask & (1 << (8 + static_cast<int32_t>(event)))) == 0)
            return;
        it->second->Object.InvokeMethod("DispatchPhysicsEvent", static_cast<int32_t>(event), static_cast<uint64_t>(other), point.x, point.y, point.z,
                                        normal.x, normal.y, normal.z, impactSpeed);
    }

    void DotNetBackend::RegisterScriptConsoleCommands()
    {
        m_ScriptCommands.clear();
        if (!m_CoreAssembly)
            return;
        const Coral::Type& commands = static_cast<const Coral::ManagedAssembly*>(m_CoreAssembly)->GetLocalType("Nox.ConsoleCommands");
        if (!commands)
            return;
        // One line each: name, usage, help, separated by tabs.
        Coral::String encoded = commands.InvokeStaticMethod<Coral::String>("Discover");
        const std::string text = encoded.Data() ? std::string(encoded) : std::string();
        Coral::String::Free(encoded);
        std::istringstream lines(text);
        for (std::string line; std::getline(lines, line);)
        {
            const size_t first = line.find('\t'), second = first == std::string::npos ? first : line.find('\t', first + 1);
            if (second == std::string::npos)
                continue;
            const std::string name = line.substr(0, first);
            m_ScriptCommands.push_back(Console::Get().RegisterCommand({ name, line.substr(first + 1, second - first - 1), line.substr(second + 1),
                ConsoleAccess::Write, [this, name](const std::vector<std::string>& arguments, ConsoleOutput& output)
                {
                    if (!s_Scene || !m_CoreAssembly)
                    {
                        output.Error(std::format("{} is a command of the game's scripts: start Play first", name));
                        return;
                    }
                    // The arguments as one string (0x1F between them), the answer as one: its first character says error or not.
                    std::string joined;
                    for (size_t index = 0; index < arguments.size(); ++index)
                        joined += (index > 0 ? "\x1f" : "") + arguments[index];
                    const Coral::Type& host = static_cast<const Coral::ManagedAssembly*>(m_CoreAssembly)->GetLocalType("Nox.ConsoleCommands");
                    Coral::String nameText = Coral::String::New(name), argumentText = Coral::String::New(joined);
                    Coral::String answer = host.InvokeStaticMethod<Coral::String>("Run", nameText, static_cast<int32_t>(arguments.size()), argumentText);
                    Coral::String::Free(nameText);
                    Coral::String::Free(argumentText);
                    const std::string said = answer.Data() ? std::string(answer) : std::string();
                    Coral::String::Free(answer);
                    if (said.size() <= 1)
                        return;
                    if (said[0] == '!')
                        output.Error(said.substr(1));
                    else
                        output.Info(said.substr(1));
                } }));
        }
    }

    void DotNetBackend::SetSceneContext(Scene* scene)
    {
        m_Scene = scene;
        s_Scene = scene;
        s_MainThread = std::this_thread::get_id();
    }

    DotNetBackend::Instance* DotNetBackend::FindInstance(ScriptInstanceHandle handle)
    {
        auto it = m_Instances.find(handle.ID);
        if (it == m_Instances.end() || handle.Generation != m_Generation || !it->second->Object.IsValid())
            return nullptr;
        return it->second.get();
    }

    uint32_t DotNetBackend::GetReplicatedFieldCount(ScriptInstanceHandle handle)
    {
        Instance* instance = FindInstance(handle);
        if (!instance)
            return 0;
        auto cached = m_ReplicatedFieldCounts.find(instance->ClassName);
        if (cached == m_ReplicatedFieldCounts.end())
        {
            const int32_t count = instance->Object.InvokeMethod<int32_t>("NetReplicatedFieldCount");
            cached = m_ReplicatedFieldCounts.emplace(instance->ClassName, static_cast<uint32_t>(std::max(count, 0))).first;
        }
        return cached->second;
    }

    void DotNetBackend::WriteReplicated(ScriptInstanceHandle handle, std::vector<std::vector<uint8_t>>& fields)
    {
        fields.clear();
        const uint32_t count = GetReplicatedFieldCount(handle);
        Instance* instance = FindInstance(handle);
        if (!instance || count == 0)
            return;
        // The script writes each field as u16 length + bytes; when the buffer is too small it returns the size it needs, negated.
        int32_t written = instance->Object.InvokeMethod<int32_t>("NetWriteReplicated", static_cast<void*>(m_NetBuffer.data()),
                                                                static_cast<int32_t>(m_NetBuffer.size()));
        if (written < 0)
        {
            m_NetBuffer.resize(static_cast<size_t>(-written));
            written = instance->Object.InvokeMethod<int32_t>("NetWriteReplicated", static_cast<void*>(m_NetBuffer.data()),
                                                            static_cast<int32_t>(m_NetBuffer.size()));
        }
        if (written <= 0)
            return;
        size_t offset = 0;
        fields.resize(count);
        for (uint32_t field = 0; field < count; ++field)
        {
            if (offset + 2 > static_cast<size_t>(written))
            {
                fields.clear(); // (a script that wrote less than it said: nothing of it is sent)
                return;
            }
            const size_t length = m_NetBuffer[offset] | (static_cast<size_t>(m_NetBuffer[offset + 1]) << 8);
            offset += 2;
            if (offset + length > static_cast<size_t>(written))
            {
                fields.clear();
                return;
            }
            fields[field].assign(m_NetBuffer.begin() + static_cast<std::ptrdiff_t>(offset), m_NetBuffer.begin() + static_cast<std::ptrdiff_t>(offset + length));
            offset += length;
        }
    }

    void DotNetBackend::ReadReplicated(ScriptInstanceHandle handle, std::span<const uint8_t> records)
    {
        Instance* instance = FindInstance(handle);
        if (!instance || records.empty())
            return;
        instance->Object.InvokeMethod("NetReadReplicated", static_cast<void*>(const_cast<uint8_t*>(records.data())),
                                      static_cast<int32_t>(records.size()));
    }

    void DotNetBackend::InvokeRpc(ScriptInstanceHandle handle, uint8_t kind, uint32_t method, std::span<const uint8_t> arguments)
    {
        Instance* instance = FindInstance(handle);
        if (!instance)
            return;
        instance->Object.InvokeMethod("NetInvokeRpc", static_cast<int32_t>(kind), static_cast<int32_t>(method),
                                      static_cast<void*>(const_cast<uint8_t*>(arguments.data())), static_cast<int32_t>(arguments.size()));
    }

    void DotNetBackend::RaiseNetworkEvent(int32_t event, uint32_t client)
    {
        if (!m_CoreAssembly)
            return;
        Coral::Type& network = m_CoreAssembly->GetLocalType("Nox.Network");
        if (network)
            network.InvokeStaticMethod("RaiseClientEvent", event, client);
    }
}

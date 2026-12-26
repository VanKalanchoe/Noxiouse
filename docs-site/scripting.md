# C# Scripting Host (`.NET 10` / Coral `320c90d`) & `NoxScriptCore` API

Noxiouse features a first-class **C# scripting runtime** powered by **.NET 10 (`net10.0`)** and **Coral `320c90d`** (`NoxCore/src/NoxCore/Scripting/` + `NoxScriptCore/`). It supports **multiple scripts per entity**, **atomic stateful hot reload during Play Mode**, **rich Inspector reflection (`[Expose]` on fields, `get`/`set` properties, `enum` dropdowns, and `System.Action` events)**, **live Play-mode Inspector sync & editing**, **64-bit Large World Coordinate `Vector3d` positions**, **multi-threaded C# jobs (`Nox.Jobs`)**, **runtime procedural meshes (`MeshBuilder`)**, and **native C++ internal calls**.

---

## 1. Plain-English Tour of the Scripting Architecture

### A. Assembly Staging & Atomic Stateful Hot Reload (`ScriptEngine` + `DotNetBackend`)
- **Zero File-Lock Shadow Copying**: In the editor, `ScriptEngine` copies `.dll`, `.pdb`, `.deps.json`, and `.runtimeconfig.json` into `Intermediate/Scripts/Generation-<N>/` before loading so `dotnet build` can recompile C# scripts at any time—even while the game is playing!
- **Atomic Stateful Hot Reload (`ScriptEngine::ReloadAssembly`)**:
  1. Waits for any running background `Nox.Jobs` tasks to finish (`WaitForJobs(2000)`).
  2. Snapshots the live value of every `[Expose]` field/property on every active script instance (`FieldSnapshot`).
  3. Loads and validates the **new** `Coral::AssemblyLoadContext` first (Coral `320c90d` isolates reflection caches per context), checks `kScriptApiVersion = 23`, and reflects all `EntityBehaviour` types, fields, properties, enums, and events. If anything fails, only the new context is unloaded and the currently running scripts keep executing untouched.
  4. On success, swaps in the new context, unloads the old context, recreates script instances, restores live `[Expose]` values from the snapshot, re-binds all `EventBindings`, and calls `OnAfterReload()`.
- **Coral's log levels (2026-12-11):** the message callback set in `DotNetBackend.cpp` maps Coral's `MessageLevel`: Error to an error, Warning to a warning, Trace and Info (*Added ALC ...*, *Loading assembly ...*) to normal info lines; before, every Coral message was logged as an error (red).

### B. `EntityBehaviour` Lifecycle, Properties, Enums & Events
Every gameplay script inherits from `Nox.EntityBehaviour`:

```csharp
using System;
using Nox;

public enum MovementMode { Walk = 0, Sprint = 2, Fly = 5 }

public sealed class PlayerController : EntityBehaviour
{
    [Expose(Tooltip = "Inspector enum dropdown (supports explicit values & YAML persistence)")]
    public MovementMode Mode = MovementMode.Walk;

    private float _moveSpeed = WorldUnits.FromMeters(5.0f);
    [Expose(Unit = "m/s", Min = 0f, Max = 20f, Tooltip = "Validated C# property")]
    public float MoveSpeed
    {
        get => _moveSpeed;
        set => _moveSpeed = Math.Clamp(value, 0f, WorldUnits.FromMeters(20f));
    }

    // Getter-only (or private set) properties are automatically ReadOnly and update live in Play Mode:
    [Expose] public bool IsGrounded => GetComponent<CharacterControllerComponent>().IsGrounded;

    [Expose, DisallowSelf]
    public Entity FollowTarget;

    // UnityEvent-style Inspector wiring to any target entity's public void Method():
    [Expose(Tooltip = "Wired in the Inspector via EventBindings")]
    public event Action? OnJump;

    protected override void OnCreate() { }
    protected override void OnUpdate(float dt) { }
    protected override void OnFixedUpdate(float fixedDt) { } // Only called at 60Hz if overridden!
    protected override void OnLateUpdate(float dt) { }       // Called after physics & animations!
    protected override void OnAnimationEvent(string name) { }
    protected override void OnAfterReload() { }
    protected override void OnDestroy() { }
}
```

:::{note}
**Zero-Overhead Optional Callbacks**: `DotNetBackend` reflects `EntityBehaviour.GetCallbackMask()` once per class and caches a bitmask (`1 = OnFixedUpdate`, `2 = OnLateUpdate`). If your script does not override `OnFixedUpdate` or `OnLateUpdate`, the C++ engine skips the managed transition completely!
:::

---

## 2. File-by-File Reference: C++ Scripting Host (`NoxCore/src/NoxCore/Scripting/`)

| File | Plain-English Summary & Key Types |
| :--- | :--- |
| [`ScriptTypes.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Scripting/ScriptTypes.h) | Defines `ScriptLanguage`, `ScriptCallback` (`Create`, `Update`, `Destroy`, `AfterReload`, `FixedUpdate`, `LateUpdate`), `ScriptFieldType`, `ScriptInstanceHandle` (with reload generation counter), `ScriptValue` variant, and `ScriptFieldInfo` (`Unit`, `Tooltip`, `Min`, `Max`, `ReadOnly`, `DisallowSelf`). |
| [`IScriptBackend.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Scripting/IScriptBackend.h) | Pure abstract interface decoupling `ScriptEngine` from the underlying .NET / Coral hosting implementation. |
| [`ScriptEngine.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Scripting/ScriptEngine.h) & [`ScriptEngine.cpp`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Scripting/ScriptEngine.cpp) | Static scripting facade: assembly discovery (`FindAssemblies`), shadow-copy staging (`StageAssemblies`), stateful hot reload (`ReloadAssembly`), entity instance creation/destruction, and callback dispatch. |
| [`DotNet/CoralCompat.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Scripting/DotNet/CoralCompat.h) | Declares explicit `Coral::Attribute::GetFieldValue<std::string>` and `<bool>` specializations matching `Coral.Native`. |
| [`DotNet/DotNetBackend.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Scripting/DotNet/DotNetBackend.h) & [`DotNetBackend.cpp`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Scripting/DotNet/DotNetBackend.cpp) | Hosts `.NET 10` via `Coral::HostInstance` (`320c90d`, supporting both system .NET and packaged self-contained `dotnet/` folders), verifies `kScriptApiVersion = 23`, implements atomic hot-reload, reflects `[Expose]` fields, properties, enums, and `System.Action` events, and registers all native C++ internal calls. |

---

## 3. File-by-File Reference: Managed C# API (`NoxScriptCore/`)

| File | Plain-English Summary & Public API |
| :--- | :--- |
| [`Nox.ScriptCore.csproj`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Nox.ScriptCore.csproj) | .NET 10 (`net10.0`) project file with `AllowUnsafeBlocks` enabled for zero-overhead unmanaged `delegate*` pointers. |
| [`Source/ScriptApi.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/ScriptApi.cs) | Defines `ScriptApi.Version = 27`, `GetEnumMembers`, `SubscribeEvent` (native `Delegate.CreateDelegate` event wiring), and `WaitForDebugger(timeoutMs)`. |
| [`Source/InternalCalls.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/InternalCalls.cs) | Declares all **69 unmanaged `delegate*` function pointers** bound by `DotNetBackend::RegisterInternalCalls` plus `NativeString` marshaling. |
| [`Source/ExposeAttribute.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/ExposeAttribute.cs) | `[Expose]` attribute with optional `Unit` (`"cm"`, `"m"`, `"cm/s"`, `"m/s"`, `"km/h"`), `Tooltip`, `Min`, `Max`, and `ReadOnly` parameters. |
| [`Source/DisallowSelfAttribute.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/DisallowSelfAttribute.cs) | `[DisallowSelf]` attribute preventing an `Entity` reference field from being assigned to `Self` in the Inspector. |
| [`Source/EntityBehaviour.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/EntityBehaviour.cs) | Base class for all user scripts (`Self`, `EntityID`, `HasComponent<T>`, `GetComponent<T>`, `TryGetComponent<T>`, `FindChild`, and lifecycle virtual methods). |
| [`Source/Entity.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/Entity.cs) | Lightweight `readonly struct Entity(ulong ID)`: component queries, `Entity.FindByName`, `FindChild`, `SetMesh`, `SetMeshCollider`, `GetMetadata`/`SetMetadata`, and glTF Material Variant switching (`SetMaterialVariant`). |
| [`Source/Component.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/Component.cs) | Abstract base class `Component` and `ComponentType` enum (`Transform`, `Animator`, `CharacterController`, `RigidBody3D`, `TimelinePlayer`, `ParticleEmitter`, `Mesh`). |
| [`Source/Transform.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/Transform.cs) | Sequential 48-byte struct `{ Vector3d Position; Vector3 Rotation; Vector3 Scale; }`. |
| [`Source/TransformComponent.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/TransformComponent.cs) | Reads/writes `Local`, `World`, `LocalPosition` (`Vector3d`), `LocalRotation`, `LocalScale`, `WorldPosition` (`Vector3d`), `WorldRotation`, and `WorldScale`. |
| [`Source/RigidBody3DComponent.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/RigidBody3DComponent.cs) | Controls a 3D Jolt rigid body: `LinearVelocity`, `AddForce(Vector3)`, and `AddImpulse(Vector3)`. |
| [`Source/CharacterControllerComponent.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/CharacterControllerComponent.cs) | Controls a 3D Jolt `CharacterVirtual`: `SetMoveVelocity(Vector3)`, `Jump(float speed)`, `IsGrounded`, and `Velocity`. |
| [`Source/AnimatorComponent.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/AnimatorComponent.cs) | Controls Animation Graph parameters (`SetFloat`, `GetFloat`, `SetBool`, `GetBool`) and Montage slots (`PlayMontage`, `StopMontage`, `IsMontagePlaying`). |
| [`Source/MeshComponent.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/MeshComponent.cs) | Controls per-entity morph target weights (`SetMorphWeight`, `GetMorphWeight`, `ClearMorphWeight`, `ClearMorphWeights`) and the entity's own material graph parameters (`SetScalarParameter`, `SetVectorParameter`, `SetTextureParameter`, `GetScalarParameter`, `GetVectorParameter`, `TryGetVectorParameter`, `ClearParameter`, `ClearParameters`). |
| [`Source/ParticleEmitterComponent.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/ParticleEmitterComponent.cs) | Controls a particle emitter: `Play(restart)`, `Stop()`, `Emit(int count)`, `IsEmitting`, and `ParticleCount`. |
| [`Source/VfxComponent.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/VfxComponent.cs) | Controls a unified multi-layer `.nvfx` system: `Play(restart)`, `Stop()`, `Restart()`, `IsPlaying`, `Scale`, `SetColorTint`, and named parameter overrides (`SetFloat`, `SetVector3`, `SetColor`). |
| [`Source/TimelinePlayerComponent.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/TimelinePlayerComponent.cs) | Controls a Sequencer timeline player: `Play(fromStart)`, `Stop()`, `IsPlaying`, `Time`, and `Speed`. |
| [`Source/AudioSourceComponent.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/AudioSourceComponent.cs) | Controls an Audio Source: `Play()`, `Stop(fadeOut)`, `IsPlaying`, `Volume`, `Pitch`, `Loop`, `SetSound(path)` (a clip or an audio graph), and an audio graph's parameters `SetFloat` / `SetInt` / `SetBool(name, value)` and `Trigger(name)` (API 17). |
| [`Source/Audio.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/Audio.cs) | `Audio.PlayOneShot(path, Vector3d position, volume, bus)`, `PlayOneShot2D(path, volume, bus)`, `SetBusVolume(bus, volume)`, `GetBusVolume(bus)` (buses of the project mixer, by name, on top of the mix), `SetSnapshot(name, blendSeconds)` (blend to a mixer snapshot; "Default" goes back), `Headphones` (HRTF or panning for 3D sounds: a game's options); sound paths (clips and audio graphs) with an optional extension (API 19). |
| [`Source/Physics.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/Physics.cs) | Defines `RaycastHit` (`Entity`, `Vector3d Point`, `Vector3 Normal`, `float Distance`) and `Physics.Raycast(Vector3d origin, Vector3 direction, float maxDistance, out RaycastHit hit)`. |
| [`Source/Mesh.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/Mesh.cs) | Defines `Mesh : IDisposable` (`SetData`, `Clear`, `SetColor`, `SetMaterial`) and thread-safe `MeshBuilder` (`AddVertex`, `AddTriangle`, `AddQuad`) for procedural geometry generation on worker threads. |
| [`Source/Jobs.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/Jobs.cs) | Multi-core C# job API (`Jobs.Run`, `Jobs.ParallelFor`, `JobHandle`, `JobHandle<T>.TryGetResult`, `WaitForAll`) safe across hot reloads. |
| [`Source/Scene.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/Scene.cs) | Spawning (`Scene.Instantiate`, `CreateEntity`, `Destroy`), additive Level Streaming (`LoadLevel`, `UnloadLevel`, `GetLevelState`), and World Partition queries (`IsWorldStreamingCompleted`, `GetWorldStreamingStats`, `WorldStreamingStats`). |
| [`Source/Diagnostics.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/Diagnostics.cs) | `Diagnostics.Memory` returning `MemoryStats` (`ProcessBytes`, `GpuBytes`, `GpuProcessBytes`, `LoadedAssets`, `LoadingAssets`). |
| [`Source/Input.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/Input.cs) | Defines `KeyCode` (every engine key: keyboard, mouse, gamepad), `MouseButton`, `Input.IsKeyDown` / `WasKeyPressed` / `WasKeyReleased`, `GetAxis` / `GetAxis2D`, `IsMouseButtonDown`, `MouseDelta`, `ScrollDelta`, `CursorLocked`, input actions (`Input.Action`, `InputAction`), mapping contexts and rebinding (script API 28). |
| [`Source/Game.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/Game.cs), [`Source/SaveGame.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/SaveGame.cs), [`Source/SaveGameStore.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/SaveGameStore.cs) | `Game` (DisplayName, Version, Company, ProjectName, Copyright, PlayerDataFolder); `GameSettings` (WindowMode, Resolution, VSync, Quality, MasterVolume, QualityLevels, GetDisplayResolutions, Apply, Save, Reload, ResetToDefaults, the game's own Get / Set values) kept in `Settings.yaml`; `SaveGame` (Save, Load, TryLoad, Exists, Delete, GetSlots, SaveAsync, LoadAsync, LastError): JSON save slots with a backup (script API 29; see Core > Shipping settings). |
| [`Source/WorldUnits.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/WorldUnits.cs) | `WorldUnits.PerMeter`, `FromMeters`, `ToMeters`, `FromCentimeters`, and `ToCentimeters`. |
| [`Source/Time.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/Time.cs) | Defines `Time.FixedDeltaTime = 1.0f / 60.0f`. |
| [`Source/Log.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/Log.cs) | `Log.Info(string)` logging to the engine console with a `[C#]` tag. |
| [`Source/Vector2.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/Vector2.cs) | Single-precision 2D vector (`float X, Y`). |
| [`Source/Vector3.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/Vector3.cs) | Single-precision 3D vector (`float X, Y, Z`) for directions, velocities, forces, Euler rotations, and scales. |
| [`Source/Vector3d.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/Vector3d.cs) | **64-bit double-precision 3D position vector (`double X, Y, Z`)** for Large World Coordinates, supporting mixed `Vector3d +/- Vector3` arithmetic, `Length()`, and `Distance(a, b)`. |

---

- **Placed prefabs start with the scene (2026-12-24):** `Scene::OnRuntimeStart` spawns the instances that have not spawned yet (`PrefabInstance::SpawnPending`, again for prefabs inside prefabs) before bodies, sounds and scripts start. NoxRuntime starts a scene right after reading it, and before this the prefabs' entities came one frame later and their scripts never ran. Instances that spawn while the scene runs are started by `Scene::StartLateEntities`. An abstract or open generic `EntityBehaviour` class is a base only and not listed as a script (`ScriptApi.IsBaseOnly`).

## Instance Batches: many copies of one mesh without an entity each (GS4, 2026-12-24)

`Nox.InstanceBatch` ([`InstanceBatch.cs`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxScriptCore/Source/InstanceBatch.cs)) draws thousands of copies of one mesh -- items on belts, bullets, crowds, grass -- with one call a frame instead of one entity and one transform each (Unreal's Instanced Static Mesh, Unity's `Graphics.RenderMeshInstanced`, Godot's MultiMesh). The copies are ordinary GPU scene instances: visibility buffer and culling, shadows, ray tracing, picking (a copy selects the batch's owner entity). They have no components, physics or scripts.

| C# member | What it does |
| :--- | :--- |
| `InstanceBatch.FromPrefab(path, owner)` | A batch of copies of a prefab's root mesh, materials and scale (path under the asset directory). The prefab is built for a moment only to read them and removed at the end of the script update: nothing stays in the Hierarchy and the prefab's scripts do not run. |
| `new InstanceBatch(template, owner)` | The same from an entity in the scene (its Mesh, Material and scale); the entity itself stays as it is. |
| `SetTransforms(positions, rotations)` | The copies from now on: one per world position (`Vector3d`), turned by the Euler angles in radians beside it (`rotations` may be left empty). Fewer positions removes the rest. Only copies whose transform changed reach the renderer. |
| `Count`, `IsValid`, `Dispose()` | Copies shown; whether the batch was made (false: no such prefab or no Mesh on its root, the log says which); removes the copies. A batch also goes when Play stops. |

- **Engine side:** [`Scene/InstanceBatches.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Scene/InstanceBatches.h) & [`InstanceBatches.cpp`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Scene/InstanceBatches.cpp): `Scene::GetInstanceBatches()`; `Sync` runs in `Scene::SyncGpuScene` (step 4a, before the joint matrices) and registers new copies with `Renderer::AddMeshInstances` at most 16,384 a frame (a large batch appears over a few frames), sets moved copies with `SetMeshInstancesTransform`, and registers a batch again after a scene rebind or a mesh unload. Internal calls `InstanceBatch_Create`, `InstanceBatch_CreateFromPrefab`, `InstanceBatch_Destroy`, `InstanceBatch_SetTransforms`, `InstanceBatch_GetCount` in `DotNetBackend.cpp`. Script API version raised by one.
- **Kept loaded (fixed 2026-12-24, found by the user as belts flashing white):** `InstanceBatches::CollectAssetReferences` names the batches' meshes and materials to `Scene::CollectAssetReferences`, so the unused-asset sweep keeps them. The same sweep (`EditorAssetManager::UnloadUnusedAssets`) now also counts a material graph's textures (the graph's defaults, the material's own, and those a script set with `SetTextureParameter`) and the subsurface colour texture. Before, each sweep unloaded them while they were drawn; surfaces were white until the textures were back about 40 ms later.
- **Measured (2026-12-24, RTX 3070, 1280 x 720, Ray Traced Medium, NoxRuntime, engine profiler):** a stress test of straight belts, half of them backed up: 5k copies 98 FPS, 50k 59 FPS, 100k 47 FPS, 200k 35 FPS. Up to 100k the GPU is the limit (ray tracing); at 200k the CPU (the batches' transform updates, 14 ms).
- **Not built yet:** the plan's per-copy custom data (tint, UV offset, animation phase) and per-copy flags (hidden, no shadow). One batch per mesh: a prefab whose root has several submeshes draws them all; children of the prefab are not drawn.

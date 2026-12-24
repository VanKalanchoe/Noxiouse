using System.Runtime.InteropServices;
using System.Text;

namespace Nox;

internal static unsafe class InternalCalls
{
#pragma warning disable CS0649 // Assigned by Coral when the assembly is loaded.
    private static delegate*<NativeString, void> Log_Info;
    private static delegate*<int> Network_GetMode;
    private static delegate*<uint> Network_GetLocalClientId;
    private static delegate*<uint> Network_IsDedicatedServer;
    private static delegate*<ulong, uint> Network_GetOwner;
    private static delegate*<ulong, uint, uint> Network_SetOwner;
    private static delegate*<NativeString, double, double, double, uint, ulong> Network_Spawn;
    private static delegate*<ulong, NativeString, int, int, uint, uint, byte*, int, void> Network_SendRpc;
    private static delegate*<double> Network_GetViewTick;
    private static delegate*<uint, double, double, double, double, float, float, float, float, RaycastHit*, double*, uint> Network_RaycastLagCompensated;
    private static delegate*<ulong, int> Network_GetDormancy;
    private static delegate*<ulong, int, uint> Network_SetDormancy;
    private static delegate*<ulong, uint> Network_FlushDormancy;
    private static delegate*<int, uint> Input_IsKeyDown;
    private static delegate*<int, uint> Input_IsMouseButtonDown;
    private static delegate*<Vector2*, void> Input_GetMouseDelta;
    private static delegate*<float> Input_GetScrollDelta;
    private static delegate*<uint, void> Input_SetCursorLocked;
    private static delegate*<uint> Input_IsCursorLocked;
    private static delegate*<Vector2*, void> Input_GetMousePosition;
    private static delegate*<uint> Input_IsMouseInView;
    private static delegate*<int, int, int> Input_GetKeyState;
    private static delegate*<int, int, Vector3*, void> Input_GetKeyValue;
    private static delegate*<int> Input_GetAnyKeyPressed;
    private static delegate*<int, uint> Input_IsGamepadConnected;
    private static delegate*<int, uint, byte*, int, int> Input_GetKeyName;
    private static delegate*<NativeString, int> Input_KeyFromName;
    private static delegate*<NativeString, ulong> Input_FindAction;
    private static delegate*<ulong, InputActionValue*, void> Input_GetActionState;
    private static delegate*<NativeString, int, uint> Input_AddMappingContext;
    private static delegate*<NativeString, uint> Input_RemoveMappingContext;
    private static delegate*<NativeString, uint> Input_HasMappingContext;
    private static delegate*<NativeString, int, uint> Input_Rebind;
    private static delegate*<NativeString, uint> Input_ResetBinding;
    private static delegate*<void> Input_ResetAllBindings;
    private static delegate*<NativeString, uint, int> Input_GetBoundKey;
    private static delegate*<NativeString, int, byte*, int, int> Input_FindBindingConflict;
    private static delegate*<byte*, int, int> Input_GetMappableKeys;
    private static delegate*<int, byte*, int, int> Game_GetInfo;
    private static delegate*<uint, ScriptPlayerSettings*, void> Settings_Get;
    private static delegate*<ScriptPlayerSettings*, void> Settings_Set;
    private static delegate*<uint, byte*, int, int> Settings_GetQuality;
    private static delegate*<NativeString, void> Settings_SetQuality;
    private static delegate*<NativeString, byte*, int, int> Settings_GetValue;
    private static delegate*<NativeString, NativeString, void> Settings_SetValue;
    private static delegate*<NativeString, uint> Settings_DeleteValue;
    private static delegate*<byte*, int, int> Settings_GetKeys;
    private static delegate*<uint, void> Settings_Apply;
    private static delegate*<uint> Settings_Save;
    private static delegate*<void> Settings_Reload;
    private static delegate*<uint, void> Settings_Reset;
    private static delegate*<byte*, int, int> Settings_GetQualityLevels;
    private static delegate*<byte*, int, int> Display_GetResolutions;
    private static delegate*<Vector2*, void> Camera_GetViewSize;
    private static delegate*<float, float, Vector3d*, Vector3*, uint> Camera_ScreenPointToRay;
    private static delegate*<NativeString, double, double, double, ulong> Scene_Instantiate;
    private static delegate*<ulong, void> Scene_Destroy;
    private static delegate*<NativeString, double, double, double, ulong> Scene_CreateEntity;
    private static delegate*<NativeString, uint> Scene_LoadLevel;
    private static delegate*<NativeString, void> Scene_UnloadLevel;
    private static delegate*<NativeString, int> Scene_GetLevelState;
    private static delegate*<double, double, double, float, int, uint> Scene_IsWorldStreamingCompleted;
    private static delegate*<WorldStreamingStats*, void> Scene_GetWorldStreamingStats;
    private static delegate*<MemoryStats*, void> Diagnostics_GetMemoryStats;
    private static delegate*<ulong> Mesh_Create;
    private static delegate*<ulong, void> Mesh_Destroy;
    private static delegate*<ulong, Vector3*, int, uint*, int, Vector3*, int, Vector2*, int, uint> Mesh_SetData;
    private static delegate*<ulong, void> Mesh_Clear;
    private static delegate*<ulong, ulong, uint> InstanceBatch_Create;
    private static delegate*<NativeString, ulong, uint> InstanceBatch_CreateFromPrefab;
    private static delegate*<uint, void> InstanceBatch_Destroy;
    private static delegate*<uint, Vector3d*, Vector3*, int, int, uint> InstanceBatch_SetTransforms;
    private static delegate*<uint, int> InstanceBatch_GetCount;
    private static delegate*<ulong, float, float, float, float, float, float, float, float, float, void> Mesh_SetColor;
    private static delegate*<ulong, NativeString, uint> Mesh_SetMaterial;
    private static delegate*<ulong, ulong, void> Entity_SetMesh;
    private static delegate*<ulong, ulong, float, float, void> Entity_SetMeshCollider;
    private static delegate*<double, double, double, float, float, float, float, RaycastHit*, uint> Physics_Raycast;
    private static delegate*<float> Voxel_GetVoxelSize;
    private static delegate*<int, int, double, double, double, float, float, float, NativeString, float, uint, ulong> Voxel_Apply;
    private static delegate*<NativeString, uint> Voxel_LastRemoved;
    private static delegate*<double, double, double, float, float, float, float, VoxelHit*, uint> Voxel_Raycast;
    private static delegate*<double, double, double, uint> Voxel_GetMaterialAt;
    private static delegate*<uint, byte*, int, int> Voxel_GetMaterialName;
    private static delegate*<IntPtr, void> Voxel_SetEditDispatcher;
    private static delegate*<ulong, float, float, float, void> RigidBody_SetLinearVelocity;
    private static delegate*<ulong, float, float, float, void> RigidBody_AddForce;
    private static delegate*<ulong, float, float, float, void> RigidBody_AddImpulse;
    private static delegate*<ulong, Vector3*, void> RigidBody_GetLinearVelocity;
    private static delegate*<NativeString, ulong> Entity_FindByName;
    private static delegate*<ulong, NativeString, ulong> Entity_FindChild;
    private static delegate*<ulong, int, uint> Entity_HasComponent;
    private static delegate*<ulong, uint> Entity_GetActive;
    private static delegate*<ulong, uint> Entity_GetActiveInHierarchy;
    private static delegate*<ulong, uint, void> Entity_SetActive;
    private static delegate*<ulong, NativeString, float, void> Animator_SetFloat;
    private static delegate*<ulong, NativeString, float> Animator_GetFloat;
    private static delegate*<ulong, NativeString, uint, void> Animator_SetBool;
    private static delegate*<ulong, NativeString, uint> Animator_GetBool;
    private static delegate*<ulong, NativeString, double, double, double, float, void> Animator_SetIKTarget;
    private static delegate*<ulong, NativeString, void> Animator_ClearIKTarget;
    private static delegate*<ulong, NativeString, NativeString, float, float, float, uint> Animator_PlayMontage;
    private static delegate*<ulong, NativeString, float, void> Animator_StopMontage;
    private static delegate*<ulong, NativeString, uint> Animator_IsMontagePlaying;
    private static delegate*<ulong, uint, void> Timeline_Play;
    private static delegate*<ulong, void> Timeline_Stop;
    private static delegate*<ulong, uint> Timeline_IsPlaying;
    private static delegate*<ulong, float> Timeline_GetTime;
    private static delegate*<ulong, float, void> Timeline_SetTime;
    private static delegate*<ulong, float, void> Timeline_SetSpeed;
    private static delegate*<ulong, uint, void> Particles_Play;
    private static delegate*<ulong, void> Particles_Stop;
    private static delegate*<ulong, int, void> Particles_Emit;
    private static delegate*<ulong, uint> Particles_IsEmitting;
    private static delegate*<ulong, uint, void> Vfx_Play;
    private static delegate*<ulong, void> Vfx_Stop;
    private static delegate*<ulong, uint> Vfx_IsPlaying;
    private static delegate*<ulong, float> Vfx_GetScale;
    private static delegate*<ulong, float, void> Vfx_SetScale;
    private static delegate*<ulong, float, float, float, float, void> Vfx_SetColorTint;
    private static delegate*<ulong, NativeString, float, void> Vfx_SetFloat;
    private static delegate*<ulong, NativeString, float, float, float, void> Vfx_SetVec3;
    private static delegate*<ulong, NativeString, float, float, float, float, void> Vfx_SetColor;
    private static delegate*<NativeString, double, double, double, float, ulong> Vfx_Spawn;
    private static delegate*<ulong, NativeString, float, void> Mesh_SetMorphWeight;
    private static delegate*<ulong, NativeString, float> Mesh_GetMorphWeight;
    private static delegate*<ulong, NativeString, void> Mesh_ClearMorphWeight;
    private static delegate*<ulong, NativeString, float, float, float, float, int, void> Mesh_SetGraphParameter;
    private static delegate*<ulong, NativeString, NativeString, int, void> Mesh_SetGraphTexture;
    private static delegate*<ulong, NativeString, int, float*, uint> Mesh_GetGraphParameter;
    private static delegate*<ulong, NativeString, int, void> Mesh_ClearGraphParameter;
    private static delegate*<ulong, NativeString, byte*, int, int> Entity_GetMetadata;
    private static delegate*<ulong, NativeString, NativeString, void> Entity_SetMetadata;
    private static delegate*<ulong, NativeString, uint> Entity_RemoveMetadata;
    private static delegate*<ulong, NativeString, uint> Entity_SetMaterialVariant;
    private static delegate*<ulong, int, uint> Entity_SetMaterialVariantIndex;
    private static delegate*<ulong, int> Entity_GetMaterialVariantCount;
    private static delegate*<ulong, int> Entity_GetMaterialVariantIndex;
    private static delegate*<ulong, int> Particles_GetCount;
    private static delegate*<NativeString, double, double, double, float, uint, NativeString, void> Audio_PlayOneShot;
    private static delegate*<NativeString, float, void> Audio_SetBusVolume;
    private static delegate*<NativeString, float> Audio_GetBusVolume;
    private static delegate*<NativeString, float, uint> Audio_SetSnapshot;
    private static delegate*<uint, void> Audio_SetHeadphones;
    private static delegate*<uint> Audio_GetHeadphones;
    private static delegate*<ulong, void> AudioSource_Play;
    private static delegate*<ulong, float, void> AudioSource_Stop;
    private static delegate*<ulong, uint> AudioSource_IsPlaying;
    private static delegate*<ulong, int, float> AudioSource_GetFloat;
    private static delegate*<ulong, int, float, void> AudioSource_SetFloat;
    private static delegate*<ulong, NativeString, uint> AudioSource_SetSound;
    private static delegate*<ulong, NativeString, float, int, void> AudioSource_SetParameter;
    private static delegate*<ulong, NativeString, void> AudioSource_FireParameter;
    private static delegate*<ulong, float, float, float, void> Character_SetMoveVelocity;
    private static delegate*<ulong, float, void> Character_Jump;
    private static delegate*<ulong, uint> Character_IsGrounded;
    private static delegate*<ulong, Vector3*, void> Character_GetVelocity;
    private static delegate*<ulong, Transform*, void> Transform_GetLocal;
    private static delegate*<ulong, Transform*, void> Transform_SetLocal;
    private static delegate*<ulong, Transform*, void> Transform_GetWorld;
    private static delegate*<ulong, Transform*, void> Transform_SetWorld;
    private static delegate*<float> WorldUnits_PerMeter;
    private static delegate*<IntPtr, void> UI_SetCallbackDispatcher;
    private static delegate*<ulong, uint> UI_GetVisible;
    private static delegate*<ulong, uint, void> UI_SetVisible;
    private static delegate*<ulong, int> UI_GetSortOrder;
    private static delegate*<ulong, int, void> UI_SetSortOrder;
    private static delegate*<ulong, uint> UI_GetInteractable;
    private static delegate*<ulong, uint, void> UI_SetInteractable;
    private static delegate*<ulong, NativeString, uint> UI_LoadDocument;
    private static delegate*<ulong, void> UI_UnloadDocument;
    private static delegate*<ulong, NativeString, NativeString, void> UI_SetBinding;
    private static delegate*<ulong, NativeString, byte*, int, int> UI_GetBinding;
    private static delegate*<ulong, NativeString, ulong, void> UI_BindCommand;
    private static delegate*<ulong, NativeString, ulong, void> UI_OnClick;
    private static delegate*<ulong, NativeString, NativeString, uint> UI_SetText;
    private static delegate*<ulong, NativeString, uint, uint> UI_SetElementVisible;
    private static delegate*<ulong, NativeString, float, uint> UI_SetOpacity;
    private static delegate*<ulong, NativeString, float, uint> UI_SetProgress;
    private static delegate*<ulong, NativeString, uint, uint> UI_PlayStoryboard;
    private static delegate*<ulong, NativeString, uint> UI_StopStoryboard;
    private static delegate*<ulong> UI_FindPrimaryScreen;
    // SplineComponent
    private static delegate*<ulong, double> Spline_GetLength;
    private static delegate*<ulong, int> Spline_GetKnotCount;
    private static delegate*<ulong, uint> Spline_GetClosed;
    private static delegate*<ulong, uint, void> Spline_SetClosed;
    private static delegate*<ulong, double, uint, SplineFrame*, void> Spline_EvaluateFrame;
    private static delegate*<ulong, double, float> Spline_EvaluateCurvature;
    private static delegate*<ulong, double, float> Spline_EvaluateSlope;
    private static delegate*<ulong, double, double, double, double> Spline_FindClosestDistance;
    private static delegate*<ulong, double, double, double, int, int> Spline_AddKnot;
    private static delegate*<ulong, int, double, double, double, void> Spline_SetKnotPosition;
    private static delegate*<ulong, int, void> Spline_RemoveKnot;
    private static delegate*<ulong, void> Spline_Clear;
    // SplineGraphComponent
    private static delegate*<ulong, int> SplineGraph_GetNodeCount;
    private static delegate*<ulong, int> SplineGraph_GetEdgeCount;
    private static delegate*<ulong, void> SplineGraph_Clear;
    private static delegate*<ulong, double, double, double, float, float, float, ulong, ulong, ulong> SplineGraph_AddNode;
    private static delegate*<ulong, ulong, uint, uint> SplineGraph_RemoveNode;
    private static delegate*<ulong, ulong, ulong, int, ulong, float, ulong, ulong> SplineGraph_ConnectLine;
    private static delegate*<ulong, ulong, float, float, float, ulong, float, float, float, int, ulong, float, ulong, ulong> SplineGraph_ConnectSmooth;
    private static delegate*<ulong, ulong, double, SplineGraphSplitResult*, void> SplineGraph_SplitEdge;
    private static delegate*<ulong, ulong, ulong> SplineGraph_MergePassThroughNode;
    private static delegate*<ulong, ulong, uint, uint> SplineGraph_RemoveEdge;
    private static delegate*<ulong, ulong, double> SplineGraph_GetEdgeLength;
    private static delegate*<ulong, ulong, uint, uint> SplineGraph_SetEdgeBlocked;
    private static delegate*<ulong, ulong, float, uint> SplineGraph_SetEdgeCost;
    private static delegate*<ulong, ulong, ulong, ulong, uint, uint> SplineGraph_SetTransitionAllowed;
    private static delegate*<ulong, ulong, ulong, ulong, uint> SplineGraph_IsTransitionAllowed;
    private static delegate*<ulong, double, double, double, double, ulong, ulong> SplineGraph_FindNearestNode;
    private static delegate*<ulong, double, double, double, double, ulong, SplineGraphNearestPoint*, void> SplineGraph_FindNearestPoint;
    private static delegate*<ulong, ulong, uint, ulong, uint, ulong, ulong, SplineGraphRouteStep*, int, int> SplineGraph_FindPath;
    private static delegate*<ulong, SplineGraphCursor*, double, double> SplineGraph_AdvanceCursor;
    private static delegate*<ulong, SplineGraphCursor*, SplineFrame*, void> SplineGraph_EvaluateCursorFrame;
    private static delegate*<ulong, ulong, double, double, ulong, void> SplineGraph_AddOccupancy;
    private static delegate*<ulong, ulong, void> SplineGraph_RemoveOccupancyOwner;
    private static delegate*<ulong, SplineGraphCursor*, double, ulong, double*, ulong*, uint> SplineGraph_DistanceToNextOccupant;
    private static delegate*<ulong, ulong, ulong, uint> SplineGraph_TryReserveNode;
    private static delegate*<ulong, ulong, ulong, void> SplineGraph_ReleaseNode;
    // SplineFollowerComponent
    private static delegate*<ulong, ulong> SplineFollower_GetSplineEntity;
    private static delegate*<ulong, ulong, void> SplineFollower_SetSplineEntity;
    private static delegate*<ulong, double> SplineFollower_GetDistance;
    private static delegate*<ulong, double, void> SplineFollower_SetDistance;
    private static delegate*<ulong, float> SplineFollower_GetSpeed;
    private static delegate*<ulong, float, void> SplineFollower_SetSpeed;
    private static delegate*<ulong, uint> SplineFollower_GetPlaying;
    private static delegate*<ulong, uint, void> SplineFollower_SetPlaying;
    private static delegate*<ulong, int> SplineFollower_GetMode;
    private static delegate*<ulong, int, void> SplineFollower_SetMode;
    private static delegate*<ulong, int> SplineMesh_GetProfile;
    private static delegate*<ulong, int, void> SplineMesh_SetProfile;
    private static delegate*<ulong, float> SplineMesh_GetWidth;
    private static delegate*<ulong, float, void> SplineMesh_SetWidth;
    private static delegate*<ulong, float> SplineMesh_GetHeight;
    private static delegate*<ulong, float, void> SplineMesh_SetHeight;
    private static delegate*<ulong, uint> SplineMesh_GetGenerateCollision;
    private static delegate*<ulong, uint, void> SplineMesh_SetGenerateCollision;
    private static delegate*<ulong, void> SplineMesh_Rebuild;
    private static delegate*<ulong, float> SplineInstancer_GetSpacing;
    private static delegate*<ulong, float, void> SplineInstancer_SetSpacing;
    private static delegate*<ulong, int> SplineInstancer_GetCount;
    private static delegate*<ulong, int, void> SplineInstancer_SetCount;
    private static delegate*<ulong, int> SplineInstancer_GetActiveCount;
    private static delegate*<ulong, void> SplineInstancer_Rebuild;
    private static delegate*<uint, uint> NavMesh_IsBaked;
    private static delegate*<uint, int> NavMesh_GetTileCount;
    private static delegate*<uint, uint> NavMesh_Bake;
    private static delegate*<void> NavMesh_Clear;
    private static delegate*<uint, Vector3*, float, Vector3*, uint> NavMesh_SamplePosition;
    private static delegate*<uint, Vector3*, Vector3*, Vector3*, int, int> NavMesh_FindPath;
    private static delegate*<uint, Vector3*, Vector3*, Vector3*, Vector3*, float*, uint> NavMesh_Raycast;
    private static delegate*<uint, Vector3*, Vector3*, float, uint> NavMesh_AddBoxObstacle;
    private static delegate*<uint, Vector3*, float, float, uint> NavMesh_AddCylinderObstacle;
    private static delegate*<uint, uint, void> NavMesh_RemoveObstacle;
    private static delegate*<uint, uint> NavMesh_UpdateObstacles;
    private static delegate*<ulong, float> NavAgent_GetSpeed;
    private static delegate*<ulong, float, void> NavAgent_SetSpeed;
    private static delegate*<ulong, float> NavAgent_GetStoppingDistance;
    private static delegate*<ulong, float, void> NavAgent_SetStoppingDistance;
    private static delegate*<ulong, uint> NavAgent_GetEnabled;
    private static delegate*<ulong, uint, void> NavAgent_SetEnabled;
    private static delegate*<ulong, Vector3*, void> NavAgent_GetDesiredVelocity;
    private static delegate*<ulong, float> NavAgent_GetRemainingDistance;
    private static delegate*<ulong, uint> NavAgent_GetArrived;
    private static delegate*<ulong, uint> NavAgent_GetHasDestination;
    private static delegate*<ulong, Vector3*, void> NavAgent_SetDestination;
    private static delegate*<ulong, void> NavAgent_Stop;
    private static delegate*<ulong, Vector3*, void> NavAgent_Warp;
    // SimScheduler (GS1)
    private static delegate*<ulong> Sim_GetCurrentTick;
    private static delegate*<double> Sim_GetFixedDelta;
    private static delegate*<double> Sim_GetElapsedTime;
    private static delegate*<float> Sim_GetInterpolationAlpha;
    private static delegate*<uint> Sim_GetTickRate;
    private static delegate*<uint, void> Sim_SetTickRate;
    private static delegate*<float> Sim_GetTimeScale;
    private static delegate*<float, void> Sim_SetTimeScale;
    private static delegate*<uint> Sim_GetPaused;
    private static delegate*<uint, void> Sim_SetPaused;
    private static delegate*<void> Sim_StepOneTick;
    private static delegate*<ulong, byte, uint, void> Sim_SetTickPolicy;
    private static delegate*<ulong, void> Sim_RemoveEntity;
    private static delegate*<ulong, void> Sim_Sleep;
    private static delegate*<ulong, void> Sim_Wake;
    private static delegate*<ulong, uint> Sim_IsAwake;
#pragma warning restore CS0649

    internal static float GetUnitsPerMeter() => WorldUnits_PerMeter();

    internal static void LogInfo(string message)
    {
        using NativeString nativeMessage = new(message);
        Log_Info(nativeMessage);
    }

    internal static bool IsKeyDown(int keycode) => Input_IsKeyDown(keycode) != 0;

    internal static bool IsMouseButtonDown(int button) => Input_IsMouseButtonDown(button) != 0;

    internal static Vector2 GetMouseDelta()
    {
        Vector2 delta;
        Input_GetMouseDelta(&delta);
        return delta;
    }

    internal static float GetScrollDelta() => Input_GetScrollDelta();

    internal static int GetKeyState(int keycode, int gamepad) => Input_GetKeyState(keycode, gamepad);

    internal static Vector3 GetKeyValue(int keycode, int gamepad)
    {
        Vector3 value;
        Input_GetKeyValue(keycode, gamepad, &value);
        return value;
    }

    internal static int GetAnyKeyPressed() => Input_GetAnyKeyPressed();
    internal static bool IsGamepadConnected(int gamepad) => Input_IsGamepadConnected(gamepad) != 0;

    // The engine writes UTF-8 into a buffer of ours (its length first, then the bytes), as GetMetadata.
    private static string ReadText(System.Func<System.IntPtr, int, int> write)
    {
        int length = write(System.IntPtr.Zero, 0);
        if (length <= 0)
            return string.Empty;
        byte[] bytes = new byte[length];
        fixed (byte* buffer = bytes)
            length = write((System.IntPtr)buffer, bytes.Length);
        return length <= 0 ? string.Empty : Encoding.UTF8.GetString(bytes, 0, Math.Min(length, bytes.Length));
    }

    internal static string GetKeyName(int keycode, bool display) =>
        ReadText((buffer, capacity) => Input_GetKeyName(keycode, display ? 1u : 0u, (byte*)buffer, capacity));

    internal static int KeyFromName(string name)
    {
        using NativeString nativeName = new(name);
        return Input_KeyFromName(nativeName);
    }

    internal static ulong FindInputAction(string name)
    {
        using NativeString nativeName = new(name);
        return Input_FindAction(nativeName);
    }

    internal static InputActionValue GetInputActionState(ulong action)
    {
        InputActionValue value;
        Input_GetActionState(action, &value);
        return value;
    }

    internal static bool AddMappingContext(string name, int priority)
    {
        using NativeString nativeName = new(name);
        return Input_AddMappingContext(nativeName, priority) != 0;
    }

    internal static bool RemoveMappingContext(string name)
    {
        using NativeString nativeName = new(name);
        return Input_RemoveMappingContext(nativeName) != 0;
    }

    internal static bool HasMappingContext(string name)
    {
        using NativeString nativeName = new(name);
        return Input_HasMappingContext(nativeName) != 0;
    }

    internal static bool Rebind(string mappableName, int keycode)
    {
        using NativeString nativeName = new(mappableName);
        return Input_Rebind(nativeName, keycode) != 0;
    }

    internal static bool ResetBinding(string mappableName)
    {
        using NativeString nativeName = new(mappableName);
        return Input_ResetBinding(nativeName) != 0;
    }

    internal static void ResetAllBindings() => Input_ResetAllBindings();

    internal static int GetBoundKey(string mappableName, bool defaultKey)
    {
        using NativeString nativeName = new(mappableName);
        return Input_GetBoundKey(nativeName, defaultKey ? 1u : 0u);
    }

    internal static string FindBindingConflict(string mappableName, int keycode)
    {
        NativeString nativeName = new(mappableName);
        try
        {
            return ReadText((buffer, capacity) => Input_FindBindingConflict(nativeName, keycode, (byte*)buffer, capacity));
        }
        finally
        {
            nativeName.Dispose();
        }
    }

    internal static MappableKey[] GetMappableKeys()
    {
        string text = ReadText((buffer, capacity) => Input_GetMappableKeys((byte*)buffer, capacity));
        var keys = new System.Collections.Generic.List<MappableKey>();
        foreach (string line in text.Split('\n', System.StringSplitOptions.RemoveEmptyEntries))
        {
            string[] parts = line.Split('\t');
            if (parts.Length < 4)
                continue;
            keys.Add(new MappableKey(parts[0], parts[1], (KeyCode)int.Parse(parts[2]), (KeyCode)int.Parse(parts[3])));
        }
        return keys.ToArray();
    }

    // Game / GameSettings (script API 29): the project's description and the player's settings (PlayerSettings.h).
    [StructLayout(LayoutKind.Sequential)]
    internal struct ScriptPlayerSettings
    {
        public int WindowMode;     // 0 Windowed, 1 Borderless, 2 Fullscreen; -1 the project's (unresolved only)
        public uint Width;         // 0: the project's (unresolved only)
        public uint Height;
        public int VSync;          // 1 / 0; -1 the default (unresolved only)
        public float MasterVolume;
    }

    internal static string GetGameInfo(int what) => ReadText((buffer, capacity) => Game_GetInfo(what, (byte*)buffer, capacity));

    internal static ScriptPlayerSettings GetPlayerSettings(bool resolved)
    {
        ScriptPlayerSettings settings;
        Settings_Get(resolved ? 1u : 0u, &settings);
        return settings;
    }

    internal static void SetPlayerSettings(ScriptPlayerSettings settings) => Settings_Set(&settings);

    internal static string GetSettingsQuality(bool resolved) =>
        ReadText((buffer, capacity) => Settings_GetQuality(resolved ? 1u : 0u, (byte*)buffer, capacity));

    internal static void SetSettingsQuality(string quality)
    {
        using NativeString nativeQuality = new(quality);
        Settings_SetQuality(nativeQuality);
    }

    // null when the key is not set (the engine answers -1).
    internal static string? GetSettingsValue(string key)
    {
        NativeString nativeKey = new(key);
        try
        {
            int length = Settings_GetValue(nativeKey, null, 0);
            if (length < 0)
                return null;
            if (length == 0)
                return string.Empty;
            byte[] bytes = new byte[length];
            fixed (byte* buffer = bytes)
                length = Settings_GetValue(nativeKey, buffer, bytes.Length);
            return length < 0 ? null : Encoding.UTF8.GetString(bytes, 0, Math.Min(length, bytes.Length));
        }
        finally
        {
            nativeKey.Dispose();
        }
    }

    internal static void SetSettingsValue(string key, string value)
    {
        using NativeString nativeKey = new(key);
        using NativeString nativeValue = new(value);
        Settings_SetValue(nativeKey, nativeValue);
    }

    internal static bool DeleteSettingsValue(string key)
    {
        using NativeString nativeKey = new(key);
        return Settings_DeleteValue(nativeKey) != 0;
    }

    internal static string[] GetSettingsKeys() =>
        ReadText((buffer, capacity) => Settings_GetKeys((byte*)buffer, capacity)).Split('\n', System.StringSplitOptions.RemoveEmptyEntries);

    internal static void ApplySettings(bool audioOnly) => Settings_Apply(audioOnly ? 1u : 0u);
    internal static bool SaveSettings() => Settings_Save() != 0;
    internal static void ReloadSettings() => Settings_Reload();
    internal static void ResetSettings(bool values) => Settings_Reset(values ? 1u : 0u);

    internal static string[] GetQualityLevels() =>
        ReadText((buffer, capacity) => Settings_GetQualityLevels((byte*)buffer, capacity)).Split('\n', System.StringSplitOptions.RemoveEmptyEntries);

    // "1920x1080\n..." from the engine.
    internal static Resolution[] GetDisplayResolutions()
    {
        var resolutions = new System.Collections.Generic.List<Resolution>();
        foreach (string line in ReadText((buffer, capacity) => Display_GetResolutions((byte*)buffer, capacity)).Split('\n', System.StringSplitOptions.RemoveEmptyEntries))
        {
            string[] parts = line.Split('x');
            if (parts.Length == 2 && int.TryParse(parts[0], out int width) && int.TryParse(parts[1], out int height))
                resolutions.Add(new Resolution(width, height));
        }
        return resolutions.ToArray();
    }

    internal static void SetCursorLocked(bool locked) => Input_SetCursorLocked(locked ? 1u : 0u);
    internal static bool IsCursorLocked() => Input_IsCursorLocked() != 0;

    internal static Vector2 GetMousePosition()
    {
        Vector2 position;
        Input_GetMousePosition(&position);
        return position;
    }

    internal static bool IsMouseInView() => Input_IsMouseInView() != 0;

    internal static Vector2 CameraViewSize()
    {
        Vector2 size;
        Camera_GetViewSize(&size);
        return size;
    }

    internal static bool CameraScreenPointToRay(Vector2 position, out Vector3d origin, out Vector3 direction)
    {
        Vector3d o = default;
        Vector3 d = default;
        bool found = Camera_ScreenPointToRay(position.X, position.Y, &o, &d) != 0;
        origin = o;
        direction = d;
        return found;
    }

    internal static ulong InstantiatePrefab(string prefabPath, Vector3d position)
    {
        using NativeString nativePath = new(prefabPath);
        return Scene_Instantiate(nativePath, position.X, position.Y, position.Z);
    }

    internal static void DestroyEntity(ulong entityID) => Scene_Destroy(entityID);

    internal static int NetworkGetMode() => Network_GetMode();
    internal static uint NetworkGetLocalClientId() => Network_GetLocalClientId();
    internal static bool NetworkIsDedicatedServer() => Network_IsDedicatedServer() != 0;
    internal static uint NetworkGetOwner(ulong entityID) => Network_GetOwner(entityID);
    internal static bool NetworkSetOwner(ulong entityID, uint owner) => Network_SetOwner(entityID, owner) != 0;
    internal static int NetworkGetDormancy(ulong entityID) => Network_GetDormancy(entityID);
    internal static bool NetworkSetDormancy(ulong entityID, int dormancy) => Network_SetDormancy(entityID, dormancy) != 0;
    internal static bool NetworkFlushDormancy(ulong entityID) => Network_FlushDormancy(entityID) != 0;

    internal static ulong NetworkSpawn(string prefabPath, Vector3d position, uint owner)
    {
        using NativeString nativePath = new(prefabPath);
        return Network_Spawn(nativePath, position.X, position.Y, position.Z, owner);
    }

    internal static void NetworkSendRpc(ulong entityID, string className, int kind, int method, bool reliable, bool skipOwner, ReadOnlySpan<byte> arguments)
    {
        using NativeString nativeClass = new(className);
        fixed (byte* data = arguments)
            Network_SendRpc(entityID, nativeClass, kind, method, reliable ? 1u : 0u, skipOwner ? 1u : 0u, data, arguments.Length);
    }

    internal static double NetworkGetViewTick() => Network_GetViewTick();

    internal static bool NetworkRaycastLagCompensated(uint client, double viewTick, Vector3d origin, Vector3 direction, float maxDistance,
                                                      out RaycastHit hit, out double rewoundMs)
    {
        RaycastHit result = default;
        double rewound = 0.0;
        bool found = Network_RaycastLagCompensated(client, viewTick, origin.X, origin.Y, origin.Z, direction.X, direction.Y, direction.Z, maxDistance,
                                                   &result, &rewound) != 0;
        hit = result;
        rewoundMs = rewound;
        return found;
    }

    internal static bool GetEntityActive(ulong entityID) => Entity_GetActive(entityID) != 0;
    internal static bool GetEntityActiveInHierarchy(ulong entityID) => Entity_GetActiveInHierarchy(entityID) != 0;
    internal static void SetEntityActive(ulong entityID, bool active) => Entity_SetActive(entityID, active ? 1u : 0u);

    internal static bool LoadLevel(string scenePath)
    {
        using NativeString nativePath = new(scenePath);
        return Scene_LoadLevel(nativePath) != 0;
    }

    internal static void UnloadLevel(string scenePath)
    {
        using NativeString nativePath = new(scenePath);
        Scene_UnloadLevel(nativePath);
    }

    internal static int GetLevelState(string scenePath)
    {
        using NativeString nativePath = new(scenePath);
        return Scene_GetLevelState(nativePath);
    }

    internal static bool IsWorldStreamingCompleted(Vector3d position, float range, int state) =>
        Scene_IsWorldStreamingCompleted(position.X, position.Y, position.Z, range, state) != 0;

    internal static WorldStreamingStats GetWorldStreamingStats()
    {
        WorldStreamingStats stats;
        Scene_GetWorldStreamingStats(&stats);
        return stats;
    }

    internal static MemoryStats GetMemoryStats()
    {
        MemoryStats stats;
        Diagnostics_GetMemoryStats(&stats);
        return stats;
    }

    internal static ulong CreateEntity(string name, Vector3d position)
    {
        using NativeString nativeName = new(name);
        return Scene_CreateEntity(nativeName, position.X, position.Y, position.Z);
    }

    internal static ulong CreateMesh() => Mesh_Create();

    internal static void DestroyMesh(ulong mesh) => Mesh_Destroy(mesh);

    internal static bool SetMeshData(ulong mesh, ReadOnlySpan<Vector3> positions, ReadOnlySpan<uint> indices, ReadOnlySpan<Vector3> normals,
                                     ReadOnlySpan<Vector2> uvs)
    {
        fixed (Vector3* positionData = positions)
        fixed (uint* indexData = indices)
        fixed (Vector3* normalData = normals)
        fixed (Vector2* uvData = uvs)
        {
            return Mesh_SetData(mesh, positionData, positions.Length, indexData, indices.Length, normalData, normals.Length, uvData, uvs.Length) != 0;
        }
    }

    internal static void ClearMesh(ulong mesh) => Mesh_Clear(mesh);

    internal static uint CreateInstanceBatch(ulong templateEntityID, ulong ownerEntityID) => InstanceBatch_Create(templateEntityID, ownerEntityID);
    internal static uint CreateInstanceBatchFromPrefab(string prefabPath, ulong ownerEntityID)
    {
        using NativeString nativePath = new(prefabPath);
        return InstanceBatch_CreateFromPrefab(nativePath, ownerEntityID);
    }
    internal static void DestroyInstanceBatch(uint batch) => InstanceBatch_Destroy(batch);
    internal static int GetInstanceBatchCount(uint batch) => InstanceBatch_GetCount(batch);

    internal static bool SetInstanceBatchTransforms(uint batch, ReadOnlySpan<Vector3d> positions, ReadOnlySpan<Vector3> rotations)
    {
        fixed (Vector3d* positionData = positions)
        fixed (Vector3* rotationData = rotations)
        {
            return InstanceBatch_SetTransforms(batch, positionData, rotationData, positions.Length, rotations.Length) != 0;
        }
    }

    internal static void SetMeshColor(ulong mesh, float r, float g, float b, float a, float metallic, float roughness, Vector3 emissive) =>
        Mesh_SetColor(mesh, r, g, b, a, metallic, roughness, emissive.X, emissive.Y, emissive.Z);

    internal static bool SetMeshMaterial(ulong mesh, string materialPath)
    {
        using NativeString nativePath = new(materialPath);
        return Mesh_SetMaterial(mesh, nativePath) != 0;
    }

    internal static void SetEntityMesh(ulong entityID, ulong mesh) => Entity_SetMesh(entityID, mesh);

    internal static void SetEntityMeshCollider(ulong entityID, ulong mesh, float friction, float restitution) =>
        Entity_SetMeshCollider(entityID, mesh, friction, restitution);

    internal static float VoxelSize() => Voxel_GetVoxelSize();

    internal static ulong VoxelApply(in VoxelBrush brush)
    {
        using NativeString material = new(brush.Material ?? string.Empty);
        return Voxel_Apply((int)brush.Shape, (int)brush.Operation, brush.Center.X, brush.Center.Y, brush.Center.Z, brush.Size.X, brush.Size.Y,
                           brush.Size.Z, material, brush.Noise, brush.Seed);
    }

    internal static uint VoxelLastRemoved(string material)
    {
        using NativeString name = new(material ?? string.Empty);
        return Voxel_LastRemoved(name);
    }

    internal static bool VoxelRaycast(Vector3d origin, Vector3 direction, float maxDistance, out VoxelHit hit)
    {
        VoxelHit result = default;
        bool found = Voxel_Raycast(origin.X, origin.Y, origin.Z, direction.X, direction.Y, direction.Z, maxDistance, &result) != 0;
        hit = result;
        return found;
    }

    internal static uint VoxelMaterialAt(Vector3d point) => Voxel_GetMaterialAt(point.X, point.Y, point.Z);

    // The engine writes the name as UTF-8 into a buffer of ours (as GetMetadata).
    internal static string VoxelMaterialName(uint material)
    {
        int length = Voxel_GetMaterialName(material, null, 0);
        if (length <= 0)
            return string.Empty;
        byte[] bytes = new byte[length];
        fixed (byte* buffer = bytes)
            length = Voxel_GetMaterialName(material, buffer, bytes.Length);
        return length <= 0 ? string.Empty : Encoding.UTF8.GetString(bytes, 0, Math.Min(length, bytes.Length));
    }

    internal static bool Raycast(Vector3d origin, Vector3 direction, float maxDistance, out RaycastHit hit)
    {
        RaycastHit result = default;
        bool found = Physics_Raycast(origin.X, origin.Y, origin.Z, direction.X, direction.Y, direction.Z, maxDistance, &result) != 0;
        hit = result;
        return found;
    }

    internal static void SetRigidBodyVelocity(ulong entityID, Vector3 velocity) =>
        RigidBody_SetLinearVelocity(entityID, velocity.X, velocity.Y, velocity.Z);

    internal static void AddRigidBodyForce(ulong entityID, Vector3 force) =>
        RigidBody_AddForce(entityID, force.X, force.Y, force.Z);

    internal static void AddRigidBodyImpulse(ulong entityID, Vector3 impulse) =>
        RigidBody_AddImpulse(entityID, impulse.X, impulse.Y, impulse.Z);

    internal static Vector3 GetRigidBodyVelocity(ulong entityID)
    {
        Vector3 value = default;
        RigidBody_GetLinearVelocity(entityID, &value);
        return value;
    }

    internal static ulong FindEntityByName(string name)
    {
        using NativeString nativeName = new(name);
        return Entity_FindByName(nativeName);
    }

    internal static ulong FindChild(ulong entityID, string path)
    {
        using NativeString nativePath = new(path);
        return Entity_FindChild(entityID, nativePath);
    }

    internal static bool HasComponent(ulong entityID, ComponentType type) =>
        Entity_HasComponent(entityID, (int)type) != 0;

    internal static void SetAnimatorFloat(ulong entityID, string name, float value)
    {
        using NativeString nativeName = new(name);
        Animator_SetFloat(entityID, nativeName, value);
    }

    internal static float GetAnimatorFloat(ulong entityID, string name)
    {
        using NativeString nativeName = new(name);
        return Animator_GetFloat(entityID, nativeName);
    }

    internal static void SetAnimatorBool(ulong entityID, string name, bool value)
    {
        using NativeString nativeName = new(name);
        Animator_SetBool(entityID, nativeName, value ? 1u : 0u);
    }

    internal static bool GetAnimatorBool(ulong entityID, string name)
    {
        using NativeString nativeName = new(name);
        return Animator_GetBool(entityID, nativeName) != 0;
    }

    internal static void SetAnimatorIKTarget(ulong entityID, string name, Vector3d position, float weight)
    {
        using NativeString nativeName = new(name);
        Animator_SetIKTarget(entityID, nativeName, position.X, position.Y, position.Z, weight);
    }

    internal static void ClearAnimatorIKTarget(ulong entityID, string name)
    {
        using NativeString nativeName = new(name);
        Animator_ClearIKTarget(entityID, nativeName);
    }

    internal static bool PlayAnimatorMontage(ulong entityID, string clipPath, string slot, float blendIn, float blendOut, float rate)
    {
        using NativeString nativePath = new(clipPath);
        using NativeString nativeSlot = new(slot);
        return Animator_PlayMontage(entityID, nativePath, nativeSlot, blendIn, blendOut, rate) != 0;
    }

    internal static void StopAnimatorMontage(ulong entityID, string slot, float blendOut)
    {
        using NativeString nativeSlot = new(slot);
        Animator_StopMontage(entityID, nativeSlot, blendOut);
    }

    internal static bool IsAnimatorMontagePlaying(ulong entityID, string slot)
    {
        using NativeString nativeSlot = new(slot);
        return Animator_IsMontagePlaying(entityID, nativeSlot) != 0;
    }

    internal static void SetMorphWeight(ulong entityID, string target, float weight)
    {
        using NativeString nativeTarget = new(target);
        Mesh_SetMorphWeight(entityID, nativeTarget, weight);
    }

    internal static float GetMorphWeight(ulong entityID, string target)
    {
        using NativeString nativeTarget = new(target);
        return Mesh_GetMorphWeight(entityID, nativeTarget);
    }

    // An empty target clears them all.
    internal static void ClearMorphWeight(ulong entityID, string target)
    {
        using NativeString nativeTarget = new(target);
        Mesh_ClearMorphWeight(entityID, nativeTarget);
    }

    // A material graph parameter on the entity (MaterialComponent::GraphParameters); slot < 0: every slot.
    internal static void SetGraphParameter(ulong entityID, string name, float x, float y, float z, float w, int slot)
    {
        using NativeString nativeName = new(name);
        Mesh_SetGraphParameter(entityID, nativeName, x, y, z, w, slot);
    }

    internal static void SetGraphTexture(ulong entityID, string name, string texturePath, int slot)
    {
        using NativeString nativeName = new(name);
        using NativeString nativeTexture = new(texturePath ?? string.Empty);
        Mesh_SetGraphTexture(entityID, nativeName, nativeTexture, slot);
    }

    // False when neither the entity nor its slot material has the parameter (or the graph is not built yet).
    internal static bool GetGraphParameter(ulong entityID, string name, int slot, out float x, out float y, out float z, out float w)
    {
        using NativeString nativeName = new(name);
        float* value = stackalloc float[4];
        bool found = Mesh_GetGraphParameter(entityID, nativeName, slot, value) != 0;
        x = value[0]; y = value[1]; z = value[2]; w = value[3];
        return found;
    }

    // An empty name clears them all.
    internal static void ClearGraphParameter(ulong entityID, string name, int slot)
    {
        using NativeString nativeName = new(name);
        Mesh_ClearGraphParameter(entityID, nativeName, slot);
    }

    // The engine writes the value as UTF-8 into a buffer of ours (no string crosses back): its length first, then the bytes.
    internal static string? GetMetadata(ulong entityID, string key)
    {
        using NativeString nativeKey = new(key);
        int length = Entity_GetMetadata(entityID, nativeKey, null, 0);
        if (length <= 0)
            return length < 0 ? null : string.Empty;
        byte[] bytes = new byte[length];
        fixed (byte* buffer = bytes)
            length = Entity_GetMetadata(entityID, nativeKey, buffer, bytes.Length);
        return length < 0 ? null : Encoding.UTF8.GetString(bytes, 0, Math.Min(length, bytes.Length));
    }

    internal static void SetMetadata(ulong entityID, string key, string value)
    {
        using NativeString nativeKey = new(key);
        using NativeString nativeValue = new(value);
        Entity_SetMetadata(entityID, nativeKey, nativeValue);
    }

    internal static bool RemoveMetadata(ulong entityID, string key)
    {
        using NativeString nativeKey = new(key);
        return Entity_RemoveMetadata(entityID, nativeKey) != 0;
    }

    internal static bool SetMaterialVariant(ulong entityID, string variant)
    {
        using NativeString nativeVariant = new(variant);
        return Entity_SetMaterialVariant(entityID, nativeVariant) != 0;
    }

    internal static bool SetMaterialVariantIndex(ulong entityID, int index) => Entity_SetMaterialVariantIndex(entityID, index) != 0;

    internal static int GetMaterialVariantCount(ulong entityID) => Entity_GetMaterialVariantCount(entityID);

    internal static int GetMaterialVariantIndex(ulong entityID) => Entity_GetMaterialVariantIndex(entityID);

    internal static void PlayTimeline(ulong entityID, bool fromStart) => Timeline_Play(entityID, fromStart ? 1u : 0u);

    internal static void StopTimeline(ulong entityID) => Timeline_Stop(entityID);

    internal static bool IsTimelinePlaying(ulong entityID) => Timeline_IsPlaying(entityID) != 0;

    internal static float GetTimelineTime(ulong entityID) => Timeline_GetTime(entityID);

    internal static void SetTimelineTime(ulong entityID, float time) => Timeline_SetTime(entityID, time);

    internal static void SetTimelineSpeed(ulong entityID, float speed) => Timeline_SetSpeed(entityID, speed);

    internal static void PlayParticles(ulong entityID, bool restart) => Particles_Play(entityID, restart ? 1u : 0u);

    internal static void StopParticles(ulong entityID) => Particles_Stop(entityID);

    internal static void EmitParticles(ulong entityID, int count) => Particles_Emit(entityID, count);

    internal static bool IsEmittingParticles(ulong entityID) => Particles_IsEmitting(entityID) != 0;

    internal static int GetParticleCount(ulong entityID) => Particles_GetCount(entityID);

    internal static void PlayVfx(ulong entityID, bool restart) => Vfx_Play(entityID, restart ? 1u : 0u);
    internal static void StopVfx(ulong entityID) => Vfx_Stop(entityID);
    internal static bool IsVfxPlaying(ulong entityID) => Vfx_IsPlaying(entityID) != 0;
    internal static float GetVfxScale(ulong entityID) => Vfx_GetScale(entityID);
    internal static void SetVfxScale(ulong entityID, float scale) => Vfx_SetScale(entityID, scale);
    internal static void SetVfxColorTint(ulong entityID, float r, float g, float b, float a) => Vfx_SetColorTint(entityID, r, g, b, a);

    internal static void SetVfxFloat(ulong entityID, string name, float value)
    {
        using NativeString nativeName = new(name);
        Vfx_SetFloat(entityID, nativeName, value);
    }

    internal static void SetVfxVec3(ulong entityID, string name, Vector3 value)
    {
        using NativeString nativeName = new(name);
        Vfx_SetVec3(entityID, nativeName, value.X, value.Y, value.Z);
    }

    internal static void SetVfxColor(ulong entityID, string name, float r, float g, float b, float a)
    {
        using NativeString nativeName = new(name);
        Vfx_SetColor(entityID, nativeName, r, g, b, a);
    }

    internal static ulong SpawnVfx(string assetPath, Vector3d position, float scale)
    {
        using NativeString nativePath = new(assetPath);
        return Vfx_Spawn(nativePath, position.X, position.Y, position.Z, scale);
    }

    internal static void PlayOneShot(string clipPath, Vector3d position, float volume, bool spatial, string bus)
    {
        using NativeString nativePath = new(clipPath);
        using NativeString nativeBus = new(bus);
        Audio_PlayOneShot(nativePath, position.X, position.Y, position.Z, volume, spatial ? 1u : 0u, nativeBus);
    }

    internal static void SetBusVolume(string bus, float volume)
    {
        using NativeString nativeBus = new(bus);
        Audio_SetBusVolume(nativeBus, volume);
    }

    internal static float GetBusVolume(string bus)
    {
        using NativeString nativeBus = new(bus);
        return Audio_GetBusVolume(nativeBus);
    }

    internal static void SetHeadphones(bool headphones) => Audio_SetHeadphones(headphones ? 1u : 0u);

    internal static bool GetHeadphones() => Audio_GetHeadphones() != 0;

    internal static bool SetSnapshot(string name, float seconds)
    {
        using NativeString nativeName = new(name);
        return Audio_SetSnapshot(nativeName, seconds) != 0;
    }

    internal static void PlayAudioSource(ulong entityID) => AudioSource_Play(entityID);

    internal static void StopAudioSource(ulong entityID, float fadeOut) => AudioSource_Stop(entityID, fadeOut);

    internal static bool IsAudioSourcePlaying(ulong entityID) => AudioSource_IsPlaying(entityID) != 0;

    // field: 0 volume, 1 pitch, 2 loop (0 / 1)
    internal static float GetAudioSourceFloat(ulong entityID, int field) => AudioSource_GetFloat(entityID, field);

    internal static void SetAudioSourceFloat(ulong entityID, int field, float value) => AudioSource_SetFloat(entityID, field, value);

    internal static bool SetAudioSourceSound(ulong entityID, string soundPath)
    {
        using NativeString nativePath = new(soundPath);
        return AudioSource_SetSound(entityID, nativePath) != 0;
    }

    // type: 0 float, 1 int, 2 bool
    internal static void SetAudioSourceParameter(ulong entityID, string name, float value, int type)
    {
        using NativeString nativeName = new(name);
        AudioSource_SetParameter(entityID, nativeName, value, type);
    }

    internal static void FireAudioSourceParameter(ulong entityID, string name)
    {
        using NativeString nativeName = new(name);
        AudioSource_FireParameter(entityID, nativeName);
    }

    internal static void SetCharacterMoveVelocity(ulong entityID, Vector3 velocity) =>
        Character_SetMoveVelocity(entityID, velocity.X, velocity.Y, velocity.Z);

    internal static void CharacterJump(ulong entityID, float speed) => Character_Jump(entityID, speed);

    internal static bool IsCharacterGrounded(ulong entityID) => Character_IsGrounded(entityID) != 0;

    internal static Vector3 GetCharacterVelocity(ulong entityID)
    {
        Vector3 velocity;
        Character_GetVelocity(entityID, &velocity);
        return velocity;
    }

    internal static Transform GetLocalTransform(ulong entityID)
    {
        Transform value = default;
        Transform_GetLocal(entityID, &value);
        return value;
    }

    internal static void SetLocalTransform(ulong entityID, Transform value) =>
        Transform_SetLocal(entityID, &value);

    internal static Transform GetWorldTransform(ulong entityID)
    {
        Transform value = default;
        Transform_GetWorld(entityID, &value);
        return value;
    }

    internal static void SetWorldTransform(ulong entityID, Transform value) =>
        Transform_SetWorld(entityID, &value);

    // -------------------------------------------------------------------------
    // VoxelWorld.EditFilter / EditApplied: the engine calls this for a client's brush on the server (DotNetBackend DispatchVoxelEdit).
    // -------------------------------------------------------------------------
    [UnmanagedCallersOnly]
    private static int DispatchVoxelEdit(VoxelEditNative* edit, byte* material, int materialLength, byte* reason, int capacity)
    {
        try
        {
            string name = material != null && materialLength > 0 ? Encoding.UTF8.GetString(material, materialLength) : string.Empty;
            string? answer = VoxelWorld.DispatchEdit(*edit, name);
            if (string.IsNullOrEmpty(answer))
                return 0;
            byte[] bytes = Encoding.UTF8.GetBytes(answer);
            int length = Math.Min(bytes.Length, capacity);
            for (int i = 0; i < length; ++i)
                reason[i] = bytes[i];
            return Math.Max(length, 1);
        }
        catch (Exception e)
        {
            Log.Info($"VoxelWorld.EditFilter / EditApplied threw: {e.Message}");
            const string refused = "the game's edit rules failed";
            int length = Math.Min(refused.Length, capacity);
            for (int i = 0; i < length; ++i)
                reason[i] = (byte)refused[i];
            return edit->Phase == 0 ? Math.Max(length, 1) : 0;
        }
    }

    internal static void RegisterVoxelEditDispatcher()
    {
        if (Voxel_SetEditDispatcher == null)
            return;
        delegate* unmanaged<VoxelEditNative*, byte*, int, byte*, int, int> fn = &DispatchVoxelEdit;
        Voxel_SetEditDispatcher((IntPtr)fn);
    }

    // -------------------------------------------------------------------------
    // NoxUI Game UI (MVVM DataContext, Commands, Imperative DOM & Storyboards)
    // -------------------------------------------------------------------------
    private static bool _uiDispatcherRegistered;

    [UnmanagedCallersOnly]
    private static void DispatchUICallback(ulong callbackId, byte* utf8Param, int paramLen)
    {
        string param = (utf8Param != null && paramLen > 0) ? Encoding.UTF8.GetString(utf8Param, paramLen) : string.Empty;
        UIDocumentComponent.InvokeManagedCallback(callbackId, param);
    }

    private static void EnsureUIDispatcher()
    {
        if (_uiDispatcherRegistered || UI_SetCallbackDispatcher == null)
            return;
        delegate* unmanaged<ulong, byte*, int, void> fn = &DispatchUICallback;
        UI_SetCallbackDispatcher((IntPtr)fn);
        _uiDispatcherRegistered = true;
    }

    internal static bool GetUIVisible(ulong entityID) => UI_GetVisible(entityID) != 0;
    internal static void SetUIVisible(ulong entityID, bool visible) => UI_SetVisible(entityID, visible ? 1u : 0u);
    internal static int GetUISortOrder(ulong entityID) => UI_GetSortOrder(entityID);
    internal static void SetUISortOrder(ulong entityID, int sortOrder) => UI_SetSortOrder(entityID, sortOrder);
    internal static bool GetUIInteractable(ulong entityID) => UI_GetInteractable(entityID) != 0;
    internal static void SetUIInteractable(ulong entityID, bool interactable) => UI_SetInteractable(entityID, interactable ? 1u : 0u);

    internal static bool LoadUIDocument(ulong entityID, string assetPath)
    {
        using NativeString nativePath = new(assetPath);
        return UI_LoadDocument(entityID, nativePath) != 0;
    }

    internal static void UnloadUIDocument(ulong entityID) => UI_UnloadDocument(entityID);

    internal static void SetUIBinding(ulong entityID, string key, string value)
    {
        using NativeString nativeKey = new(key);
        using NativeString nativeVal = new(value);
        UI_SetBinding(entityID, nativeKey, nativeVal);
    }

    internal static string GetUIBinding(ulong entityID, string key)
    {
        using NativeString nativeKey = new(key);
        int needed = UI_GetBinding(entityID, nativeKey, null, 0);
        if (needed <= 0)
            return string.Empty;
        byte[] buffer = new byte[needed];
        fixed (byte* ptr = buffer)
        {
            int written = UI_GetBinding(entityID, nativeKey, ptr, buffer.Length);
            return written > 0 ? Encoding.UTF8.GetString(buffer, 0, Math.Min(written, buffer.Length)) : string.Empty;
        }
    }

    internal static void BindUICommand(ulong entityID, string commandName, ulong callbackId)
    {
        EnsureUIDispatcher();
        using NativeString nativeCmd = new(commandName);
        UI_BindCommand(entityID, nativeCmd, callbackId);
    }

    internal static void BindUIClick(ulong entityID, string elementName, ulong callbackId)
    {
        EnsureUIDispatcher();
        using NativeString nativeEl = new(elementName);
        UI_OnClick(entityID, nativeEl, callbackId);
    }

    internal static bool SetUIText(ulong entityID, string elementName, string text)
    {
        using NativeString nativeEl = new(elementName);
        using NativeString nativeText = new(text);
        return UI_SetText(entityID, nativeEl, nativeText) != 0;
    }

    internal static bool SetUIElementVisible(ulong entityID, string elementName, bool visible)
    {
        using NativeString nativeEl = new(elementName);
        return UI_SetElementVisible(entityID, nativeEl, visible ? 1u : 0u) != 0;
    }

    internal static bool SetUIOpacity(ulong entityID, string elementName, float opacity)
    {
        using NativeString nativeEl = new(elementName);
        return UI_SetOpacity(entityID, nativeEl, opacity) != 0;
    }

    internal static bool SetUIProgress(ulong entityID, string elementName, float value)
    {
        using NativeString nativeEl = new(elementName);
        return UI_SetProgress(entityID, nativeEl, value) != 0;
    }

    internal static bool PlayUIStoryboard(ulong entityID, string storyboardName, bool restart)
    {
        using NativeString nativeSb = new(storyboardName);
        return UI_PlayStoryboard(entityID, nativeSb, restart ? 1u : 0u) != 0;
    }

    internal static bool StopUIStoryboard(ulong entityID, string storyboardName)
    {
        using NativeString nativeSb = new(storyboardName);
        return UI_StopStoryboard(entityID, nativeSb) != 0;
    }

    internal static ulong FindPrimaryUIScreen() => UI_FindPrimaryScreen();

    // SplineComponent
    internal static double SplineGetLength(ulong entityID) => Spline_GetLength(entityID);
    internal static int SplineGetKnotCount(ulong entityID) => Spline_GetKnotCount(entityID);
    internal static bool SplineGetClosed(ulong entityID) => Spline_GetClosed(entityID) != 0;
    internal static void SplineSetClosed(ulong entityID, bool closed) => Spline_SetClosed(entityID, closed ? 1u : 0u);
    internal static SplineFrame SplineEvaluateFrame(ulong entityID, double distance, bool worldSpace)
    {
        SplineFrame frame;
        Spline_EvaluateFrame(entityID, distance, worldSpace ? 1u : 0u, &frame);
        return frame;
    }
    internal static float SplineEvaluateCurvature(ulong entityID, double distance) => Spline_EvaluateCurvature(entityID, distance);
    internal static float SplineEvaluateSlope(ulong entityID, double distance) => Spline_EvaluateSlope(entityID, distance);
    internal static double SplineFindClosestDistance(ulong entityID, Vector3d worldPos) =>
        Spline_FindClosestDistance(entityID, worldPos.X, worldPos.Y, worldPos.Z);
    internal static int SplineAddKnot(ulong entityID, Vector3d localPos, int mode) =>
        Spline_AddKnot(entityID, localPos.X, localPos.Y, localPos.Z, mode);
    internal static void SplineSetKnotPosition(ulong entityID, int index, Vector3d localPos) =>
        Spline_SetKnotPosition(entityID, index, localPos.X, localPos.Y, localPos.Z);
    internal static void SplineRemoveKnot(ulong entityID, int index) => Spline_RemoveKnot(entityID, index);
    internal static void SplineClear(ulong entityID) => Spline_Clear(entityID);

    // SplineGraphComponent
    internal static int SplineGraphGetNodeCount(ulong entityID) => SplineGraph_GetNodeCount(entityID);
    internal static int SplineGraphGetEdgeCount(ulong entityID) => SplineGraph_GetEdgeCount(entityID);
    internal static void SplineGraphClear(ulong entityID) => SplineGraph_Clear(entityID);
    internal static ulong SplineGraphAddNode(ulong entityID, Vector3d pos, Vector3 axis, ulong tags, ulong ownerEntity) =>
        SplineGraph_AddNode(entityID, pos.X, pos.Y, pos.Z, axis.X, axis.Y, axis.Z, tags, ownerEntity);
    internal static bool SplineGraphRemoveNode(ulong entityID, ulong nodeHandle, bool removeIncident) =>
        SplineGraph_RemoveNode(entityID, nodeHandle, removeIncident ? 1u : 0u) != 0;
    internal static ulong SplineGraphConnectLine(ulong entityID, ulong nodeA, ulong nodeB, int dir, ulong tags, float costMult, ulong ownerEntity) =>
        SplineGraph_ConnectLine(entityID, nodeA, nodeB, dir, tags, costMult, ownerEntity);
    internal static ulong SplineGraphConnectSmooth(ulong entityID, ulong nodeA, Vector3 dirA, ulong nodeB, Vector3 dirB, int dir, ulong tags, float costMult, ulong ownerEntity) =>
        SplineGraph_ConnectSmooth(entityID, nodeA, dirA.X, dirA.Y, dirA.Z, nodeB, dirB.X, dirB.Y, dirB.Z, dir, tags, costMult, ownerEntity);
    internal static SplineGraphSplitResult SplineGraphSplitEdge(ulong entityID, ulong edgeHandle, double distance)
    {
        SplineGraphSplitResult res;
        SplineGraph_SplitEdge(entityID, edgeHandle, distance, &res);
        return res;
    }
    internal static ulong SplineGraphMergePassThroughNode(ulong entityID, ulong nodeHandle) =>
        SplineGraph_MergePassThroughNode(entityID, nodeHandle);
    internal static bool SplineGraphRemoveEdge(ulong entityID, ulong edgeHandle, bool pruneOrphans) =>
        SplineGraph_RemoveEdge(entityID, edgeHandle, pruneOrphans ? 1u : 0u) != 0;
    internal static double SplineGraphGetEdgeLength(ulong entityID, ulong edgeHandle) =>
        SplineGraph_GetEdgeLength(entityID, edgeHandle);
    internal static bool SplineGraphSetEdgeBlocked(ulong entityID, ulong edgeHandle, bool blocked) =>
        SplineGraph_SetEdgeBlocked(entityID, edgeHandle, blocked ? 1u : 0u) != 0;
    internal static bool SplineGraphSetEdgeCost(ulong entityID, ulong edgeHandle, float cost) =>
        SplineGraph_SetEdgeCost(entityID, edgeHandle, cost) != 0;
    internal static bool SplineGraphSetTransitionAllowed(ulong entityID, ulong nodeHandle, ulong fromEdge, ulong toEdge, bool allowed) =>
        SplineGraph_SetTransitionAllowed(entityID, nodeHandle, fromEdge, toEdge, allowed ? 1u : 0u) != 0;
    internal static bool SplineGraphIsTransitionAllowed(ulong entityID, ulong nodeHandle, ulong fromEdge, ulong toEdge) =>
        SplineGraph_IsTransitionAllowed(entityID, nodeHandle, fromEdge, toEdge) != 0;
    internal static ulong SplineGraphFindNearestNode(ulong entityID, Vector3d pos, double maxRadius, ulong requiredTags) =>
        SplineGraph_FindNearestNode(entityID, pos.X, pos.Y, pos.Z, maxRadius, requiredTags);
    internal static SplineGraphNearestPoint SplineGraphFindNearestPoint(ulong entityID, Vector3d pos, double maxRadius, ulong requiredTags)
    {
        SplineGraphNearestPoint hit;
        SplineGraph_FindNearestPoint(entityID, pos.X, pos.Y, pos.Z, maxRadius, requiredTags, &hit);
        return hit;
    }
    internal static SplineGraphRouteStep[] SplineGraphFindPath(ulong entityID, ulong startEdge, bool startFwd, ulong goalEdge, bool goalFwd, ulong reqTags, ulong forbTags)
    {
        int count = SplineGraph_FindPath(entityID, startEdge, startFwd ? 1u : 0u, goalEdge, goalFwd ? 1u : 0u, reqTags, forbTags, null, 0);
        if (count <= 0)
            return Array.Empty<SplineGraphRouteStep>();
        var steps = new SplineGraphRouteStep[count];
        fixed (SplineGraphRouteStep* ptr = steps)
            SplineGraph_FindPath(entityID, startEdge, startFwd ? 1u : 0u, goalEdge, goalFwd ? 1u : 0u, reqTags, forbTags, ptr, count);
        return steps;
    }
    internal static double SplineGraphAdvanceCursor(ulong entityID, ref SplineGraphCursor cursor, double deltaDistance)
    {
        fixed (SplineGraphCursor* ptr = &cursor)
            return SplineGraph_AdvanceCursor(entityID, ptr, deltaDistance);
    }
    internal static SplineFrame SplineGraphEvaluateCursorFrame(ulong entityID, SplineGraphCursor cursor)
    {
        SplineFrame frame;
        SplineGraph_EvaluateCursorFrame(entityID, &cursor, &frame);
        return frame;
    }
    internal static void SplineGraphAddOccupancy(ulong entityID, ulong edgeHandle, double startDist, double endDist, ulong ownerId) =>
        SplineGraph_AddOccupancy(entityID, edgeHandle, startDist, endDist, ownerId);
    internal static void SplineGraphRemoveOccupancyOwner(ulong entityID, ulong ownerId) =>
        SplineGraph_RemoveOccupancyOwner(entityID, ownerId);
    internal static bool SplineGraphDistanceToNextOccupant(ulong entityID, SplineGraphCursor cursor, double maxLookahead, ulong ignoreOwnerId, out double gap, out ulong ownerId)
    {
        double g = 0.0;
        ulong o = 0;
        bool hit = SplineGraph_DistanceToNextOccupant(entityID, &cursor, maxLookahead, ignoreOwnerId, &g, &o) != 0;
        gap = g;
        ownerId = o;
        return hit;
    }
    internal static bool SplineGraphTryReserveNode(ulong entityID, ulong nodeHandle, ulong ownerId) =>
        SplineGraph_TryReserveNode(entityID, nodeHandle, ownerId) != 0;
    internal static void SplineGraphReleaseNode(ulong entityID, ulong nodeHandle, ulong ownerId) =>
        SplineGraph_ReleaseNode(entityID, nodeHandle, ownerId);

    // SplineFollowerComponent
    internal static ulong SplineFollowerGetSplineEntity(ulong entityID) => SplineFollower_GetSplineEntity(entityID);
    internal static void SplineFollowerSetSplineEntity(ulong entityID, ulong splineEntity) => SplineFollower_SetSplineEntity(entityID, splineEntity);
    internal static double SplineFollowerGetDistance(ulong entityID) => SplineFollower_GetDistance(entityID);
    internal static void SplineFollowerSetDistance(ulong entityID, double distance) => SplineFollower_SetDistance(entityID, distance);
    internal static float SplineFollowerGetSpeed(ulong entityID) => SplineFollower_GetSpeed(entityID);
    internal static void SplineFollowerSetSpeed(ulong entityID, float speed) => SplineFollower_SetSpeed(entityID, speed);
    internal static bool SplineFollowerGetPlaying(ulong entityID) => SplineFollower_GetPlaying(entityID) != 0;
    internal static void SplineFollowerSetPlaying(ulong entityID, bool playing) => SplineFollower_SetPlaying(entityID, playing ? 1u : 0u);
    internal static int SplineFollowerGetMode(ulong entityID) => SplineFollower_GetMode(entityID);
    internal static void SplineFollowerSetMode(ulong entityID, int mode) => SplineFollower_SetMode(entityID, mode);

    // SplineMeshComponent & SplineInstancerComponent
    internal static int SplineMeshGetProfile(ulong entityID) => SplineMesh_GetProfile(entityID);
    internal static void SplineMeshSetProfile(ulong entityID, int profile) => SplineMesh_SetProfile(entityID, profile);
    internal static float SplineMeshGetWidth(ulong entityID) => SplineMesh_GetWidth(entityID);
    internal static void SplineMeshSetWidth(ulong entityID, float width) => SplineMesh_SetWidth(entityID, width);
    internal static float SplineMeshGetHeight(ulong entityID) => SplineMesh_GetHeight(entityID);
    internal static void SplineMeshSetHeight(ulong entityID, float height) => SplineMesh_SetHeight(entityID, height);
    internal static bool SplineMeshGetGenerateCollision(ulong entityID) => SplineMesh_GetGenerateCollision(entityID) != 0;
    internal static void SplineMeshSetGenerateCollision(ulong entityID, bool value) => SplineMesh_SetGenerateCollision(entityID, value ? 1u : 0u);
    internal static void SplineMeshRebuild(ulong entityID) => SplineMesh_Rebuild(entityID);

    internal static float SplineInstancerGetSpacing(ulong entityID) => SplineInstancer_GetSpacing(entityID);
    internal static void SplineInstancerSetSpacing(ulong entityID, float spacing) => SplineInstancer_SetSpacing(entityID, spacing);
    internal static int SplineInstancerGetCount(ulong entityID) => SplineInstancer_GetCount(entityID);
    internal static void SplineInstancerSetCount(ulong entityID, int count) => SplineInstancer_SetCount(entityID, count);
    internal static int SplineInstancerGetActiveCount(ulong entityID) => SplineInstancer_GetActiveCount(entityID);
    internal static void SplineInstancerRebuild(ulong entityID) => SplineInstancer_Rebuild(entityID);

    // Navigation Mesh (NavMesh + NavAgentComponent)
    internal static bool NavMeshIsBaked(uint profile) => NavMesh_IsBaked(profile) != 0;
    internal static int NavMeshGetTileCount(uint profile) => NavMesh_GetTileCount(profile);
    internal static bool NavMeshBake(bool async) => NavMesh_Bake(async ? 1u : 0u) != 0;
    internal static void NavMeshClear() => NavMesh_Clear();
    internal static bool NavMeshSamplePosition(uint profile, Vector3 pos, float radius, out Vector3 nearest)
    {
        Vector3 n = default;
        bool ok = NavMesh_SamplePosition(profile, &pos, radius, &n) != 0;
        nearest = n;
        return ok;
    }
    internal static Vector3[] NavMeshFindPath(uint profile, Vector3 start, Vector3 end)
    {
        int count = NavMesh_FindPath(profile, &start, &end, null, 0);
        if (count <= 0)
            return Array.Empty<Vector3>();
        var pts = new Vector3[count];
        fixed (Vector3* ptr = pts)
            NavMesh_FindPath(profile, &start, &end, ptr, count);
        return pts;
    }
    internal static bool NavMeshRaycast(uint profile, Vector3 start, Vector3 end, out Vector3 hitPos, out Vector3 hitNorm, out float hitFraction)
    {
        Vector3 hp = default, hn = default;
        float hf = 1.0f;
        bool hit = NavMesh_Raycast(profile, &start, &end, &hp, &hn, &hf) != 0;
        hitPos = hp;
        hitNorm = hn;
        hitFraction = hf;
        return hit;
    }
    internal static uint NavMeshAddBoxObstacle(uint profile, Vector3 center, Vector3 halfExtents, float yawRad) =>
        NavMesh_AddBoxObstacle(profile, &center, &halfExtents, yawRad);
    internal static uint NavMeshAddCylinderObstacle(uint profile, Vector3 pos, float radius, float height) =>
        NavMesh_AddCylinderObstacle(profile, &pos, radius, height);
    internal static void NavMeshRemoveObstacle(uint profile, uint id) => NavMesh_RemoveObstacle(profile, id);
    internal static bool NavMeshUpdateObstacles(uint profile) => NavMesh_UpdateObstacles(profile) != 0;

    internal static float NavAgentGetSpeed(ulong entityID) => NavAgent_GetSpeed(entityID);
    internal static void NavAgentSetSpeed(ulong entityID, float speed) => NavAgent_SetSpeed(entityID, speed);
    internal static float NavAgentGetStoppingDistance(ulong entityID) => NavAgent_GetStoppingDistance(entityID);
    internal static void NavAgentSetStoppingDistance(ulong entityID, float dist) => NavAgent_SetStoppingDistance(entityID, dist);
    internal static bool NavAgentGetEnabled(ulong entityID) => NavAgent_GetEnabled(entityID) != 0;
    internal static void NavAgentSetEnabled(ulong entityID, bool enabled) => NavAgent_SetEnabled(entityID, enabled ? 1u : 0u);
    internal static Vector3 NavAgentGetDesiredVelocity(ulong entityID)
    {
        Vector3 v = default;
        NavAgent_GetDesiredVelocity(entityID, &v);
        return v;
    }
    internal static float NavAgentGetRemainingDistance(ulong entityID) => NavAgent_GetRemainingDistance(entityID);
    internal static bool NavAgentGetArrived(ulong entityID) => NavAgent_GetArrived(entityID) != 0;
    internal static bool NavAgentGetHasDestination(ulong entityID) => NavAgent_GetHasDestination(entityID) != 0;
    internal static void NavAgentSetDestination(ulong entityID, Vector3 dest) => NavAgent_SetDestination(entityID, &dest);
    internal static void NavAgentStop(ulong entityID) => NavAgent_Stop(entityID);
    internal static void NavAgentWarp(ulong entityID, Vector3 pos) => NavAgent_Warp(entityID, &pos);

    // SimScheduler (GS1)
    internal static ulong SimGetCurrentTick() => Sim_GetCurrentTick();
    internal static double SimGetFixedDelta() => Sim_GetFixedDelta();
    internal static double SimGetElapsedTime() => Sim_GetElapsedTime();
    internal static float SimGetInterpolationAlpha() => Sim_GetInterpolationAlpha();
    internal static uint SimGetTickRate() => Sim_GetTickRate();
    internal static void SimSetTickRate(uint hz) => Sim_SetTickRate(hz);
    internal static float SimGetTimeScale() => Sim_GetTimeScale();
    internal static void SimSetTimeScale(float scale) => Sim_SetTimeScale(scale);
    internal static bool SimGetPaused() => Sim_GetPaused() != 0;
    internal static void SimSetPaused(bool paused) => Sim_SetPaused(paused ? 1u : 0u);
    internal static void SimStepOneTick() => Sim_StepOneTick();
    internal static void SimSetTickPolicy(ulong entityID, byte policy, uint interval) => Sim_SetTickPolicy(entityID, policy, interval);
    internal static void SimRemoveEntity(ulong entityID) => Sim_RemoveEntity(entityID);
    internal static void SimSleep(ulong entityID) => Sim_Sleep(entityID);
    internal static void SimWake(ulong entityID) => Sim_Wake(entityID);
    internal static bool SimIsAwake(ulong entityID) => Sim_IsAwake(entityID) != 0;

    // Matches Coral::String without making the public Nox API depend on
    // Coral.Managed. The allocation lives only for the duration of the call.
    [StructLayout(LayoutKind.Explicit, Size = 16)]
    internal struct NativeString : IDisposable
    {
        [FieldOffset(0)] private IntPtr _data;
        [FieldOffset(8)] private uint _isDisposed;

        internal NativeString(string value)
        {
            _data = Marshal.StringToCoTaskMemAuto(value);
            _isDisposed = 0;
        }

        public void Dispose()
        {
            if (_isDisposed != 0)
                return;

            if (_data != IntPtr.Zero)
            {
                Marshal.FreeCoTaskMem(_data);
                _data = IntPtr.Zero;
            }

            _isDisposed = 1;
        }
    }
}

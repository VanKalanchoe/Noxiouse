namespace Nox;

/// <summary>
/// Many copies of one mesh drawn without an entity each (Unreal's Instanced Static Mesh, Unity's Graphics.RenderMeshInstanced,
/// Godot's MultiMesh): thousands of moving things (items on belts, bullets, crowds, grass) for one call a frame instead of one
/// entity and one transform each. The copies use a prefab's (or a template entity's) mesh, materials and scale; they draw, cast shadows, are
/// ray traced and can be picked (picking selects the owner entity) like any mesh, but have no components, no physics and no
/// scripts of their own.
/// <code>
/// var batch = InstanceBatch.FromPrefab("Prefabs/Items/Item_Iron.nprefab", Self);   // in OnCreate
/// batch.SetTransforms(positions, rotations);                                        // in OnUpdate, every frame they move
/// batch.Dispose();                                                                  // in OnDestroy
/// </code>
/// <para>Main thread only. A batch lives until <see cref="Dispose"/> or until Play stops.</para>
/// </summary>
public sealed class InstanceBatch : IDisposable
{
    public uint Handle { get; private set; }
    public bool IsValid => Handle != 0;

    /// <summary>Copies shown at the moment (the length of the last <see cref="SetTransforms"/>).</summary>
    public int Count => Handle != 0 ? InternalCalls.GetInstanceBatchCount(Handle) : 0;

    /// <summary>
    /// A batch drawing copies of <paramref name="template"/>'s mesh with its materials and scale (the template itself stays as it
    /// is: switch it off with <see cref="Entity.SetActive"/> when only the copies should show). <paramref name="owner"/>: what
    /// picking a copy in the editor selects. Not valid when the template has no Mesh component (the log says so).
    /// </summary>
    public InstanceBatch(Entity template, Entity owner = default) => Handle = InternalCalls.CreateInstanceBatch(template.ID, owner.ID);

    private InstanceBatch(uint handle) => Handle = handle;

    /// <summary>
    /// A batch of copies of a prefab's root (its path under the asset directory, e.g. "Prefabs/Items/Item_Iron.nprefab"): its mesh,
    /// materials and scale. No entity is left in the scene (nothing shows in the Hierarchy) and the prefab's scripts do not run.
    /// Not valid when there is no such prefab or its root has no Mesh component (the log says which).
    /// </summary>
    public static InstanceBatch FromPrefab(string prefabPath, Entity owner = default) =>
        new(InternalCalls.CreateInstanceBatchFromPrefab(prefabPath, owner.ID));

    /// <summary>
    /// The copies from now on: one per position (world position, as <see cref="TransformComponent.WorldPosition"/>), turned by the
    /// Euler angles in radians beside it (as <see cref="TransformComponent.WorldRotation"/>; leave <paramref name="rotations"/>
    /// empty for none). Fewer positions than before removes the rest. Call it in OnUpdate in the frames the copies move.
    /// A large batch appears over a few frames (16,384 new copies a frame).
    /// </summary>
    public bool SetTransforms(ReadOnlySpan<Vector3d> positions, ReadOnlySpan<Vector3> rotations = default) =>
        Handle != 0 && InternalCalls.SetInstanceBatchTransforms(Handle, positions, rotations);

    /// <summary>Removes the copies.</summary>
    public void Dispose()
    {
        if (Handle != 0)
            InternalCalls.DestroyInstanceBatch(Handle);
        Handle = 0;
    }
}

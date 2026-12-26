namespace Nox;

public readonly struct Entity : IEquatable<Entity>
{
    public ulong ID { get; }
    /// <summary>Names an entity (found, created...). It may be destroyed since: <see cref="Exists"/>.</summary>
    public bool IsValid => ID != 0;
    /// <summary>In the scene now. An entity destroyed this frame still is until the frame's script update ends.</summary>
    public bool Exists => ID != 0 && InternalCallsEntity.Exists(ID);

    internal Entity(ulong id) => ID = id;

    public bool HasComponent<T>() where T : Component, new()
    {
        T component = new();
        return InternalCalls.HasComponent(ID, component.Type);
    }

    public T GetComponent<T>() where T : Component, new()
    {
        T component = new();
        if (!InternalCalls.HasComponent(ID, component.Type))
            throw new InvalidOperationException($"Entity {ID} does not have component {typeof(T).Name}.");

        component.Bind(ID);
        return component;
    }

    public bool TryGetComponent<T>(out T? component) where T : Component, new()
    {
        T candidate = new();
        if (!InternalCalls.HasComponent(ID, candidate.Type))
        {
            component = null;
            return false;
        }

        candidate.Bind(ID);
        component = candidate;
        return true;
    }

    /// <summary>
    /// Gives the entity a component with its default settings and returns it; one it has already is returned as it is. It works at once: a
    /// Rigidbody 2D has its body, a sprite is drawn this frame.
    /// </summary>
    public T AddComponent<T>() where T : Component, new()
    {
        T component = new();
        if (!InternalCallsEntity.AddComponent(ID, component.Type))
            throw new InvalidOperationException($"Entity {ID}: {typeof(T).Name} could not be added (the entity is gone, or not called from the main thread).");
        component.Bind(ID);
        return component;
    }

    /// <summary>Takes a component away. False when it has none.</summary>
    public bool RemoveComponent<T>() where T : Component, new() => InternalCallsEntity.RemoveComponent(ID, new T().Type);

    /// <summary>Its transform (<see cref="GetComponent{T}"/> of the Transform).</summary>
    public TransformComponent Transform => GetComponent<TransformComponent>();

    /// <summary>
    /// A script running on the entity by its class, a base class or an interface; null when there is none:
    /// <c>hit.Entity.GetScript&lt;IDamageable&gt;()?.Damage(1);</c>
    /// </summary>
    public T? GetScript<T>() where T : class => ScriptRegistry.Find<T>(ID);

    public bool TryGetScript<T>([System.Diagnostics.CodeAnalysis.NotNullWhen(true)] out T? script) where T : class =>
        (script = ScriptRegistry.Find<T>(ID)) != null;

    /// <summary>Puts a script on the entity. Its OnCreate runs when this frame's script update ends; until then <see cref="GetScript{T}"/> does not find it.</summary>
    public void AddScript<T>() where T : EntityBehaviour, new() => InternalCallsEntity.AddScript(ID, typeof(T).FullName!);

    public string Name
    {
        get => InternalCallsEntity.GetName(ID);
        set => InternalCallsEntity.SetName(ID, value);
    }

    /// <summary>The entity it is under in the hierarchy; an invalid one at the top.</summary>
    public Entity Parent => new(InternalCallsEntity.GetParent(ID));

    /// <summary>
    /// Puts it under another entity (<c>default</c>: to the top) and leaves it where it is in the world. With
    /// <paramref name="keepWorldTransform"/> off it keeps its local position, rotation and scale: a thing put into a hand.
    /// </summary>
    public void SetParent(Entity parent, bool keepWorldTransform = true) => InternalCallsEntity.SetParent(ID, parent.ID, keepWorldTransform);

    public int ChildCount => InternalCallsEntity.GetChildCount(ID);
    /// <summary>A child by its place (0 to <see cref="ChildCount"/> - 1); an invalid entity outside.</summary>
    public Entity GetChild(int index) => new(InternalCallsEntity.GetChild(ID, index));

    /// <summary>Destroys it and what is under it at the end of this frame's script update.</summary>
    public void Destroy() => InternalCalls.DestroyEntity(ID);

    public static bool operator ==(Entity a, Entity b) => a.ID == b.ID;
    public static bool operator !=(Entity a, Entity b) => a.ID != b.ID;
    public bool Equals(Entity other) => ID == other.ID;
    public override bool Equals(object? other) => other is Entity entity && ID == entity.ID;
    public override int GetHashCode() => ID.GetHashCode();
    public override string ToString() => IsValid ? $"{Name} ({ID})" : "no entity";

    /// <summary>A child by its name, or a path of names below it ("Arm/Hand"); an invalid entity when there is none.</summary>
    public Entity FindChild(string path) => new(InternalCalls.FindChild(ID, path));

    /// <summary>
    /// Switched on or off itself (Unity's activeSelf; the Inspector's Active box, the Hierarchy's eye). Off, this entity and everything
    /// under it are out of the game: not drawn, no physics body or character, no animation, scripts not updated (this one too), lights
    /// and particles off. Setting it takes effect this frame; switching back on brings everything back.
    /// </summary>
    public bool Active
    {
        get => InternalCalls.GetEntityActive(ID);
        set => InternalCalls.SetEntityActive(ID, value);
    }

    /// <summary>Unity's activeInHierarchy: false when this entity or one above it is switched off.</summary>
    public bool ActiveInHierarchy => InternalCalls.GetEntityActiveInHierarchy(ID);

    /// <summary>Unity's SetActive: the same as setting <see cref="Active"/>.</summary>
    public void SetActive(bool active) => InternalCalls.SetEntityActive(ID, active);

    /// <summary>Shows a mesh built at run time on this entity (null: nothing).</summary>
    public void SetMesh(Mesh? mesh) => InternalCalls.SetEntityMesh(ID, mesh?.Handle ?? 0);

    /// <summary>
    /// Makes the entity solid with the mesh's triangles: a static collider at its transform as it is now, for characters,
    /// rigid bodies and <see cref="Physics.Raycast"/> (null removes it). Set it again after the mesh's data changes or the
    /// entity moves. Play only.
    /// </summary>
    public void SetMeshCollider(Mesh? mesh, float friction = 0.5f, float restitution = 0.0f) =>
        InternalCalls.SetEntityMeshCollider(ID, mesh?.Handle ?? 0, friction, restitution);

    /// <summary>
    /// A named value on the entity (its Metadata component): an imported model's glTF extras (Blender's custom properties) or one set
    /// in the Properties panel. Text: a string as it is, a number as written ("50"), anything else as JSON. Null when there is none.
    /// </summary>
    public string? GetMetadata(string key) => InternalCalls.GetMetadata(ID, key);

    public bool HasMetadata(string key) => InternalCalls.GetMetadata(ID, key) != null;

    /// <summary>A number from the metadata (<paramref name="fallback"/> when missing or not a number).</summary>
    public float GetMetadataFloat(string key, float fallback = 0.0f) =>
        float.TryParse(GetMetadata(key), System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out float value)
            ? value : fallback;

    /// <summary>Sets a value (adds the Metadata component when the entity has none). Lasts until Play stops, like any change made in Play.</summary>
    public void SetMetadata(string key, string value) => InternalCalls.SetMetadata(ID, key, value);

    public bool RemoveMetadata(string key) => InternalCalls.RemoveMetadata(ID, key);

    /// <summary>
    /// The glTF material variants (KHR_materials_variants) of the meshes on this entity and below it: a model's material sets, a
    /// shoe in three colors. On a model's root it switches every part. Names are the ones the Properties panel lists.
    /// </summary>
    /// <returns>False when no mesh there has the variant (or none is loaded).</returns>
    public bool SetMaterialVariant(string variant) => InternalCalls.SetMaterialVariant(ID, variant);

    /// <summary>Selects a variant by its place in the list (0 to <see cref="MaterialVariantCount"/> - 1; -1: the meshes' own materials).</summary>
    public bool SetMaterialVariant(int index) => InternalCalls.SetMaterialVariantIndex(ID, index);

    /// <summary>Gives the meshes their own materials back.</summary>
    public void ClearMaterialVariant() => InternalCalls.SetMaterialVariant(ID, string.Empty);

    /// <summary>How many variants the meshes here have (0 for none).</summary>
    public int MaterialVariantCount => InternalCalls.GetMaterialVariantCount(ID);

    /// <summary>The variant shown now: its index, -1 for the meshes' own materials, -2 when the slots were set some other way.</summary>
    public int MaterialVariantIndex => InternalCalls.GetMaterialVariantIndex(ID);

    public static Entity FindByName(string name) =>
        new(InternalCalls.FindEntityByName(name));
}

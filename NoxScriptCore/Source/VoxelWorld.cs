using System.Runtime.InteropServices;

namespace Nox;

/// <summary>A brush's shape (<see cref="VoxelBrush"/>).</summary>
public enum VoxelBrushShape
{
    /// <summary>A ball: <see cref="VoxelBrush.Size"/>.X is its radius.</summary>
    Sphere = 0,
    /// <summary>An axis-aligned box: <see cref="VoxelBrush.Size"/> holds its half extents.</summary>
    Box = 1,
    /// <summary>An upright cylinder: <see cref="VoxelBrush.Size"/>.X is its radius, .Y half its height.</summary>
    Cylinder = 2
}

/// <summary>What a brush does to the voxels inside it.</summary>
public enum VoxelBrushOperation
{
    /// <summary>Solid voxels become air (digging, explosions).</summary>
    Subtract = 0,
    /// <summary>Air becomes <see cref="VoxelBrush.Material"/> (building; solid voxels stay).</summary>
    Add = 1,
    /// <summary>Solid voxels become <see cref="VoxelBrush.Material"/> (their shape stays).</summary>
    Paint = 2
}

/// <summary>
/// An edit of the voxel world: a shape at a position and size, what it does, and edge noise -- a shovel's lumpy 30-50 cm blob, a chisel's
/// 10-20 cm, a drill, an explosion, a builder's cube. Positions and sizes in world units (centimetres at 100 units per meter); the engine
/// turns them into the voxel grid once and evaluates the shape in integers, so the same brush gives the same voxels everywhere.
/// </summary>
public struct VoxelBrush
{
    public VoxelBrushShape Shape;
    public VoxelBrushOperation Operation;
    /// <summary>The centre, world units.</summary>
    public Vector3d Center;
    /// <summary>Radius / half extents / radius and half height (see <see cref="VoxelBrushShape"/>), world units.</summary>
    public Vector3 Size;
    /// <summary>Add / Paint: a voxel material's name -- the default terrain has "Grass", "Dirt", "Stone", "Iron Ore".</summary>
    public string? Material;
    /// <summary>How far the surface moves in or out, world units (0: an exact shape). Rough edges look dug, not like perfect balls.</summary>
    public float Noise;
    /// <summary>Picks the noise pattern (a different seed per hit: no two holes alike).</summary>
    public uint Seed;

    public static VoxelBrush Sphere(Vector3d center, float radius, VoxelBrushOperation operation, string? material = null, float noise = 0.0f, uint seed = 0) =>
        new() { Shape = VoxelBrushShape.Sphere, Operation = operation, Center = center, Size = new Vector3(radius, radius, radius), Material = material, Noise = noise, Seed = seed };

    public static VoxelBrush Box(Vector3d center, Vector3 halfExtents, VoxelBrushOperation operation, string? material = null, float noise = 0.0f, uint seed = 0) =>
        new() { Shape = VoxelBrushShape.Box, Operation = operation, Center = center, Size = halfExtents, Material = material, Noise = noise, Seed = seed };

    public static VoxelBrush Cylinder(Vector3d center, float radius, float halfHeight, VoxelBrushOperation operation, string? material = null, float noise = 0.0f, uint seed = 0) =>
        new() { Shape = VoxelBrushShape.Cylinder, Operation = operation, Center = center, Size = new Vector3(radius, halfHeight, radius), Material = material, Noise = noise, Seed = seed };
}

/// <summary>What <see cref="VoxelWorld.Raycast"/> hit.</summary>
[StructLayout(LayoutKind.Sequential)]
public struct VoxelHit
{
    /// <summary>Where the ray entered the voxel, world units (double precision).</summary>
    public Vector3d Point;
    /// <summary>The face it entered through (one of the six axis directions).</summary>
    public Vector3 Normal;
    public float Distance;
    /// <summary>The world voxel hit (a fallen piece's: the world voxel its voxel's centre lies in).</summary>
    public int VoxelX, VoxelY, VoxelZ;
    public uint MaterialId;
    /// <summary>The hit voxel's centre, world units -- a brush here takes exactly that voxel, also on a fallen piece (turned with it).</summary>
    public Vector3d VoxelCenter;
    /// <summary>The fallen piece hit (its entity id); 0: the world's voxels. Pieces are dug, not built on or painted.</summary>
    public ulong Piece;

    /// <summary>The voxel's material name ("Stone").</summary>
    public string Material => VoxelWorld.MaterialName(MaterialId);
}

/// <summary>A player's brush the server is asked about (<see cref="VoxelWorld.EditFilter"/>, <see cref="VoxelWorld.EditApplied"/>).</summary>
public struct VoxelEditRequest
{
    /// <summary>The player's client id: the owner of its entities (<see cref="Network.GetOwner"/>).</summary>
    public uint Client;
    /// <summary>The brush in world units, as the player's script made it (Material: "" for a dig).</summary>
    public VoxelBrush Brush;
}

[StructLayout(LayoutKind.Sequential)]
internal struct VoxelEditNative
{
    public uint Client;
    public int Shape, Operation, Phase;
    public double CenterX, CenterY, CenterZ;
    public float SizeX, SizeY, SizeZ, Noise;
    public uint Seed, Padding;
}

/// <summary>
/// The scene's voxel world (a Voxel World component): dig and build in it while the game runs. Edits in Play stay in Play -- Stop puts
/// the world back as it was in the editor. Main thread only (OnUpdate, OnFixedUpdate).
/// </summary>
public static class VoxelWorld
{
    /// <summary>The edge of one voxel in world units; 0 when the scene has no voxel world (or it is still being built).</summary>
    public static float VoxelSize => InternalCalls.VoxelSize();

    /// <summary>
    /// Applies a brush; returns how many voxels changed (0: nothing there, or no voxel world). The picture, the collision and the sky
    /// light follow (the sky light a frame or two later). How many voxels of each material it removed: <see cref="LastRemoved"/>.
    /// A dig also digs the fallen pieces it reaches (their voxels counted here and in LastRemoved; a piece cut in two becomes two).
    /// </summary>
    public static long Apply(VoxelBrush brush) => (long)InternalCalls.VoxelApply(in brush);

    /// <summary>Voxels of <paramref name="material"/> the last <see cref="Apply"/> removed (an empty name: all materials) -- an inventory's count.</summary>
    public static int LastRemoved(string material = "") => (int)InternalCalls.VoxelLastRemoved(material);

    /// <summary>
    /// The first solid voxel along the ray within <paramref name="maxDistance"/> (world units), walked voxel by voxel (exact, also right
    /// after an edit). To dig: a brush at <see cref="VoxelHit.Point"/>; to build on the face: a brush half its size out along the normal.
    /// Fallen pieces are hit too (<see cref="VoxelHit.Piece"/> not 0), whichever way they lie.
    /// </summary>
    public static bool Raycast(Vector3d origin, Vector3 direction, float maxDistance, out VoxelHit hit) =>
        InternalCalls.VoxelRaycast(origin, direction, maxDistance, out hit);

    /// <summary>The material of the voxel at a world position ("" for air or outside the world).</summary>
    public static string GetMaterial(Vector3d point) => MaterialName(InternalCalls.VoxelMaterialAt(point));

    /// <summary>A material id's name ("" for air).</summary>
    public static string MaterialName(uint material) => InternalCalls.VoxelMaterialName(material);

    private static Func<VoxelEditRequest, string?>? s_EditFilter;
    private static Action<VoxelEditRequest>? s_EditApplied;

    /// <summary>
    /// Multiplayer, on the server: the game's own rules for a player's brushes -- asked for each one after the Voxel World's limits (reach,
    /// size, rate) passed. Return null or "" to allow it, or the reason to refuse it (the player's prediction is put back and the reason is
    /// logged on its machine): the right tool for the material, the cost of a build, a protected area. Not asked for the server's own
    /// brushes or outside multiplayer. Set it from a script's OnCreate on the server (<see cref="Network.IsServer"/>).
    /// </summary>
    public static Func<VoxelEditRequest, string?>? EditFilter
    {
        get => s_EditFilter;
        set
        {
            s_EditFilter = value;
            InternalCalls.RegisterVoxelEditDispatcher();
        }
    }

    /// <summary>
    /// Multiplayer, on the server: a player's brush was applied. <see cref="LastRemoved"/> holds what it removed while the handler runs --
    /// add it to that player's inventory.
    /// </summary>
    public static event Action<VoxelEditRequest>? EditApplied
    {
        add
        {
            s_EditApplied += value;
            InternalCalls.RegisterVoxelEditDispatcher();
        }
        remove => s_EditApplied -= value;
    }

    internal static string? DispatchEdit(in VoxelEditNative edit, string material)
    {
        var request = new VoxelEditRequest
        {
            Client = edit.Client,
            Brush = new VoxelBrush
            {
                Shape = (VoxelBrushShape)edit.Shape,
                Operation = (VoxelBrushOperation)edit.Operation,
                Center = new Vector3d(edit.CenterX, edit.CenterY, edit.CenterZ),
                Size = new Vector3(edit.SizeX, edit.SizeY, edit.SizeZ),
                Material = material,
                Noise = edit.Noise,
                Seed = edit.Seed
            }
        };
        if (edit.Phase == 0)
            return s_EditFilter?.Invoke(request);
        s_EditApplied?.Invoke(request);
        return null;
    }
}

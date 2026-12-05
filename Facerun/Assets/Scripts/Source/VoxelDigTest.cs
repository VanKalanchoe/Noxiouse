using System;
using System.Diagnostics;
using Nox;

namespace Facerun;

/// <summary>
/// Dig and build in the scene's voxel world (VX5) from the camera: put it on the camera entity next to FlyCamera. Aim with the mouse
/// cursor (while looking around with the right mouse button held -- the cursor locked -- with the view's centre): left mouse button
/// digs a lumpy hole (the hand tool), B builds a stone cube on the face you aim at, P paints iron ore over what is there, X blasts a big
/// crater. Each edit is logged with what it removed and how long it took.
/// </summary>
public sealed class VoxelDigTest : EntityBehaviour
{
    [Expose(Unit = "m")] public float DigRadius = 40.0f;      // 40 cm: the hand tool's blob
    [Expose(Unit = "m")] public float DigNoise = 10.0f;       // rough edges
    [Expose(Unit = "m")] public float BuildHalfSize = 25.0f;  // a 50 cm cube
    [Expose(Unit = "m")] public float BlastRadius = 200.0f;   // 2 m: explosives
    [Expose(Unit = "m")] public float Reach = 5000.0f;        // 50 m
    [Expose] public string BuildMaterial = "Stone";
    [Expose] public string PaintMaterial = "Iron Ore";

    private bool m_WasLeft, m_WasB, m_WasP, m_WasX;
    private uint m_Seed = 1;

    protected override void OnUpdate(float deltaTime)
    {
        bool left = Input.IsMouseButtonDown(MouseButton.Left);
        bool b = Input.IsKeyDown(KeyCode.B), p = Input.IsKeyDown(KeyCode.P), x = Input.IsKeyDown(KeyCode.X);
        if (left && !m_WasLeft) Edit(EditKind.Dig);
        if (b && !m_WasB) Edit(EditKind.Build);
        if (p && !m_WasP) Edit(EditKind.Paint);
        if (x && !m_WasX) Edit(EditKind.Blast);
        m_WasLeft = left; m_WasB = b; m_WasP = p; m_WasX = x;
    }

    private enum EditKind { Dig, Build, Paint, Blast }

    private void Edit(EditKind kind)
    {
        if (VoxelWorld.VoxelSize <= 0.0f)
        {
            Log.Info("VoxelDigTest: the scene has no voxel world (or it is still being built)");
            return;
        }
        // The ray through the cursor (or the view's centre while the cursor is locked for mouse look), from the camera the view shows.
        Vector2 aim = Input.CursorLocked || !Input.IsMouseInView ? Camera.ViewSize * 0.5f : Input.MousePosition;
        if (!Camera.ScreenPointToRay(aim, out Vector3d origin, out Vector3 forward))
        {
            TransformComponent transform = GetComponent<TransformComponent>(); // (no primary camera: this entity's forward)
            origin = transform.WorldPosition;
            forward = Rotate(transform.WorldRotation, new Vector3(0.0f, 0.0f, -1.0f)); // cameras look along local -Z
        }
        if (!VoxelWorld.Raycast(origin, forward, Reach, out VoxelHit hit))
        {
            Log.Info("VoxelDigTest: no voxel within reach");
            return;
        }

        // A brush takes the voxels whose centres it holds: one smaller than a voxel (a 40 cm dig in a world of 1 m blocks) would take
        // none. Then it is one block -- centred on the voxel aimed at (dig, paint) or the one in front of the face (build), a little
        // smaller than a voxel so it holds exactly that centre.
        float voxel = VoxelWorld.VoxelSize;
        Vector3d aimed = hit.VoxelCenter; // (a fallen piece's voxel too, turned as the piece lies)
        if (hit.Piece != 0 && kind is EditKind.Build or EditKind.Paint)
        {
            Log.Info($"VoxelDigTest: that is a fallen piece ({hit.Material}) -- pieces are dug, not built on or painted");
            return;
        }
        bool blockDig = DigRadius < voxel * 0.87f, blockBuild = BuildHalfSize < voxel * 0.5f;
        VoxelBrush brush = kind switch
        {
            EditKind.Dig => blockDig ? VoxelBrush.Sphere(aimed, voxel * 0.45f, VoxelBrushOperation.Subtract)
                                     : VoxelBrush.Sphere(hit.Point, DigRadius, VoxelBrushOperation.Subtract, null, DigNoise, m_Seed++),
            EditKind.Blast => VoxelBrush.Sphere(hit.Point, BlastRadius, VoxelBrushOperation.Subtract, null, BlastRadius * 0.2f, m_Seed++),
            EditKind.Paint => blockBuild ? VoxelBrush.Sphere(aimed, voxel * 0.45f, VoxelBrushOperation.Paint, PaintMaterial)
                                         : VoxelBrush.Sphere(hit.Point, BuildHalfSize * 2.0f, VoxelBrushOperation.Paint, PaintMaterial),
            // On the face aimed at: the cube's centre half its size out along the normal (a block: the voxel in front of the face).
            _ => blockBuild ? VoxelBrush.Box(aimed + hit.Normal * voxel, new Vector3(voxel * 0.45f, voxel * 0.45f, voxel * 0.45f), VoxelBrushOperation.Add,
                                             BuildMaterial)
                            : VoxelBrush.Box(hit.Point + hit.Normal * BuildHalfSize, new Vector3(BuildHalfSize, BuildHalfSize, BuildHalfSize),
                                             VoxelBrushOperation.Add, BuildMaterial)
        };
        Stopwatch watch = Stopwatch.StartNew();
        long changed = VoxelWorld.Apply(brush);
        watch.Stop();
        string removed = kind is EditKind.Dig or EditKind.Blast
            ? $" -- removed: Grass {VoxelWorld.LastRemoved("Grass")}, Dirt {VoxelWorld.LastRemoved("Dirt")}, Stone {VoxelWorld.LastRemoved("Stone")}, " +
              $"Iron Ore {VoxelWorld.LastRemoved("Iron Ore")}"
            : string.Empty;
        string where = hit.Piece != 0 ? "a fallen piece of " : string.Empty;
        Log.Info($"VoxelDigTest: {kind} at {where}{hit.Material} ({hit.VoxelX}, {hit.VoxelY}, {hit.VoxelZ}): {changed} voxels in {watch.Elapsed.TotalMilliseconds:F1} ms{removed}");
    }

    private static Vector3 Rotate(Vector3 euler, Vector3 v)
    {
        float cx = MathF.Cos(euler.X * 0.5f), sx = MathF.Sin(euler.X * 0.5f);
        float cy = MathF.Cos(euler.Y * 0.5f), sy = MathF.Sin(euler.Y * 0.5f);
        float cz = MathF.Cos(euler.Z * 0.5f), sz = MathF.Sin(euler.Z * 0.5f);
        float w = cx * cy * cz + sx * sy * sz;
        float qx = sx * cy * cz - cx * sy * sz;
        float qy = cx * sy * cz + sx * cy * sz;
        float qz = cx * cy * sz - sx * sy * cz;
        Vector3 q = new(qx, qy, qz);
        Vector3 t = Cross(q, v) * 2.0f;
        return v + t * w + Cross(q, t);
    }

    private static Vector3 Cross(Vector3 a, Vector3 b) => new(a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X);
}

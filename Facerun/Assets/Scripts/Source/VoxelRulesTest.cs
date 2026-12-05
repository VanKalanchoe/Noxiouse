using System;
using System.Collections.Generic;
using Nox;

namespace Facerun;

/// <summary>
/// The game's own rules for players' digs and builds in multiplayer (VoxelWorld.EditFilter / EditApplied, 2026-12-05). Put it on any
/// entity of the scene (e.g. the one with the Voxel World). It works on the server only -- the listen server's editor or a dedicated
/// server -- and checks every brush a player's game sends:
/// <list type="bullet">
/// <item>no digging or building within <see cref="ProtectedRadius"/> of the world origin (horizontally): "the spawn is protected";</item>
/// <item>no building with iron ore: "iron ore cannot be placed";</item>
/// <item>each build costs <see cref="StoneCostPerBuild"/> stone, which the player must have dug before: "not enough stone".</item>
/// </list>
/// What each player dug is counted per material (its inventory) and logged after every edit. The server's own brushes are not checked.
/// </summary>
public sealed class VoxelRulesTest : EntityBehaviour
{
    [Expose(Unit = "m")] public float ProtectedRadius = 1000.0f; // 10 m around the origin
    [Expose] public int StoneCostPerBuild = 10;

    private readonly Dictionary<uint, Dictionary<string, int>> m_Inventories = new();
    private static readonly string[] Materials = { "Grass", "Dirt", "Stone", "Iron Ore" };

    protected override void OnCreate()
    {
        if (!Network.IsServer)
            return;
        VoxelWorld.EditFilter = Check;
        VoxelWorld.EditApplied += Applied;
        Log.Info($"VoxelRulesTest: rules on -- spawn protected within {ProtectedRadius / 100.0f:F0} m, no iron ore building, a build costs {StoneCostPerBuild} stone");
    }

    protected override void OnDestroy()
    {
        if (!Network.IsServer)
            return;
        VoxelWorld.EditFilter = null;
        VoxelWorld.EditApplied -= Applied;
    }

    private string? Check(VoxelEditRequest request)
    {
        VoxelBrush brush = request.Brush;
        double distance = Math.Sqrt(brush.Center.X * brush.Center.X + brush.Center.Z * brush.Center.Z);
        if (distance < ProtectedRadius)
            return "the spawn is protected";
        if (brush.Operation != VoxelBrushOperation.Subtract && brush.Material == "Iron Ore")
            return "iron ore cannot be placed";
        if (brush.Operation == VoxelBrushOperation.Add && Count(request.Client, "Stone") < StoneCostPerBuild)
            return $"not enough stone (a build costs {StoneCostPerBuild}, you have {Count(request.Client, "Stone")})";
        return null;
    }

    private void Applied(VoxelEditRequest request)
    {
        Dictionary<string, int> inventory = InventoryOf(request.Client);
        if (request.Brush.Operation == VoxelBrushOperation.Subtract)
            foreach (string material in Materials)
                inventory[material] = Count(request.Client, material) + VoxelWorld.LastRemoved(material); // (what this brush removed)
        else if (request.Brush.Operation == VoxelBrushOperation.Add)
            inventory["Stone"] = Count(request.Client, "Stone") - StoneCostPerBuild;
        Log.Info($"VoxelRulesTest: player {request.Client} {request.Brush.Operation} -- inventory: Grass {Count(request.Client, "Grass")}, " +
                 $"Dirt {Count(request.Client, "Dirt")}, Stone {Count(request.Client, "Stone")}, Iron Ore {Count(request.Client, "Iron Ore")}");
    }

    private Dictionary<string, int> InventoryOf(uint client)
    {
        if (!m_Inventories.TryGetValue(client, out Dictionary<string, int>? inventory))
        {
            inventory = new Dictionary<string, int>();
            m_Inventories[client] = inventory;
        }
        return inventory;
    }

    private int Count(uint client, string material) => InventoryOf(client).TryGetValue(material, out int count) ? count : 0;
}

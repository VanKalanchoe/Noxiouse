using System;
using System.Diagnostics;
using Nox;
using FactoryGame.Simulation;

namespace FactoryGame;

// The M2 scale test: many straight belts made at Play (no entity per belt or per item), half backed up and half moving, all
// items drawn by one instance batch (or, to compare, one entity per item). Logs items, frame time, simulation time and the
// time the drawing update takes every two seconds. Put it on an empty entity in an empty test scene.
public sealed class BeltStressTest : EntityBehaviour
{
    [Expose(Tooltip = "Number of belts (read when Play starts). One 40 m lane holds 81 items: 620 belts of 1 lane = 50k items, 1240 = 100k, 2470 = 200k")]
    public int Belts = 620;

    [Expose(Tooltip = "1 or 2 lanes per belt (read when Play starts)", Min = 1, Max = 2)]
    public int Lanes = 1;

    [Expose(Tooltip = "Draw all items as one instance batch. Untick to draw one prefab entity per item, to compare (read when Play starts)")]
    public bool Instanced = true;

    [Expose(Tooltip = "Prefab drawn for each item, path under Assets")]
    public string ItemPrefab = "Prefabs/Items/Item_Iron.nprefab";

    [Expose(Tooltip = "Items on all belts now")]
    public long Items { get; private set; }

    private const double LengthMeters = 40.0, SpacingMeters = 0.5, SpeedMetersPerSecond = 2.0;
    private const double BeltPitchMeters = 1.5, RowGapMeters = 4.0;
    private const int BeltsPerRow = 100;

    private int[] _lines = Array.Empty<int>();
    private InstanceBatch? _batch;
    private Entity[] _entities = Array.Empty<Entity>();
    private int _entityCount;
    private Vector3d[] _positions = Array.Empty<Vector3d>();
    private Vector3[] _rotations = Array.Empty<Vector3>();
    private readonly Stopwatch _drawWatch = new();
    private double _logTimer, _frameSum, _drawSum, _simSum;
    private int _frames;

    protected override void OnCreate()
    {
        FactoryWorld world = FactorySimSystem.World;
        int lanes = Math.Clamp(Lanes, 1, 2);
        _lines = new int[Belts * lanes];
        int length = SimUnits.FromMeters(LengthMeters), speed = SimUnits.SpeedFromMetersPerSecond(SpeedMetersPerSecond), spacing = SimUnits.FromMeters(SpacingMeters);
        for (int belt = 0; belt < Belts; belt++)
        {
            bool backedUp = belt % 2 == 0;
            for (int lane = 0; lane < lanes; lane++)
            {
                int id = world.ReserveId();
                _lines[belt * lanes + lane] = id;
                world.Submit(new AddBeltLine(id, length, speed, spacing));
                world.Submit(new AddSource(id, ItemType.Iron, 1));            // tries every tick: the belt runs full
                world.Submit(new AddSink(id));
                if (backedUp)
                    world.Submit(new SetSinkEnabled(id, false));
            }
        }
        if (Instanced)
            _batch = InstanceBatch.FromPrefab(ItemPrefab, Self);
        Log.Info($"BeltStressTest: {Belts} belts x {lanes} lane(s), {LengthMeters} m, {(Instanced ? "instance batch" : "one entity per item")}; " +
                 $"up to {Belts * lanes * (int)(LengthMeters / SpacingMeters + 1):N0} items");
    }

    protected override void OnUpdate(float deltaTime)
    {
        FactoryWorld world = FactorySimSystem.World;
        if (_lines.Length == 0 || world.GetLine(_lines[0]) == null)
            return;                                                    // the first tick has not run yet

        _drawWatch.Restart();
        long total = 0;
        foreach (int id in _lines) total += world.GetLine(id)!.Count;
        Items = total;
        if (_positions.Length < total)
        {
            _positions = new Vector3d[Math.Max(total, _positions.Length * 2)];
            _rotations = new Vector3[_positions.Length];
        }

        int lanes = _lines.Length / Math.Max(Belts, 1);
        float alpha = Sim.InterpolationAlpha;
        double perMeter = WorldUnits.PerMeter;
        int used = 0;
        for (int belt = 0; belt < Belts; belt++)
        {
            // Belts side by side along x, 100 to a row; rows one after another along -z. Items run towards -z.
            double x = (belt % BeltsPerRow) * BeltPitchMeters;
            double z0 = -(belt / BeltsPerRow) * (LengthMeters + RowGapMeters);
            for (int lane = 0; lane < lanes; lane++)
            {
                BeltLine line = world.GetLine(_lines[belt * lanes + lane])!;
                double laneX = x + (lanes == 1 ? 0.0 : (lane == 0 ? -0.225 : 0.225));
                for (int i = 0; i < line.Count; i++, used++)
                {
                    double sub = line.PositionAt(i);
                    if (line.MovedAt(i))
                        sub -= (1.0 - alpha) * line.Speed;
                    double along = SimUnits.ToMeters(Math.Max(sub, 0.0));
                    _positions[used] = new Vector3d(laneX * perMeter, 0.2 * perMeter, (z0 - along) * perMeter);
                    _rotations[used] = default;
                }
            }
        }

        if (_batch != null)
            _batch.SetTransforms(_positions.AsSpan(0, used), _rotations.AsSpan(0, used));
        else
            MoveEntities(used);
        _drawWatch.Stop();

        _frameSum += deltaTime * 1000.0;
        _drawSum += _drawWatch.Elapsed.TotalMilliseconds;
        _simSum += FactorySimSystem.LastTickMilliseconds;
        _frames++;
        _logTimer += deltaTime;
        if (_logTimer >= 2.0)
        {
            double frame = _frameSum / _frames;
            Log.Info($"BeltStressTest: {Items:N0} items, frame {frame:F2} ms ({1000.0 / frame:F0} FPS), sim tick {_simSum / _frames:F3} ms, " +
                     $"item update {_drawSum / _frames:F2} ms ({(_batch != null ? "instanced" : "entities")})");
            _logTimer = 0.0;
            _frameSum = _drawSum = _simSum = 0.0;
            _frames = 0;
        }
    }

    private void MoveEntities(int count)
    {
        if (_entities.Length < count)
            Array.Resize(ref _entities, Math.Max(count, _entities.Length * 2));
        for (; _entityCount < count; _entityCount++)
            _entities[_entityCount] = Scene.Instantiate(ItemPrefab, _positions[_entityCount]);
        for (int i = 0; i < count; i++)
            _entities[i].GetComponent<TransformComponent>().WorldPosition = _positions[i];
    }

    protected override void OnDestroy()
    {
        _batch?.Dispose();
        _batch = null;
        for (int i = 0; i < _entityCount; i++)
            Scene.Destroy(_entities[i]);
        _entityCount = 0;
    }
}

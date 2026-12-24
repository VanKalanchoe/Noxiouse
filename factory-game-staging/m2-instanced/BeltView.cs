using System;
using System.Collections.Generic;
using Nox;
using FactoryGame.Simulation;

namespace FactoryGame;

// Put on an entity that has a Spline. Tells the simulation about the belt (commands only) and draws its items along the spline
// every frame: as one instance batch (no entity per item, the default) or as pooled prefab entities. It never changes the
// simulation directly.
// The belt's end goes to exactly one place: the belt in Next, a Belt Junction that lists this belt as an input, or the sink.
// A 2-lane belt is two simulation lines side by side; each lane has its own source and sink.
public sealed class BeltView : EntityBehaviour
{
    [Expose(Tooltip = "Belt speed in metres per second (read when Play starts)")]
    public float SpeedMetersPerSecond = 1.0f;

    [Expose(Tooltip = "Gap between two items on one lane in metres (read when Play starts)")]
    public float SpacingMeters = 0.5f;

    [Expose(Tooltip = "1 or 2 lanes (read when Play starts). Each lane carries its own row of items", Min = 1, Max = 2)]
    public int Lanes = 1;

    [Expose(Tooltip = "Distance between the two lanes' centres in metres (2 lanes only)")]
    public float LaneDistanceMeters = 0.45f;

    [Expose(Tooltip = "Ticks between two new items at the start of each lane (60 ticks = 1 second). 0: no items are made here (a belt fed by another belt)")]
    public int SpawnEveryTicks = 30;

    [Expose(Tooltip = "Another belt this belt's end feeds into (its start should sit at this belt's end). Leave empty for a sink or a junction")]
    public Entity Next;

    [Expose(Tooltip = "Items at the end leave the belt and are counted in Delivered. Ignored when Next is set or a Belt Junction takes this belt's end")]
    public bool HasSink = true;

    [Expose(Tooltip = "Untick during Play: the end stops taking items and the belt backs up")]
    public bool SinkEnabled = true;

    [Expose(Tooltip = "Prefab drawn for each item, path under Assets")]
    public string ItemPrefab = "Prefabs/Items/Item_Iron.nprefab";

    [Expose(Tooltip = "How high the item centre sits above the spline, in metres")]
    public float ItemHeightMeters = 0.2f;

    [Expose(Tooltip = "Draw the items as one instance batch (no entity per item). Untick to draw one prefab entity per item (slower, read when Play starts)")]
    public bool Instanced = true;

    [Expose] public long Delivered
    {
        get { long n = 0; foreach (int id in _laneLines) n += FactorySimSystem.World.GetSink(id)?.Delivered ?? 0; return n; }
    }

    [Expose] public int ItemsOnBelt
    {
        get { int n = 0; foreach (int id in _laneLines) n += FactorySimSystem.World.GetLine(id)?.Count ?? 0; return n; }
    }

    private SplineComponent _spline = null!;
    private int[] _laneLines = Array.Empty<int>();
    private bool _sentSinkEnabled;
    private readonly List<Entity> _pool = new();
    private readonly List<bool> _poolActive = new();
    private InstanceBatch? _batch;
    private Vector3d[] _positions = Array.Empty<Vector3d>();
    private Vector3[] _rotations = Array.Empty<Vector3>();
    private bool _nextLinked;
    private int _framesWaited;

    protected override void OnCreate()
    {
        _spline = GetComponent<SplineComponent>();
        FactoryWorld world = FactorySimSystem.World;
        int lanes = Math.Clamp(Lanes, 1, 2);
        _laneLines = new int[lanes];

        double lengthMeters = WorldUnits.ToMeters((float)_spline.Length);
        for (int lane = 0; lane < lanes; lane++)
        {
            int id = world.ReserveId();
            _laneLines[lane] = id;
            world.Submit(new AddBeltLine(id, SimUnits.FromMeters(lengthMeters),
                SimUnits.SpeedFromMetersPerSecond(SpeedMetersPerSecond), SimUnits.FromMeters(SpacingMeters)));
            if (SpawnEveryTicks > 0)
                world.Submit(new AddSource(id, ItemType.Iron, SpawnEveryTicks));
            if (HasSink && !Next.IsValid)
                world.Submit(new AddSink(id));
        }
        _sentSinkEnabled = true;
        BeltRegistry.Register(Self.ID, _laneLines);
        if (Instanced)
        {
            _batch = InstanceBatch.FromPrefab(ItemPrefab, Self);
            if (!_batch.IsValid)
                Log.Warn($"BeltView ({Self.Name}): '{ItemPrefab}' is not a prefab with a Mesh on its root; no items are drawn");
        }

        string source = SpawnEveryTicks > 0 ? $"one item every {SpawnEveryTicks} ticks per lane" : "no source";
        string end = Next.IsValid ? "feeds the next belt" : HasSink ? "sink at the end" : "no sink";
        Log.Info($"BeltView: belt {_laneLines[0]} ({Self.Name}) is {lengthMeters:F2} m long, {lanes} lane(s), {SpeedMetersPerSecond} m/s, {source}, {end}");
    }

    protected override void OnUpdate(float deltaTime)
    {
        FactoryWorld world = FactorySimSystem.World;
        if (SinkEnabled != _sentSinkEnabled)
        {
            foreach (int id in _laneLines)
                world.Submit(new SetSinkEnabled(id, SinkEnabled));   // a command, applied on the next tick
            _sentSinkEnabled = SinkEnabled;
        }

        // Connect to the next belt once it has registered (its OnCreate may run after this one's).
        if (Next.IsValid && !_nextLinked && BeltRegistry.TryGetLanes(Next.ID, out int[] nextLanes))
        {
            foreach (var (inputs, outputs) in BeltRegistry.Plan(new List<int[]> { _laneLines }, new List<int[]> { nextLanes }))
                world.Submit(new AddJunction(world.ReserveId(), inputs, outputs));
            _nextLinked = true;
        }
        else if (Next.IsValid && !_nextLinked && ++_framesWaited == 120)
            Log.Warn($"BeltView ({Self.Name}): the Next entity has no BeltView script, so this belt's end goes nowhere");

        int total = 0;
        foreach (int id in _laneLines)
        {
            BeltLine? line = world.GetLine(id);
            if (line == null)
                return;   // the first tick has not run yet
            total += line.Count;
        }

        if (_batch != null)
            DrawInstanced(world, total);
        else
            DrawEntities(world, total);
    }

    // Where item i of a lane is drawn: its simulation position, slid back by the part of the tick that has not happened yet
    // (positions are from the last tick), on the spline, raised and moved sideways to its lane.
    private void Place(BeltLine line, int i, float side, float height, float alpha, out Vector3d position, out Vector3 rotation)
    {
        double sub = line.PositionAt(i);
        if (line.MovedAt(i))
            sub -= (1.0 - alpha) * line.Speed;
        float distance = WorldUnits.FromMeters((float)SimUnits.ToMeters(Math.Max(sub, 0.0)));
        SplineFrame frame = _spline.EvaluateFrame(distance);
        position = frame.Position + frame.Up * height + frame.Right * side;
        rotation = new Vector3(0.0f, MathF.Atan2(frame.Forward.X, frame.Forward.Z), 0.0f);
    }

    private float LaneSide(int lane) =>
        _laneLines.Length == 1 ? 0.0f : WorldUnits.FromMeters(LaneDistanceMeters) * (lane == 0 ? -0.5f : 0.5f);

    private void DrawInstanced(FactoryWorld world, int total)
    {
        if (_positions.Length < total)
        {
            _positions = new Vector3d[Math.Max(total, _positions.Length * 2)];
            _rotations = new Vector3[_positions.Length];
        }
        float alpha = Sim.InterpolationAlpha;
        float height = WorldUnits.FromMeters(ItemHeightMeters);
        int used = 0;
        for (int lane = 0; lane < _laneLines.Length; lane++)
        {
            BeltLine line = world.GetLine(_laneLines[lane])!;
            float side = LaneSide(lane);
            for (int i = 0; i < line.Count; i++, used++)
                Place(line, i, side, height, alpha, out _positions[used], out _rotations[used]);
        }
        _batch!.SetTransforms(_positions.AsSpan(0, used), _rotations.AsSpan(0, used));
    }

    private void DrawEntities(FactoryWorld world, int total)
    {
        Vector3d spawnAt = Self.GetComponent<TransformComponent>().WorldPosition;
        while (_pool.Count < total)
        {
            _pool.Add(Scene.Instantiate(ItemPrefab, spawnAt));
            _poolActive.Add(true);
        }

        float alpha = Sim.InterpolationAlpha;
        float height = WorldUnits.FromMeters(ItemHeightMeters);
        int used = 0;
        for (int lane = 0; lane < _laneLines.Length; lane++)
        {
            BeltLine line = world.GetLine(_laneLines[lane])!;
            float side = LaneSide(lane);
            for (int i = 0; i < line.Count; i++, used++)
            {
                if (!_poolActive[used])
                {
                    _pool[used].SetActive(true);
                    _poolActive[used] = true;
                }
                Place(line, i, side, height, alpha, out Vector3d position, out Vector3 rotation);
                TransformComponent transform = _pool[used].GetComponent<TransformComponent>();
                transform.WorldPosition = position;
                transform.WorldRotation = rotation;
            }
        }
        for (int i = used; i < _pool.Count; i++)
        {
            if (_poolActive[i])
            {
                _pool[i].SetActive(false);
                _poolActive[i] = false;
            }
        }
    }

    protected override void OnDestroy()
    {
        _batch?.Dispose();
        _batch = null;
        foreach (Entity item in _pool)
            Scene.Destroy(item);
        _pool.Clear();
        _poolActive.Clear();
    }
}

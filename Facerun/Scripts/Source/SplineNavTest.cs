using System;
using Nox;

namespace Facerun;

/// <summary>
/// Simple helper script for manual Step 7.5: attach to an entity with a NavAgentComponent
/// and set Target in the Inspector to send the agent there when Play starts.
/// </summary>
public sealed class NavAgentTest : EntityBehaviour
{
    [Expose(Tooltip = "Destination in world units")]
    public Vector3 Target = new(1050.0f, 200.0f, -550.0f);

    private bool m_Sent = false;

    protected override void OnUpdate(float deltaTime)
    {
        if (m_Sent || !NavMesh.IsBaked)
            return;

        NavAgentComponent? agent = GetComponent<NavAgentComponent>();
        if (agent == null || !agent.Enabled)
            return;

        agent.SetDestination(Target);
        m_Sent = true;
    }
}

/// <summary>
/// Patrols a NavAgentComponent back and forth between PointA and PointB once the NavMesh is baked.
/// Used in SplineNavShowcase.nox. Press R during Play to re-issue the current destination.
/// </summary>
public sealed class NavPatrolAgent : EntityBehaviour
{
    [Expose(Tooltip = "First patrol waypoint (world units)")]
    public Vector3 PointA = new(-1100.0f, 0.0f, -500.0f);

    [Expose(Tooltip = "Second patrol waypoint (world units)")]
    public Vector3 PointB = new(1050.0f, 200.0f, -550.0f);

    [Expose(Tooltip = "Pause duration at each waypoint (seconds)")]
    public float WaitSeconds = 0.4f;

    private bool m_HeadingToB = true;
    private bool m_IssuedInitial = false;
    private float m_WaitTimer = 0.0f;
    private bool m_WasRDown = false;

    protected override void OnUpdate(float deltaTime)
    {
        if (!NavMesh.IsBaked)
            return;

        NavAgentComponent? agent = GetComponent<NavAgentComponent>();
        if (agent == null || !agent.Enabled)
            return;

        bool rDown = Input.IsKeyDown(KeyCode.R);
        bool manualReissue = rDown && !m_WasRDown;
        m_WasRDown = rDown;

        if (!m_IssuedInitial || manualReissue)
        {
            m_IssuedInitial = true;
            agent.SetDestination(m_HeadingToB ? PointB : PointA);
            return;
        }

        if (agent.Arrived || !agent.HasDestination)
        {
            m_WaitTimer += deltaTime;
            if (m_WaitTimer >= WaitSeconds)
            {
                m_WaitTimer = 0.0f;
                m_HeadingToB = !m_HeadingToB;
                agent.SetDestination(m_HeadingToB ? PointB : PointA);
            }
        }
    }
}

/// <summary>
/// Gently slides a NavObstacleComponent back and forth across a doorway to demonstrate both
/// live local RVO avoidance while moving and DetourTileCache carving when paused/stationary.
/// Used in SplineNavShowcase.nox. Press O during Play to pause/resume movement.
/// </summary>
public sealed class OscillatingNavObstacle : EntityBehaviour
{
    [Expose(Tooltip = "Direction of oscillation")]
    public Vector3 SlideAxis = new(0.0f, 0.0f, 1.0f);

    [Expose(Tooltip = "Half-amplitude in world units")]
    public float SlideDistance = 240.0f;

    [Expose(Tooltip = "Oscillation frequency (rad/s)")]
    public float Frequency = 0.55f;

    [Expose(Tooltip = "Pause duration at each end (seconds) so CarveOnlyStationary carves the NavMesh cleanly")]
    public float EndPauseSeconds = 1.5f;

    [Expose(Tooltip = "Start moving immediately")]
    public bool Moving = true;

    private Vector3d m_Origin;
    private float m_Phase = 0.0f;
    private float m_TravelT = 0.5f;
    private float m_PauseTimer = 0.0f;
    private int m_Direction = 1;
    private bool m_WasODown = false;

    protected override void OnCreate()
    {
        m_Origin = GetComponent<TransformComponent>().LocalPosition;
    }

    protected override void OnUpdate(float deltaTime)
    {
        bool oDown = Input.IsKeyDown(KeyCode.O);
        if (oDown && !m_WasODown)
            Moving = !Moving;
        m_WasODown = oDown;

        if (!Moving)
            return;

        if (EndPauseSeconds <= 0.0f)
        {
            m_Phase += deltaTime * Frequency;
            float offset = MathF.Sin(m_Phase) * SlideDistance;
            GetComponent<TransformComponent>().LocalPosition = m_Origin + SlideAxis * offset;
            return;
        }

        if (m_PauseTimer > 0.0f)
        {
            m_PauseTimer -= deltaTime;
            return;
        }

        float travelDuration = MathF.Max(MathF.PI / MathF.Max(Frequency, 0.05f), 0.5f);
        m_TravelT += (deltaTime / travelDuration) * m_Direction;
        if (m_TravelT >= 1.0f)
        {
            m_TravelT = 1.0f;
            m_Direction = -1;
            m_PauseTimer = EndPauseSeconds;
        }
        else if (m_TravelT <= 0.0f)
        {
            m_TravelT = 0.0f;
            m_Direction = 1;
            m_PauseTimer = EndPauseSeconds;
        }

        // Smoothstep between -SlideDistance and +SlideDistance
        float smooth = m_TravelT * m_TravelT * (3.0f - 2.0f * m_TravelT);
        float posOffset = (smooth * 2.0f - 1.0f) * SlideDistance;
        GetComponent<TransformComponent>().LocalPosition = m_Origin + SlideAxis * posOffset;
    }
}

/// <summary>
/// Populates a SplineGraphComponent with a Y-switch + return loop, tests SplitEdge, FindPath, and Occupancy,
/// and drives an optional Mover entity smoothly along the network using SplineGraphCursor.
/// Used in SplineNavShowcase.nox.
/// </summary>
public sealed class SplineGraphDemo : EntityBehaviour
{
    [Expose(Tooltip = "Optional entity moved along the spline graph route")]
    [DisallowSelf]
    public Entity Mover;

    [Expose(Tooltip = "Traversal speed in world units/sec")]
    public float Speed = 420.0f;

    private SplineGraphCursor m_Cursor;
    private bool m_HasCursor = false;

    protected override void OnCreate()
    {
        SplineGraphComponent? graph = GetComponent<SplineGraphComponent>();
        if (graph == null)
            return;

        graph.Clear();

        SplineNodeId nWest  = graph.AddNode(new Vector3d(-750.0, 20.0,    0.0), new Vector3(0.0f, 0.0f,  1.0f));
        SplineNodeId nNorth = graph.AddNode(new Vector3d(   0.0, 20.0, -520.0), new Vector3(1.0f, 0.0f,  0.0f));
        SplineNodeId nEast  = graph.AddNode(new Vector3d( 750.0, 20.0,    0.0), new Vector3(0.0f, 0.0f, -1.0f));
        SplineNodeId nSouth = graph.AddNode(new Vector3d(   0.0, 20.0,  520.0), new Vector3(-1.0f, 0.0f, 0.0f));

        SplineEdgeId eWN = graph.ConnectSmooth(nWest,  new Vector3(0.0f, 0.0f, -1.0f), nNorth, new Vector3( 1.0f, 0.0f,  0.0f), SplineEdgeDirection.ForwardOnly);
        SplineEdgeId eNE = graph.ConnectSmooth(nNorth, new Vector3(1.0f, 0.0f,  0.0f), nEast,  new Vector3( 0.0f, 0.0f,  1.0f), SplineEdgeDirection.ForwardOnly);
        SplineEdgeId eES = graph.ConnectSmooth(nEast,  new Vector3(0.0f, 0.0f,  1.0f), nSouth, new Vector3(-1.0f, 0.0f,  0.0f), SplineEdgeDirection.ForwardOnly);
        SplineEdgeId eSW = graph.ConnectSmooth(nSouth, new Vector3(-1.0f, 0.0f, 0.0f), nWest,  new Vector3( 0.0f, 0.0f, -1.0f), SplineEdgeDirection.ForwardOnly);

        double halfLen = graph.GetEdgeLength(eWN) * 0.5;
        SplineGraphSplitResult split = graph.SplitEdge(eWN, halfLen);
        SplineEdgeId startEdge = split.Success ? split.FirstEdge : eWN;

        if (split.Success)
        {
            SplineEdgeId bypass = graph.ConnectSmooth(split.NewNode, new Vector3(1.0f, 0.0f, 0.5f), nSouth, new Vector3(-1.0f, 0.0f, 0.0f), SplineEdgeDirection.ForwardOnly, 0, 1.25f);
            double bypassLen = graph.GetEdgeLength(bypass);
            graph.AddOccupancy(bypass, bypassLen * 0.25, bypassLen * 0.70, 9901);
        }

        SplineGraphRouteStep[] route = graph.FindPath(startEdge, true, eES, true);
        Log.Info($"[SplineGraphDemo] Built graph: {graph.NodeCount} nodes, {graph.EdgeCount} edges, route steps={route.Length}");

        m_Cursor = new SplineGraphCursor(startEdge, 0.0, true);
        m_HasCursor = startEdge.IsValid;
    }

    protected override void OnUpdate(float deltaTime)
    {
        if (!m_HasCursor || !Mover.IsValid)
            return;

        SplineGraphComponent? graph = GetComponent<SplineGraphComponent>();
        if (graph == null)
            return;

        graph.AdvanceCursor(ref m_Cursor, Speed * deltaTime);
        SplineFrame frame = graph.EvaluateCursorFrame(m_Cursor);

        TransformComponent graphXf = GetComponent<TransformComponent>();
        TransformComponent moverXf = Mover.GetComponent<TransformComponent>();

        Vector3d worldPos = graphXf.WorldPosition + frame.Position;
        float yaw = MathF.Atan2(frame.Forward.X, frame.Forward.Z);

        Transform t = moverXf.World;
        t.Position = worldPos;
        t.Rotation = new Vector3(0.0f, yaw, 0.0f);
        moverXf.World = t;
    }
}

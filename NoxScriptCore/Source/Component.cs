namespace Nox;

internal enum ComponentType
{
    Transform = 1,
    Animator = 2,
    CharacterController = 3,
    RigidBody3D = 4,
    TimelinePlayer = 5,
    ParticleEmitter = 6,
    Mesh = 7,
    AudioSource = 8,
    Vfx = 9,
    UIDocument = 10,
    Spline = 11,
    SplineGraph = 12,
    SplineFollower = 13,
    SplineMesh = 14,
    SplineInstancer = 15,
    SplineCollider2D = 16,
    NavAgent = 17,
    NavObstacle = 18,
    AnimatedSprite = 19,
    Camera2D = 20,
    Parallax2D = 21,
    Light2D = 22,
    LightOccluder2D = 23,
    Environment2D = 24,
    LineRenderer2D = 25,
    Particles2D = 26,
    Tilemap = 27,
    CapsuleCollider2D = 28,
    PolygonCollider2D = 29,
    CharacterBody2D = 30,
    Joint2D = 31,
    SpriteRenderer = 32,
    RigidBody2D = 33,
    Text = 34,
    CircleRenderer = 35,
    Camera = 36,
    BoxCollider2D = 37,
    CircleCollider2D = 38,
    Light = 39,
    PostProcessVolume = 40
}

public abstract class Component
{
    internal ulong EntityID { get; private set; }
    internal abstract ComponentType Type { get; }

    public Entity Entity => new(EntityID);

    internal void Bind(ulong entityID) => EntityID = entityID;
}

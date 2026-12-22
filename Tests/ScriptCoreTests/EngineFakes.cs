// What Tween.cs and Timer.cs need of the engine, without it: entities that exist or not, with a transform and a sprite colour.
namespace Nox;

internal enum ComponentType { SpriteRenderer = 32, Text = 34 }

public struct Transform
{
    public Vector3d Position;
    public Vector3 Rotation;
    public Vector3 Scale;
}

public readonly struct Entity
{
    public Entity(ulong id) => ID = id;
    public ulong ID { get; }
}

internal static class Log
{
    internal static readonly List<string> Messages = new();
    internal static void Info(string message) => Messages.Add(message);
    internal static void Error(string message) => Messages.Add(message);
}

internal static class InternalCallsEntity
{
    internal static readonly HashSet<ulong> Alive = new();
    internal static bool Exists(ulong id) => Alive.Contains(id);
}

internal static class InternalCalls
{
    internal static readonly Dictionary<ulong, Transform> Transforms = new();
    internal static Transform GetLocalTransform(ulong id) => Transforms.GetValueOrDefault(id);
    internal static void SetLocalTransform(ulong id, Transform value) => Transforms[id] = value;
    internal static bool HasComponent(ulong id, ComponentType type) => type == ComponentType.SpriteRenderer;
}

internal static class InternalCalls2D
{
    internal enum Property2D { SpriteColor, TextColor, CircleColor, LineColor, LineEndColor }
    internal static readonly Dictionary<(ulong, Property2D), Color> Colors = new();
    internal static Color GetColor(ulong id, Property2D property) => Colors.GetValueOrDefault((id, property));
    internal static void Set(ulong id, Property2D property, Color value) => Colors[(id, property)] = value;
}

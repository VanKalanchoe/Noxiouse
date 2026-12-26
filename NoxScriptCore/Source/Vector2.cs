using System.Runtime.InteropServices;

namespace Nox;

[StructLayout(LayoutKind.Sequential)]
public struct Vector2 : IEquatable<Vector2>
{
    public float X;
    public float Y;

    public Vector2(float x, float y) => (X, Y) = (x, y);

    public static Vector2 Zero => default;
    public static Vector2 One => new(1.0f, 1.0f);
    public static Vector2 Up => new(0.0f, 1.0f);
    public static Vector2 Down => new(0.0f, -1.0f);
    public static Vector2 Left => new(-1.0f, 0.0f);
    public static Vector2 Right => new(1.0f, 0.0f);

    public static Vector2 operator +(Vector2 a, Vector2 b) => new(a.X + b.X, a.Y + b.Y);
    public static Vector2 operator -(Vector2 a, Vector2 b) => new(a.X - b.X, a.Y - b.Y);
    public static Vector2 operator -(Vector2 value) => new(-value.X, -value.Y);
    public static Vector2 operator *(Vector2 value, float scale) => new(value.X * scale, value.Y * scale);
    public static Vector2 operator *(float scale, Vector2 value) => value * scale;
    /// <summary>Component by component.</summary>
    public static Vector2 operator *(Vector2 a, Vector2 b) => new(a.X * b.X, a.Y * b.Y);
    public static Vector2 operator /(Vector2 value, float divisor) => new(value.X / divisor, value.Y / divisor);
    public static bool operator ==(Vector2 a, Vector2 b) => a.X == b.X && a.Y == b.Y;
    public static bool operator !=(Vector2 a, Vector2 b) => !(a == b);

    /// <summary>A position in the 2D plane: z is 0.</summary>
    public static implicit operator Vector3d(Vector2 value) => new(value.X, value.Y, 0.0);
    /// <summary>A position's x and y.</summary>
    public static explicit operator Vector2(Vector3d value) => new((float)value.X, (float)value.Y);
    public static explicit operator Vector2(Vector3 value) => new(value.X, value.Y);

    public readonly float Length() => MathF.Sqrt(X * X + Y * Y);
    public readonly float LengthSquared() => X * X + Y * Y;

    /// <summary>The same direction with length 1; (0, 0) stays (0, 0).</summary>
    public readonly Vector2 Normalized()
    {
        float length = Length();
        return length > 1e-8f ? new Vector2(X / length, Y / length) : default;
    }

    /// <summary>Not longer than <paramref name="length"/> (a stick or WASD input: no faster diagonals with 1).</summary>
    public readonly Vector2 ClampLength(float length) => LengthSquared() > length * length ? Normalized() * length : this;

    /// <summary>Turned by an angle in radians, counter-clockwise.</summary>
    public readonly Vector2 Rotated(float radians)
    {
        (float sin, float cos) = MathF.SinCos(radians);
        return new Vector2(X * cos - Y * sin, X * sin + Y * cos);
    }

    /// <summary>Radians, counter-clockwise from the right.</summary>
    public readonly float Angle() => MathF.Atan2(Y, X);
    /// <summary>A quarter turn counter-clockwise.</summary>
    public readonly Vector2 Perpendicular() => new(-Y, X);

    /// <summary>A direction from an angle in radians.</summary>
    public static Vector2 FromAngle(float radians, float length = 1.0f)
    {
        (float sin, float cos) = MathF.SinCos(radians);
        return new Vector2(cos * length, sin * length);
    }

    public static float Dot(Vector2 a, Vector2 b) => a.X * b.X + a.Y * b.Y;
    /// <summary>Above 0 when b is counter-clockwise (left) of a.</summary>
    public static float Cross(Vector2 a, Vector2 b) => a.X * b.Y - a.Y * b.X;
    public static float Distance(Vector2 a, Vector2 b) => (a - b).Length();
    public static float DistanceSquared(Vector2 a, Vector2 b) => (a - b).LengthSquared();
    public static Vector2 Lerp(Vector2 a, Vector2 b, float t) => a + (b - a) * Math.Clamp(t, 0.0f, 1.0f);
    /// <summary>A step of at most <paramref name="maxStep"/> towards the target, never past it (speed * deltaTime).</summary>
    public static Vector2 MoveTowards(Vector2 from, Vector2 to, float maxStep)
    {
        Vector2 way = to - from;
        float length = way.Length();
        return length <= maxStep || length < 1e-8f ? to : from + way * (maxStep / length);
    }

    /// <summary>
    /// Glides towards the target the same at every frame rate: <paramref name="speed"/> 5 is soft, 15 tight. (Lerp with speed * deltaTime
    /// is faster at some frame rates than at others.)
    /// </summary>
    public static Vector2 Damp(Vector2 from, Vector2 to, float speed, float deltaTime) => to + (from - to) * MathF.Exp(-speed * deltaTime);

    /// <summary>A velocity bounced off a surface with this normal.</summary>
    public static Vector2 Reflect(Vector2 velocity, Vector2 normal) => velocity - normal * (2.0f * Dot(velocity, normal));

    public static Vector2 Min(Vector2 a, Vector2 b) => new(MathF.Min(a.X, b.X), MathF.Min(a.Y, b.Y));
    public static Vector2 Max(Vector2 a, Vector2 b) => new(MathF.Max(a.X, b.X), MathF.Max(a.Y, b.Y));
    public static Vector2 Clamp(Vector2 value, Vector2 min, Vector2 max) => Min(Max(value, min), max);

    public readonly bool Equals(Vector2 other) => this == other;
    public override readonly bool Equals(object? other) => other is Vector2 value && this == value;
    public override readonly int GetHashCode() => HashCode.Combine(X, Y);
    public override readonly string ToString() => $"({X:0.###}, {Y:0.###})";
}

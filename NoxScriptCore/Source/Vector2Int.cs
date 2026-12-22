using System.Runtime.InteropServices;

namespace Nox;

/// <summary>A pair of whole numbers: a tile map's cell, a grid position.</summary>
[StructLayout(LayoutKind.Sequential)]
public struct Vector2Int : IEquatable<Vector2Int>
{
    public int X;
    public int Y;

    public Vector2Int(int x, int y) => (X, Y) = (x, y);

    public static Vector2Int Zero => default;
    public static Vector2Int One => new(1, 1);
    public static Vector2Int Up => new(0, 1);
    public static Vector2Int Down => new(0, -1);
    public static Vector2Int Left => new(-1, 0);
    public static Vector2Int Right => new(1, 0);

    public static Vector2Int operator +(Vector2Int a, Vector2Int b) => new(a.X + b.X, a.Y + b.Y);
    public static Vector2Int operator -(Vector2Int a, Vector2Int b) => new(a.X - b.X, a.Y - b.Y);
    public static Vector2Int operator -(Vector2Int value) => new(-value.X, -value.Y);
    public static Vector2Int operator *(Vector2Int value, int scale) => new(value.X * scale, value.Y * scale);
    public static Vector2Int operator *(int scale, Vector2Int value) => value * scale;
    public static bool operator ==(Vector2Int a, Vector2Int b) => a.X == b.X && a.Y == b.Y;
    public static bool operator !=(Vector2Int a, Vector2Int b) => !(a == b);

    public static implicit operator Vector2(Vector2Int value) => new(value.X, value.Y);

    /// <summary>The cell a position lies in (rounded down, also below zero).</summary>
    public static Vector2Int Floor(Vector2 value) => new((int)MathF.Floor(value.X), (int)MathF.Floor(value.Y));
    public static Vector2Int Round(Vector2 value) => new((int)MathF.Round(value.X), (int)MathF.Round(value.Y));

    /// <summary>Steps between two cells without diagonals.</summary>
    public static int ManhattanDistance(Vector2Int a, Vector2Int b) => Math.Abs(a.X - b.X) + Math.Abs(a.Y - b.Y);
    /// <summary>Steps between two cells with diagonals.</summary>
    public static int ChebyshevDistance(Vector2Int a, Vector2Int b) => Math.Max(Math.Abs(a.X - b.X), Math.Abs(a.Y - b.Y));

    public bool Equals(Vector2Int other) => this == other;
    public override bool Equals(object? other) => other is Vector2Int value && this == value;
    public override int GetHashCode() => HashCode.Combine(X, Y);
    public override string ToString() => $"({X}, {Y})";
}

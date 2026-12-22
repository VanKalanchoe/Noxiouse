namespace Nox;

/// <summary>
/// Smooth random values over the plane, the same for a seed every time: terrain, a flickering torch (<c>Noise.Perlin(time, 0)</c>), wind.
/// </summary>
public static class Noise
{
    /// <summary>Gradient noise, about -1..1, 0 at whole numbers: scale the position (x * 0.05f) for how large its hills are.</summary>
    public static float Perlin(float x, float y, int seed = 0)
    {
        int cellX = (int)MathF.Floor(x), cellY = (int)MathF.Floor(y);
        float fx = x - cellX, fy = y - cellY;
        float u = Fade(fx), v = Fade(fy);
        float bottom = Mix(Gradient(cellX, cellY, seed, fx, fy), Gradient(cellX + 1, cellY, seed, fx - 1.0f, fy), u);
        float top = Mix(Gradient(cellX, cellY + 1, seed, fx, fy - 1.0f), Gradient(cellX + 1, cellY + 1, seed, fx - 1.0f, fy - 1.0f), u);
        return Mix(bottom, top, v) * 1.41421356f;
    }

    /// <summary>Several layers of <see cref="Perlin"/>, each twice as fine and half as strong: landscapes, clouds.</summary>
    public static float Fractal(float x, float y, int octaves = 4, int seed = 0)
    {
        float sum = 0.0f, strength = 1.0f, total = 0.0f;
        for (int i = 0; i < octaves; ++i)
        {
            sum += Perlin(x, y, seed + i * 7919) * strength;
            total += strength;
            strength *= 0.5f;
            x *= 2.0f;
            y *= 2.0f;
        }
        return total > 0.0f ? sum / total : 0.0f;
    }

    static float Fade(float t) => t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
    static float Mix(float a, float b, float t) => a + (b - a) * t;

    static float Gradient(int cellX, int cellY, int seed, float x, float y)
    {
        uint hash = unchecked((uint)cellX * 0x9E3779B1u ^ (uint)cellY * 0x85EBCA77u ^ (uint)seed * 0xC2B2AE3Du);
        hash = unchecked((hash ^ (hash >> 15)) * 0x2C1B3C6Du);
        hash = unchecked((hash ^ (hash >> 12)) * 0x297A2D39u);
        hash ^= hash >> 15;
        (float sin, float cos) = MathF.SinCos(hash * (MathF.Tau / 4294967296.0f));
        return x * cos + y * sin;
    }
}

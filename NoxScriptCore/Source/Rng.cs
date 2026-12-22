namespace Nox;

/// <summary>
/// Random numbers. The static functions share one generator, started differently in every Play; <c>new Rng(seed)</c> gives always the same
/// numbers for a seed (a world made from a seed, a test). Main thread, or one generator per job.
/// </summary>
public sealed class Rng
{
    // xoshiro128** (Blackman, Vigna): small and fast, good in every bit; the state from the seed by SplitMix64.
    uint m_A, m_B, m_C, m_D;

    static readonly Rng s_Shared = new(unchecked((ulong)System.Diagnostics.Stopwatch.GetTimestamp() * 0x9E3779B97F4A7C15UL) ^ (ulong)Environment.ProcessId);

    public Rng(ulong seed)
    {
        ulong first = SplitMix(ref seed), second = SplitMix(ref seed);
        (m_A, m_B, m_C, m_D) = ((uint)first, (uint)(first >> 32), (uint)second, (uint)(second >> 32) | 1u);
    }

    public Rng(int seed) : this((ulong)(uint)seed) { }

    static ulong SplitMix(ref ulong state)
    {
        state = unchecked(state + 0x9E3779B97F4A7C15UL);
        ulong z = state;
        z = unchecked((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9UL);
        z = unchecked((z ^ (z >> 27)) * 0x94D049BB133111EBUL);
        return z ^ (z >> 31);
    }

    public uint NextUInt()
    {
        uint result = unchecked(uint.RotateLeft(m_B * 5u, 7) * 9u);
        uint t = m_B << 9;
        m_C ^= m_A;
        m_D ^= m_B;
        m_B ^= m_C;
        m_A ^= m_D;
        m_C ^= t;
        m_D = uint.RotateLeft(m_D, 11);
        return result;
    }

    /// <summary>0 up to, not including, 1.</summary>
    public float NextFloat() => (NextUInt() >> 8) * (1.0f / 16777216.0f);
    public float NextRange(float min, float max) => min + (max - min) * NextFloat();

    /// <summary>A whole number from <paramref name="minInclusive"/> to one less than <paramref name="maxExclusive"/>, all equally likely.</summary>
    public int NextRange(int minInclusive, int maxExclusive)
    {
        if (maxExclusive <= minInclusive)
            return minInclusive;
        uint range = unchecked((uint)(maxExclusive - (long)minInclusive));
        // Lemire: the top of a 64-bit product; the few values that would come up once too often are drawn again.
        ulong product = (ulong)NextUInt() * range;
        uint low = (uint)product;
        if (low < range)
        {
            uint threshold = unchecked(0u - range) % range;
            while (low < threshold)
            {
                product = (ulong)NextUInt() * range;
                low = (uint)product;
            }
        }
        return (int)(minInclusive + (long)(product >> 32));
    }

    public bool NextChance(float probability) => NextFloat() < probability;
    public T NextPick<T>(IReadOnlyList<T> list) =>
        list.Count > 0 ? list[NextRange(0, list.Count)] : throw new ArgumentException("Rng.Pick: the list is empty", nameof(list));

    public void NextShuffle<T>(IList<T> list)
    {
        for (int i = list.Count - 1; i > 0; --i)
        {
            int j = NextRange(0, i + 1);
            (list[i], list[j]) = (list[j], list[i]);
        }
    }

    /// <summary>An index by its weight: weights 1, 3 give 1 three times as often as 0. -1 when all are 0.</summary>
    public int NextWeighted(ReadOnlySpan<float> weights)
    {
        float sum = 0.0f;
        foreach (float weight in weights)
            sum += MathF.Max(weight, 0.0f);
        if (sum <= 0.0f)
            return -1;
        float at = NextFloat() * sum;
        int last = -1;
        for (int i = 0; i < weights.Length; ++i)
        {
            if (weights[i] <= 0.0f)
                continue;
            last = i;
            at -= weights[i];
            if (at < 0.0f)
                break;
        }
        return last;
    }

    /// <summary>A direction of length 1.</summary>
    public Vector2 NextDirection() => Vector2.FromAngle(NextFloat() * MathF.Tau);
    /// <summary>A point in a circle around (0, 0), evenly spread.</summary>
    public Vector2 NextInCircle(float radius = 1.0f) => Vector2.FromAngle(NextFloat() * MathF.Tau, radius * MathF.Sqrt(NextFloat()));

    /// <summary>0 up to, not including, 1.</summary>
    public static float Value => s_Shared.NextFloat();
    public static float Range(float min, float max) => s_Shared.NextRange(min, max);
    /// <summary>A whole number; the second one never comes up: Range(0, 6) gives 0 to 5.</summary>
    public static int Range(int minInclusive, int maxExclusive) => s_Shared.NextRange(minInclusive, maxExclusive);
    /// <summary>True this often: 0.25 one time in four.</summary>
    public static bool Chance(float probability) => s_Shared.NextChance(probability);
    /// <summary>One of the list's (an array too).</summary>
    public static T Pick<T>(IReadOnlyList<T> list) => s_Shared.NextPick(list);
    public static void Shuffle<T>(IList<T> list) => s_Shared.NextShuffle(list);
    public static int Weighted(ReadOnlySpan<float> weights) => s_Shared.NextWeighted(weights);
    public static Vector2 Direction() => s_Shared.NextDirection();
    public static Vector2 InCircle(float radius = 1.0f) => s_Shared.NextInCircle(radius);
}

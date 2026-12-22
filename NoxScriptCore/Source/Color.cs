using System.Globalization;
using System.Runtime.InteropServices;

namespace Nox;

/// <summary>
/// A colour the renderer multiplies with (tints, lights, lines, text). The numbers are linear light, as the renderer works with them:
/// 0.5 is brighter than the middle grey of a paint program. Colours picked in a paint program go through <see cref="FromHex"/> or
/// <see cref="FromSrgb"/>: a white picture tinted with FromHex("#FF8800") shows as #FF8800.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct Color : IEquatable<Color>
{
    public float R;
    public float G;
    public float B;
    public float A;

    public Color(float r, float g, float b, float a = 1.0f) => (R, G, B, A) = (r, g, b, a);

    public static Color White => new(1.0f, 1.0f, 1.0f);
    public static Color Black => new(0.0f, 0.0f, 0.0f);
    /// <summary>Invisible (white with no alpha, so fading towards it does not darken).</summary>
    public static Color Clear => new(1.0f, 1.0f, 1.0f, 0.0f);
    public static Color Red => new(1.0f, 0.0f, 0.0f);
    public static Color Green => new(0.0f, 1.0f, 0.0f);
    public static Color Blue => new(0.0f, 0.0f, 1.0f);
    public static Color Yellow => new(1.0f, 1.0f, 0.0f);

    /// <summary>
    /// A colour as designers write it: "#RRGGBB", "#RRGGBBAA", "#RGB" or "#RGBA", with or without the #. Text that is no colour throws a
    /// FormatException (<see cref="TryFromHex"/> does not).
    /// </summary>
    public static Color FromHex(string hex) =>
        TryFromHex(hex, out Color color) ? color : throw new FormatException($"'{hex}' is not a colour (#RRGGBB or #RRGGBBAA)");

    public static bool TryFromHex(string? hex, out Color color)
    {
        color = White;
        ReadOnlySpan<char> digits = hex.AsSpan().Trim();
        if (digits.StartsWith("#"))
            digits = digits[1..];
        bool isShort = digits.Length is 3 or 4;
        if (!isShort && digits.Length is not (6 or 8))
            return false;
        if (!uint.TryParse(digits, NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out uint value))
            return false;
        int count = isShort ? digits.Length : digits.Length / 2;
        Span<float> channels = stackalloc float[4] { 1.0f, 1.0f, 1.0f, 1.0f };
        for (int i = 0; i < count; ++i)
        {
            int shift = (count - 1 - i) * (isShort ? 4 : 8);
            channels[i] = isShort ? ((value >> shift) & 0xF) / 15.0f : ((value >> shift) & 0xFF) / 255.0f;
        }
        color = FromSrgb(channels[0], channels[1], channels[2], channels[3]);
        return true;
    }

    /// <summary>From the 0..1 numbers of a paint program or colour picker (sRGB); alpha stays as it is.</summary>
    public static Color FromSrgb(float r, float g, float b, float a = 1.0f) => new(ToLinear(r), ToLinear(g), ToLinear(b), a);

    /// <summary>Hue 0..1 (0 red, 1/3 green, 2/3 blue), saturation and value 0..1, as a colour picker shows them.</summary>
    public static Color FromHsv(float hue, float saturation, float value, float a = 1.0f)
    {
        hue = (hue - MathF.Floor(hue)) * 6.0f;
        int sector = (int)hue;
        float fraction = hue - sector;
        float p = value * (1.0f - saturation);
        float q = value * (1.0f - saturation * fraction);
        float t = value * (1.0f - saturation * (1.0f - fraction));
        return sector switch
        {
            1 => FromSrgb(q, value, p, a),
            2 => FromSrgb(p, value, t, a),
            3 => FromSrgb(p, q, value, a),
            4 => FromSrgb(t, p, value, a),
            5 => FromSrgb(value, p, q, a),
            _ => FromSrgb(value, t, p, a)
        };
    }

    /// <summary>"#RRGGBBAA" as it shows on the screen.</summary>
    public readonly string ToHex() => $"#{ToByte(ToSrgb(R)):X2}{ToByte(ToSrgb(G)):X2}{ToByte(ToSrgb(B)):X2}{ToByte(A):X2}";

    public static Color Lerp(Color a, Color b, float t)
    {
        t = Math.Clamp(t, 0.0f, 1.0f);
        return new(a.R + (b.R - a.R) * t, a.G + (b.G - a.G) * t, a.B + (b.B - a.B) * t, a.A + (b.A - a.A) * t);
    }

    public readonly Color WithAlpha(float a) => new(R, G, B, a);

    public static Color operator *(Color a, Color b) => new(a.R * b.R, a.G * b.G, a.B * b.B, a.A * b.A);
    /// <summary>Brighter or darker; the alpha stays.</summary>
    public static Color operator *(Color color, float brightness) => new(color.R * brightness, color.G * brightness, color.B * brightness, color.A);
    public static bool operator ==(Color a, Color b) => a.R == b.R && a.G == b.G && a.B == b.B && a.A == b.A;
    public static bool operator !=(Color a, Color b) => !(a == b);

    static float ToLinear(float value) => value <= 0.04045f ? value / 12.92f : MathF.Pow((value + 0.055f) / 1.055f, 2.4f);
    static float ToSrgb(float value) => value <= 0.0031308f ? value * 12.92f : 1.055f * MathF.Pow(value, 1.0f / 2.4f) - 0.055f;
    static int ToByte(float value) => (int)MathF.Round(Math.Clamp(value, 0.0f, 1.0f) * 255.0f);

    public readonly bool Equals(Color other) => this == other;
    public override readonly bool Equals(object? other) => other is Color color && this == color;
    public override readonly int GetHashCode() => HashCode.Combine(R, G, B, A);
    public override readonly string ToString() => $"Color({R:0.###}, {G:0.###}, {B:0.###}, {A:0.###})";
}

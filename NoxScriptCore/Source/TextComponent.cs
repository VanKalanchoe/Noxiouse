using P = Nox.InternalCalls2D.Property2D;
using T = Nox.InternalCalls2D.Text2D;

namespace Nox;

/// <summary>Which part of each line is at the entity's position.</summary>
public enum TextAlignment { Left = 0, Center, Right }

/// <summary>Which part of the whole text is at the entity's position; Baseline: the first line's.</summary>
public enum TextVerticalAlignment { Baseline = 0, Top, Middle, Bottom }

/// <summary>
/// Text in the world: a score, a damage number, a sign.
/// </summary>
public sealed class TextComponent : Component
{
    internal override ComponentType Type => ComponentType.Text;

    public string Text
    {
        get => InternalCalls2D.GetText(EntityID, T.TextString);
        set => InternalCalls2D.SetText(EntityID, T.TextString, value ?? string.Empty);
    }

    /// <summary>A font of the project ("Fonts/Pixel.ttf"), "" for the engine's own.</summary>
    public bool SetFont(string assetPath) => InternalCalls2D.SetText(EntityID, T.TextFont, assetPath);

    public Color Color
    {
        get => InternalCalls2D.GetColor(EntityID, P.TextColor);
        set => InternalCalls2D.Set(EntityID, P.TextColor, value);
    }

    /// <summary>World units a line is high, times the transform's scale.</summary>
    public float Size
    {
        get => InternalCalls2D.GetFloat(EntityID, P.TextSize);
        set => InternalCalls2D.Set(EntityID, P.TextSize, value);
    }

    public TextAlignment Alignment
    {
        get => (TextAlignment)(int)InternalCalls2D.GetVector(EntityID, P.TextAlign).X;
        set => InternalCalls2D.SetFirst(EntityID, P.TextAlign, (float)value);
    }

    public TextVerticalAlignment VerticalAlignment
    {
        get => (TextVerticalAlignment)(int)InternalCalls2D.GetVector(EntityID, P.TextAlign).Y;
        set => InternalCalls2D.SetSecond(EntityID, P.TextAlign, (float)value);
    }

    /// <summary>Lines break at this width in world units; 0: only where the text has a line break.</summary>
    public float WrapWidth
    {
        get => InternalCalls2D.GetFloat(EntityID, P.TextWrapWidth);
        set => InternalCalls2D.Set(EntityID, P.TextWrapWidth, value);
    }

    public float Kerning
    {
        get => InternalCalls2D.GetFloat(EntityID, P.TextKerning);
        set => InternalCalls2D.Set(EntityID, P.TextKerning, value);
    }

    public float LineSpacing
    {
        get => InternalCalls2D.GetFloat(EntityID, P.TextLineSpacing);
        set => InternalCalls2D.Set(EntityID, P.TextLineSpacing, value);
    }

    public Color OutlineColor
    {
        get => InternalCalls2D.GetColor(EntityID, P.TextOutlineColor);
        set => InternalCalls2D.Set(EntityID, P.TextOutlineColor, value);
    }

    /// <summary>0: none, 1: the most the font has room for.</summary>
    public float OutlineThickness
    {
        get => InternalCalls2D.GetFloat(EntityID, P.TextOutlineThickness);
        set => InternalCalls2D.Set(EntityID, P.TextOutlineThickness, value);
    }

    /// <summary>A rectangle behind the text; alpha 0: none.</summary>
    public Color BackgroundColor
    {
        get => InternalCalls2D.GetColor(EntityID, P.TextBackgroundColor);
        set => InternalCalls2D.Set(EntityID, P.TextBackgroundColor, value);
    }

    /// <summary>-16 (behind everything) to 15 (in front).</summary>
    public int SortingLayer
    {
        get => (int)InternalCalls2D.GetVector(EntityID, P.TextOrder).X;
        set => InternalCalls2D.SetFirst(EntityID, P.TextOrder, value);
    }

    /// <summary>Within the sorting layer: higher is in front.</summary>
    public int OrderInLayer
    {
        get => (int)InternalCalls2D.GetVector(EntityID, P.TextOrder).Y;
        set => InternalCalls2D.SetSecond(EntityID, P.TextOrder, value);
    }
}

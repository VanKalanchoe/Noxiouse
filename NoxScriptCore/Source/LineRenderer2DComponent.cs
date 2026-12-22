using P = Nox.InternalCalls2D.Property2D;
using T = Nox.InternalCalls2D.Text2D;

namespace Nox;

/// <summary>
/// A thick line through points: trails, ropes, lasers, paths.
/// </summary>
public sealed class LineRenderer2DComponent : Component
{
    internal override ComponentType Type => ComponentType.LineRenderer2D;

    /// <summary>The line's points in the entity's own space, copied.</summary>
    public void SetPoints(ReadOnlySpan<Vector2> points) => InternalCalls2D.SetPoints(EntityID, InternalCalls2D.Points2D.Line, points);
    public Vector2[] GetPoints() => InternalCalls2D.GetPoints(EntityID, InternalCalls2D.Points2D.Line);
    public void Clear() => SetPoints(default);
    /// <summary>A texture repeated along the line ("" for none).</summary>
    public bool SetTexture(string assetPath) => InternalCalls2D.SetText(EntityID, T.LineTexture, assetPath);

    /// <summary>At its start.</summary>
    public Color Color
    {
        get => InternalCalls2D.GetColor(EntityID, P.LineColor);
        set => InternalCalls2D.Set(EntityID, P.LineColor, value);
    }

    /// <summary>At its end.</summary>
    public Color EndColor
    {
        get => InternalCalls2D.GetColor(EntityID, P.LineEndColor);
        set => InternalCalls2D.Set(EntityID, P.LineEndColor, value);
    }

    /// <summary>World units, at its start.</summary>
    public float Width
    {
        get => InternalCalls2D.GetFloat(EntityID, P.LineWidth);
        set => InternalCalls2D.Set(EntityID, P.LineWidth, value);
    }

    /// <summary>At its end; negative: the same as <see cref="Width"/>.</summary>
    public float EndWidth
    {
        get => InternalCalls2D.GetFloat(EntityID, P.LineEndWidth);
        set => InternalCalls2D.Set(EntityID, P.LineEndWidth, value);
    }

    /// <summary>Back to the first point.</summary>
    public bool Closed
    {
        get => InternalCalls2D.GetBool(EntityID, P.LineClosed);
        set => InternalCalls2D.Set(EntityID, P.LineClosed, value);
    }

    public SpriteBlend Blend
    {
        get => (SpriteBlend)InternalCalls2D.GetInt(EntityID, P.LineBlend);
        set => InternalCalls2D.Set(EntityID, P.LineBlend, (float)value);
    }

    /// <summary>-16 (behind everything) to 15 (in front).</summary>
    public int SortingLayer
    {
        get => (int)InternalCalls2D.GetVector(EntityID, P.LineOrder).X;
        set => InternalCalls2D.SetFirst(EntityID, P.LineOrder, value);
    }

    /// <summary>Within the sorting layer: higher is in front.</summary>
    public int OrderInLayer
    {
        get => (int)InternalCalls2D.GetVector(EntityID, P.LineOrder).Y;
        set => InternalCalls2D.SetSecond(EntityID, P.LineOrder, value);
    }
}

/// <summary>
/// A circle or ring as wide as the entity's scale.
/// </summary>
public sealed class CircleRendererComponent : Component
{
    internal override ComponentType Type => ComponentType.CircleRenderer;

    public Color Color
    {
        get => InternalCalls2D.GetColor(EntityID, P.CircleColor);
        set => InternalCalls2D.Set(EntityID, P.CircleColor, value);
    }

    /// <summary>1: filled; less: a ring.</summary>
    public float Thickness
    {
        get => InternalCalls2D.GetFloat(EntityID, P.CircleThickness);
        set => InternalCalls2D.Set(EntityID, P.CircleThickness, value);
    }

    /// <summary>How soft its edge is.</summary>
    public float Fade
    {
        get => InternalCalls2D.GetFloat(EntityID, P.CircleFade);
        set => InternalCalls2D.Set(EntityID, P.CircleFade, value);
    }

    /// <summary>-16 (behind everything) to 15 (in front).</summary>
    public int SortingLayer
    {
        get => (int)InternalCalls2D.GetVector(EntityID, P.CircleOrder).X;
        set => InternalCalls2D.SetFirst(EntityID, P.CircleOrder, value);
    }

    /// <summary>Within the sorting layer: higher is in front.</summary>
    public int OrderInLayer
    {
        get => (int)InternalCalls2D.GetVector(EntityID, P.CircleOrder).Y;
        set => InternalCalls2D.SetSecond(EntityID, P.CircleOrder, value);
    }
}

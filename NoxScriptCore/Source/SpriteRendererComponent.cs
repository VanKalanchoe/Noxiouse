using P = Nox.InternalCalls2D.Property2D;
using T = Nox.InternalCalls2D.Text2D;

namespace Nox;

/// <summary>How a texture is read: the project's setting, hard pixels, or smoothed.</summary>
public enum SpriteFilter { ProjectDefault = 0, Nearest, Linear }
/// <summary>The picture once; nine-slice (corners keep their size); or repeated over <see cref="SpriteRendererComponent.DrawSize"/>.</summary>
public enum SpriteDrawMode { Simple = 0, Sliced, Tiled }
public enum SpriteBlend { Alpha = 0, Additive, Multiply }

/// <summary>
/// The entity's picture in 2D. Its size in the world is the picture's pixels divided by <see cref="PixelsPerUnit"/> (0: a 1 x 1 quad the
/// transform scales, whatever the picture).
/// </summary>
public sealed class SpriteRendererComponent : Component
{
    internal override ComponentType Type => ComponentType.SpriteRenderer;

    /// <summary>What the picture is multiplied with; its alpha fades it.</summary>
    public Color Color
    {
        get => InternalCalls2D.GetColor(EntityID, P.SpriteColor);
        set => InternalCalls2D.Set(EntityID, P.SpriteColor, value);
    }

    /// <summary>Mirrored left to right.</summary>
    public bool FlipH
    {
        get => InternalCalls2D.GetVector(EntityID, P.SpriteFlip).X != 0.0f;
        set => InternalCalls2D.SetFirst(EntityID, P.SpriteFlip, value ? 1.0f : 0.0f);
    }

    /// <summary>Upside down.</summary>
    public bool FlipV
    {
        get => InternalCalls2D.GetVector(EntityID, P.SpriteFlip).Y != 0.0f;
        set => InternalCalls2D.SetSecond(EntityID, P.SpriteFlip, value ? 1.0f : 0.0f);
    }

    /// <summary>Which picture of the sheet (<see cref="SetFrames"/>), row by row from the top left, from 0.</summary>
    public int Frame
    {
        get => InternalCalls2D.GetInt(EntityID, P.SpriteFrame);
        set => InternalCalls2D.Set(EntityID, P.SpriteFrame, value);
    }

    /// <summary>The point of the picture at the entity's position: (0, 0) bottom left, (0.5, 0.5) centre, (1, 1) top right.</summary>
    public Vector2 Pivot
    {
        get => InternalCalls2D.GetVector(EntityID, P.SpritePivot);
        set => InternalCalls2D.Set(EntityID, P.SpritePivot, value);
    }

    public SpriteDrawMode DrawMode
    {
        get => (SpriteDrawMode)InternalCalls2D.GetInt(EntityID, P.SpriteDrawMode);
        set => InternalCalls2D.Set(EntityID, P.SpriteDrawMode, (float)value);
    }

    /// <summary>The size drawn in world units when <see cref="DrawMode"/> is Sliced or Tiled.</summary>
    public Vector2 DrawSize
    {
        get => InternalCalls2D.GetVector(EntityID, P.SpriteDrawSize);
        set => InternalCalls2D.Set(EntityID, P.SpriteDrawSize, value);
    }

    /// <summary>Texture pixels to a world unit; 0: a 1 x 1 quad.</summary>
    public float PixelsPerUnit
    {
        get => InternalCalls2D.GetFloat(EntityID, P.SpritePixelsPerUnit);
        set => InternalCalls2D.Set(EntityID, P.SpritePixelsPerUnit, value);
    }

    /// <summary>Simple mode: how often the picture repeats over the quad.</summary>
    public float Tiling
    {
        get => InternalCalls2D.GetFloat(EntityID, P.SpriteTiling);
        set => InternalCalls2D.Set(EntityID, P.SpriteTiling, value);
    }

    /// <summary>-16 (behind everything) to 15 (in front).</summary>
    public int SortingLayer
    {
        get => (int)InternalCalls2D.GetVector(EntityID, P.SpriteOrder).X;
        set => InternalCalls2D.SetFirst(EntityID, P.SpriteOrder, value);
    }

    /// <summary>Within the sorting layer: higher is in front.</summary>
    public int OrderInLayer
    {
        get => (int)InternalCalls2D.GetVector(EntityID, P.SpriteOrder).Y;
        set => InternalCalls2D.SetSecond(EntityID, P.SpriteOrder, value);
    }

    /// <summary>Within its layer and order, the lower on the screen is in front (a top-down world).</summary>
    public bool SortByY
    {
        get => InternalCalls2D.GetVector(EntityID, P.SpriteYSort).X != 0.0f;
        set => InternalCalls2D.SetFirst(EntityID, P.SpriteYSort, value ? 1.0f : 0.0f);
    }

    /// <summary>Where its feet are from its position, for <see cref="SortByY"/>, world units.</summary>
    public float SortOffsetY
    {
        get => InternalCalls2D.GetVector(EntityID, P.SpriteYSort).Y;
        set => InternalCalls2D.SetSecond(EntityID, P.SpriteYSort, value);
    }

    /// <summary>Blends the picture towards this colour by its alpha: a white flash on a hit. Alpha 0: not at all.</summary>
    public Color FlashColor
    {
        get => InternalCalls2D.GetColor(EntityID, P.SpriteFlashColor);
        set => InternalCalls2D.Set(EntityID, P.SpriteFlashColor, value);
    }

    public SpriteFilter Filter
    {
        get => (SpriteFilter)InternalCalls2D.GetInt(EntityID, P.SpriteFilter);
        set => InternalCalls2D.Set(EntityID, P.SpriteFilter, (float)value);
    }

    public SpriteBlend Blend
    {
        get => (SpriteBlend)InternalCalls2D.GetInt(EntityID, P.SpriteBlend);
        set => InternalCalls2D.Set(EntityID, P.SpriteBlend, (float)value);
    }

    /// <summary>Not touched by 2D lights.</summary>
    public bool Unlit
    {
        get => InternalCalls2D.GetBool(EntityID, P.SpriteUnlit);
        set => InternalCalls2D.Set(EntityID, P.SpriteUnlit, value);
    }

    /// <summary>The texture's size in pixels; (0, 0) until it has loaded.</summary>
    public Vector2 TextureSize => InternalCalls2D.GetVector(EntityID, P.SpriteTextureSize);

    /// <summary>The picture's path in the project's Assets folder ("Sprites/Tree.png"), "" for none.</summary>
    public string Texture => InternalCalls2D.GetText(EntityID, T.SpriteTexture);

    /// <summary>
    /// Shows another picture: its path in the project's Assets folder ("Sprites/Tree.png"), "" for none. It loads in the background when
    /// nothing used it yet. False (and an error in the log) when the project has no such texture.
    /// </summary>
    public bool SetTexture(string assetPath) => InternalCalls2D.SetText(EntityID, T.SpriteTexture, assetPath);

    /// <summary>Shows only a part of the texture: pixels from the top left. A width of 0 shows all of it again.</summary>
    public void SetRegion(float x, float y, float w, float h) => InternalCalls2D.Set(EntityID, P.SpriteRegion, x, y, w, h);

    /// <summary>The texture (or its region) is a sheet of this many pictures; <see cref="Frame"/> picks one.</summary>
    public void SetFrames(int columns, int rows) => InternalCalls2D.Set(EntityID, P.SpriteFrames, columns, rows);
}

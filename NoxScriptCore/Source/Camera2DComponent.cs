using P = Nox.InternalCalls2D.Property2D;
using T = Nox.InternalCalls2D.Text2D;

namespace Nox;

/// <summary>
/// Moves the Camera of the same entity: follows a target after scripts and physics, stays inside limits, shakes.
/// </summary>
public sealed class Camera2DComponent : Component
{
    internal override ComponentType Type => ComponentType.Camera2D;

    public bool Enabled
    {
        get => InternalCalls2D.GetBool(EntityID, P.CameraEnabled);
        set => InternalCalls2D.Set(EntityID, P.CameraEnabled, value);
    }

    /// <summary>The entity followed; an invalid one (<c>default</c>): the camera stays where its transform is.</summary>
    public Entity Target
    {
        get => new(InternalCalls2D.GetCameraTarget(EntityID));
        set => InternalCalls2D.SetCameraTarget(EntityID, value.ID);
    }

    /// <summary>World units added to the target's position.</summary>
    public Vector2 Offset
    {
        get => InternalCalls2D.GetVector(EntityID, P.CameraOffset);
        set => InternalCalls2D.Set(EntityID, P.CameraOffset, value);
    }

    /// <summary>2 shows half as much of the world.</summary>
    public float Zoom
    {
        get => InternalCalls2D.GetFloat(EntityID, P.CameraZoom);
        set => InternalCalls2D.Set(EntityID, P.CameraZoom, value);
    }

    /// <summary>Glides after the target instead of being on it.</summary>
    public bool Smoothing
    {
        get => InternalCalls2D.GetVector(EntityID, P.CameraSmoothing).X != 0.0f;
        set => InternalCalls2D.SetFirst(EntityID, P.CameraSmoothing, value ? 1.0f : 0.0f);
    }

    /// <summary>How fast it catches up (1/s): 5 is soft, 15 tight; the same at every frame rate.</summary>
    public float SmoothingSpeed
    {
        get => InternalCalls2D.GetVector(EntityID, P.CameraSmoothing).Y;
        set => InternalCalls2D.SetSecond(EntityID, P.CameraSmoothing, value);
    }

    /// <summary>0..1 of half the view: how far from the centre the target gets before the camera follows.</summary>
    public Vector2 DragMargin
    {
        get => InternalCalls2D.GetVector(EntityID, P.CameraDragMargin);
        set => InternalCalls2D.Set(EntityID, P.CameraDragMargin, value);
    }

    /// <summary>The picture moves by whole texels (<see cref="PixelsPerUnit"/>).</summary>
    public bool PixelSnap
    {
        get => InternalCalls2D.GetVector(EntityID, P.CameraPixelSnap).X != 0.0f;
        set => InternalCalls2D.SetFirst(EntityID, P.CameraPixelSnap, value ? 1.0f : 0.0f);
    }

    public float PixelsPerUnit
    {
        get => InternalCalls2D.GetVector(EntityID, P.CameraPixelSnap).Y;
        set => InternalCalls2D.SetSecond(EntityID, P.CameraPixelSnap, value);
    }

    public Vector2 LimitMin => InternalCalls2D.GetVector(EntityID, P.CameraLimitMin);

    public Vector2 LimitMax => InternalCalls2D.GetVector(EntityID, P.CameraLimitMax);

    public bool HasLimits => InternalCalls2D.GetBool(EntityID, P.CameraLimitEnabled);

    /// <summary>How strong it shakes now, 0..1 (it moves by the square of it); dies down by itself.</summary>
    public float Trauma
    {
        get => InternalCalls2D.GetFloat(EntityID, P.CameraTrauma);
        set => InternalCalls2D.Set(EntityID, P.CameraTrauma, value);
    }

    /// <summary>The centre of the view in the world, without the shake.</summary>
    public Vector2 Position => InternalCalls2D.GetVector(EntityID, P.CameraPosition);

    /// <summary>How much of the world it shows, in world units.</summary>
    public Vector2 ViewSize => InternalCalls2D.GetVector(EntityID, P.CameraViewSize);

    /// <summary>The view never shows anything outside this rectangle (a level's edges); a level smaller than the view is centred.</summary>
    public void SetLimits(Vector2 min, Vector2 max)
    {
        InternalCalls2D.Set(EntityID, P.CameraLimitMin, min);
        InternalCalls2D.Set(EntityID, P.CameraLimitMax, max);
        InternalCalls2D.Set(EntityID, P.CameraLimitEnabled, true);
    }

    public void ClearLimits() => InternalCalls2D.Set(EntityID, P.CameraLimitEnabled, false);

    /// <summary>Shakes the view: 0.2 a step, 0.5 a hit, 1 an explosion. Several add up to at most 1.</summary>
    public void Shake(float trauma) => InternalCalls2D.Set(EntityID, P.CameraTrauma, Math.Clamp(Trauma + trauma, 0.0f, 1.0f));

    /// <summary>How the shake looks: world units at full strength, swings per second, and how much of it dies down in a second.</summary>
    public void SetShake(float amplitude, float frequency, float decay) => InternalCalls2D.Set(EntityID, P.CameraShakeSettings, amplitude, frequency, decay);

    /// <summary>To the target at once, without gliding there (after a teleport, a new room).</summary>
    public void Snap() => InternalCalls2D.SnapCamera(EntityID);
}

/// <summary>
/// A layer that scrolls with the camera at its own speed, and repeats: far hills, clouds. Everything under it moves along.
/// </summary>
public sealed class Parallax2DComponent : Component
{
    internal override ComponentType Type => ComponentType.Parallax2D;

    /// <summary>1: moves with the world, 0.5: half as fast (far away), 0: stays on the screen.</summary>
    public Vector2 ScrollScale
    {
        get => InternalCalls2D.GetVector(EntityID, P.ParallaxScrollScale);
        set => InternalCalls2D.Set(EntityID, P.ParallaxScrollScale, value);
    }

    /// <summary>World units per second it moves by itself (clouds).</summary>
    public Vector2 AutoScroll
    {
        get => InternalCalls2D.GetVector(EntityID, P.ParallaxAutoScroll);
        set => InternalCalls2D.Set(EntityID, P.ParallaxAutoScroll, value);
    }

    /// <summary>World units after which it repeats; 0: it does not on that axis.</summary>
    public Vector2 RepeatSize
    {
        get => InternalCalls2D.GetVector(EntityID, P.ParallaxRepeatSize);
        set => InternalCalls2D.Set(EntityID, P.ParallaxRepeatSize, value);
    }

    /// <summary>Moves the layer, world units.</summary>
    public Vector2 ScrollOffset
    {
        get => InternalCalls2D.GetVector(EntityID, P.ParallaxScrollOffset);
        set => InternalCalls2D.Set(EntityID, P.ParallaxScrollOffset, value);
    }
}

/// <summary>The entity's Camera. Follow, zoom, limits and shake of a 2D camera are in <see cref="Camera2DComponent"/>.</summary>
public sealed class CameraComponent : Component
{
    internal override ComponentType Type => ComponentType.Camera;

    /// <summary>The camera the game is seen through. Setting it takes the place of the primary camera before.</summary>
    public bool Primary
    {
        get => InternalCalls2D.GetBool(EntityID, P.CameraPrimary);
        set => InternalCalls2D.Set(EntityID, P.CameraPrimary, value);
    }

    /// <summary>An orthographic camera's height in world units (without the 2D camera's zoom). Setting it makes the camera orthographic; 0 for a perspective one.</summary>
    public float OrthographicSize
    {
        get => InternalCalls2D.GetFloat(EntityID, P.OrthographicSize);
        set => InternalCalls2D.Set(EntityID, P.OrthographicSize, value);
    }
}

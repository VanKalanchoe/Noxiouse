using P = Nox.InternalCalls2D.Property2D;
using T = Nox.InternalCalls2D.Text2D;

namespace Nox;

/// <summary>The shape of a <see cref="Light2DComponent"/>.</summary>
public enum LightType2D { Point = 0, Spot, Directional }

/// <summary>
/// A light on sprites, tiles and text. It only does something in a scene with an Environment 2D whose 2D Lighting is on.
/// </summary>
public sealed class Light2DComponent : Component
{
    internal override ComponentType Type => ComponentType.Light2D;

    public bool Enabled
    {
        get => InternalCalls2D.GetBool(EntityID, P.LightEnabled);
        set => InternalCalls2D.Set(EntityID, P.LightEnabled, value);
    }

    public LightType2D LightType
    {
        get => (LightType2D)InternalCalls2D.GetInt(EntityID, P.LightType);
        set => InternalCalls2D.Set(EntityID, P.LightType, (float)value);
    }

    public Color Color
    {
        get => InternalCalls2D.GetColor(EntityID, P.LightColor);
        set => InternalCalls2D.Set(EntityID, P.LightColor, value);
    }

    /// <summary>How bright.</summary>
    public float Energy
    {
        get => InternalCalls2D.GetFloat(EntityID, P.LightEnergy);
        set => InternalCalls2D.Set(EntityID, P.LightEnergy, value);
    }

    /// <summary>World units to where it has faded out.</summary>
    public float Radius
    {
        get => InternalCalls2D.GetFloat(EntityID, P.LightRadius);
        set => InternalCalls2D.Set(EntityID, P.LightRadius, value);
    }

    /// <summary>Full strength up to here, world units.</summary>
    public float InnerRadius
    {
        get => InternalCalls2D.GetFloat(EntityID, P.LightInnerRadius);
        set => InternalCalls2D.Set(EntityID, P.LightInnerRadius, value);
    }

    /// <summary>The curve of the fade: 1 even, higher falls off faster.</summary>
    public float Falloff
    {
        get => InternalCalls2D.GetFloat(EntityID, P.LightFalloff);
        set => InternalCalls2D.Set(EntityID, P.LightFalloff, value);
    }

    /// <summary>A spot's whole cone in degrees; it shines along the entity's right (rotation 0).</summary>
    public float SpotAngle
    {
        get => InternalCalls2D.GetFloat(EntityID, P.LightSpotAngle);
        set => InternalCalls2D.Set(EntityID, P.LightSpotAngle, value);
    }

    /// <summary>Takes light away instead of adding it (a dark aura).</summary>
    public bool Subtract
    {
        get => InternalCalls2D.GetBool(EntityID, P.LightBlend);
        set => InternalCalls2D.Set(EntityID, P.LightBlend, value);
    }

    /// <summary>Light Occluder 2D entities block it.</summary>
    public bool CastShadows
    {
        get => InternalCalls2D.GetVector(EntityID, P.LightShadows).X != 0.0f;
        set => InternalCalls2D.SetFirst(EntityID, P.LightShadows, value ? 1.0f : 0.0f);
    }

    /// <summary>0 no shadow, 1 black.</summary>
    public float ShadowStrength
    {
        get => InternalCalls2D.GetVector(EntityID, P.LightShadows).Y;
        set => InternalCalls2D.SetSecond(EntityID, P.LightShadows, value);
    }
}

/// <summary>
/// Blocks 2D lights that cast shadows: a polygon, or the entity's 2D collider when it has no points.
/// </summary>
public sealed class LightOccluder2DComponent : Component
{
    internal override ComponentType Type => ComponentType.LightOccluder2D;

    /// <summary>The outline in the entity's own space.</summary>
    public void SetPoints(ReadOnlySpan<Vector2> points) => InternalCalls2D.SetPoints(EntityID, InternalCalls2D.Points2D.Occluder, points);
    public Vector2[] GetPoints() => InternalCalls2D.GetPoints(EntityID, InternalCalls2D.Points2D.Occluder);
}

/// <summary>
/// The scene's 2D settings: the light everywhere (a night: a dark blue), the colour behind everything.
/// </summary>
public sealed class Environment2DComponent : Component
{
    internal override ComponentType Type => ComponentType.Environment2D;

    /// <summary>Off: 2D is drawn at full brightness and 2D lights do nothing.</summary>
    public bool Lighting
    {
        get => InternalCalls2D.GetBool(EntityID, P.EnvironmentLighting);
        set => InternalCalls2D.Set(EntityID, P.EnvironmentLighting, value);
    }

    /// <summary>What unlit 2D is multiplied with while Lighting is on.</summary>
    public Color AmbientColor
    {
        get => InternalCalls2D.GetColor(EntityID, P.EnvironmentAmbient);
        set => InternalCalls2D.Set(EntityID, P.EnvironmentAmbient, value);
    }

    public float AmbientEnergy
    {
        get => InternalCalls2D.GetFloat(EntityID, P.EnvironmentAmbientEnergy);
        set => InternalCalls2D.Set(EntityID, P.EnvironmentAmbientEnergy, value);
    }

    /// <summary>Behind everything (while <see cref="OverrideBackground"/>).</summary>
    public Color BackgroundColor
    {
        get => InternalCalls2D.GetColor(EntityID, P.EnvironmentBackground);
        set => InternalCalls2D.Set(EntityID, P.EnvironmentBackground, value);
    }

    /// <summary>The flat background colour instead of the 3D world's sky.</summary>
    public bool OverrideBackground
    {
        get => InternalCalls2D.GetBool(EntityID, P.EnvironmentOverrideBackground);
        set => InternalCalls2D.Set(EntityID, P.EnvironmentOverrideBackground, value);
    }

    /// <summary>2D physics gravity in m/s2 as the scene sets it; <see cref="Physics2D.Gravity"/> changes the running one.</summary>
    public Vector2 Gravity => InternalCalls2D.GetVector(EntityID, P.EnvironmentGravity);
}

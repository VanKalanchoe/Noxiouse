using P = Nox.InternalCalls2D.Property2D;
using T = Nox.InternalCalls2D.Text2D;

namespace Nox;

/// <summary>Where 2D particles are born: at the point, in a circle, on a ring, in a box.</summary>
public enum ParticleShape2D { Point = 0, Circle, Ring, Box }

/// <summary>
/// Particles drawn as sprites in the 2D order: dust, sparks, leaves, rain.
/// </summary>
public sealed class Particles2DComponent : Component
{
    internal override ComponentType Type => ComponentType.Particles2D;

    /// <summary>Bears particles. A One Shot reads false once its cycle is over; true again starts another one.</summary>
    public bool Emitting
    {
        get => InternalCalls2D.GetBool(EntityID, P.ParticlesEmitting);
        set => InternalCalls2D.Set(EntityID, P.ParticlesEmitting, value);
    }

    /// <summary>Starts over: the particles out there go and a new cycle begins (also a One Shot's).</summary>
    public void Restart() => InternalCalls2D.RestartParticles(EntityID, true);
    /// <summary>Bears this many at once, whether it is emitting or not; a hit's sparks.</summary>
    public void Emit(int count) => InternalCalls2D.EmitParticles(EntityID, count);
    /// <summary>A picture for each particle ("" for a square).</summary>
    public bool SetTexture(string assetPath) => InternalCalls2D.SetText(EntityID, T.ParticlesTexture, assetPath);

    /// <summary>How many are alive at once.</summary>
    public int Amount
    {
        get => InternalCalls2D.GetInt(EntityID, P.ParticlesAmount);
        set => InternalCalls2D.Set(EntityID, P.ParticlesAmount, value);
    }

    public int AliveCount => InternalCalls2D.GetInt(EntityID, P.ParticlesAlive);

    /// <summary>Nothing is born any more and nothing is left: the effect can go.</summary>
    public bool IsFinished => InternalCalls2D.GetBool(EntityID, P.ParticlesFinished);

    /// <summary>One cycle of <see cref="Amount"/> particles, then no more.</summary>
    public bool OneShot
    {
        get => InternalCalls2D.GetBool(EntityID, P.ParticlesOneShot);
        set => InternalCalls2D.Set(EntityID, P.ParticlesOneShot, value);
    }

    /// <summary>Seconds.</summary>
    public float Lifetime
    {
        get => InternalCalls2D.GetVector(EntityID, P.ParticlesLifetime).X;
        set => InternalCalls2D.SetFirst(EntityID, P.ParticlesLifetime, value);
    }

    /// <summary>0..1: up to this part of the lifetime shorter.</summary>
    public float LifetimeRandomness
    {
        get => InternalCalls2D.GetVector(EntityID, P.ParticlesLifetime).Y;
        set => InternalCalls2D.SetSecond(EntityID, P.ParticlesLifetime, value);
    }

    /// <summary>0: evenly over the lifetime, 1: all at once.</summary>
    public float Explosiveness
    {
        get => InternalCalls2D.GetFloat(EntityID, P.ParticlesExplosiveness);
        set => InternalCalls2D.Set(EntityID, P.ParticlesExplosiveness, value);
    }

    public float SpeedScale
    {
        get => InternalCalls2D.GetFloat(EntityID, P.ParticlesSpeedScale);
        set => InternalCalls2D.Set(EntityID, P.ParticlesSpeedScale, value);
    }

    /// <summary>The particles move with the entity.</summary>
    public bool LocalSpace
    {
        get => InternalCalls2D.GetBool(EntityID, P.ParticlesLocalSpace);
        set => InternalCalls2D.Set(EntityID, P.ParticlesLocalSpace, value);
    }

    /// <summary>Where they are born: a radius (Circle, Ring) in <paramref name="extents"/>.X or half a box, world units.</summary>
    public void SetShape(ParticleShape2D shape, Vector2 extents) => InternalCalls2D.Set(EntityID, P.ParticlesShape, (float)shape, extents.X, extents.Y);
    /// <summary>Degrees, counter-clockwise from the right (90: up), and how far they spread to either side (180: everywhere).</summary>
    public void SetDirection(float degrees, float spread) => InternalCalls2D.Set(EntityID, P.ParticlesDirection, degrees, spread);
    /// <summary>World units per second at birth.</summary>
    public void SetSpeed(float min, float max) => InternalCalls2D.Set(EntityID, P.ParticlesSpeed, min, max);
    /// <summary>World units at birth; <paramref name="endScale"/>: of it at the end of life.</summary>
    public void SetSize(float min, float max, float endScale = 1.0f) => InternalCalls2D.Set(EntityID, P.ParticlesSize, min, max, endScale);
    /// <summary>Degrees at birth.</summary>
    public void SetAngle(float min, float max) => InternalCalls2D.Set(EntityID, P.ParticlesAngle, min, max);
    /// <summary>Degrees per second.</summary>
    public void SetSpin(float min, float max) => InternalCalls2D.Set(EntityID, P.ParticlesSpin, min, max);
    /// <summary>The texture is a sheet: played over the lifetime, or a random picture each.</summary>
    public void SetFrames(int columns, int rows, bool animate = false) => InternalCalls2D.Set(EntityID, P.ParticlesFrames, columns, rows, animate ? 1.0f : 0.0f);

    /// <summary>World units per second squared.</summary>
    public Vector2 Gravity
    {
        get => InternalCalls2D.GetVector(EntityID, P.ParticlesGravity);
        set => InternalCalls2D.Set(EntityID, P.ParticlesGravity, value);
    }

    /// <summary>How fast they lose speed (1/s).</summary>
    public float Damping
    {
        get => InternalCalls2D.GetFloat(EntityID, P.ParticlesDamping);
        set => InternalCalls2D.Set(EntityID, P.ParticlesDamping, value);
    }

    public Color StartColor
    {
        get => InternalCalls2D.GetColor(EntityID, P.ParticlesStartColor);
        set => InternalCalls2D.Set(EntityID, P.ParticlesStartColor, value);
    }

    public Color EndColor
    {
        get => InternalCalls2D.GetColor(EntityID, P.ParticlesEndColor);
        set => InternalCalls2D.Set(EntityID, P.ParticlesEndColor, value);
    }

    public SpriteBlend Blend
    {
        get => (SpriteBlend)InternalCalls2D.GetInt(EntityID, P.ParticlesBlend);
        set => InternalCalls2D.Set(EntityID, P.ParticlesBlend, (float)value);
    }

    /// <summary>Not touched by 2D lights.</summary>
    public bool Unlit
    {
        get => InternalCalls2D.GetBool(EntityID, P.ParticlesUnlit);
        set => InternalCalls2D.Set(EntityID, P.ParticlesUnlit, value);
    }

    /// <summary>0: other particles every time; else always the same (from the next <see cref="Restart"/>).</summary>
    public int Seed
    {
        get => InternalCalls2D.GetInt(EntityID, P.ParticlesSeed);
        set => InternalCalls2D.Set(EntityID, P.ParticlesSeed, value);
    }

    /// <summary>-16 (behind everything) to 15 (in front).</summary>
    public int SortingLayer
    {
        get => (int)InternalCalls2D.GetVector(EntityID, P.ParticlesOrder).X;
        set => InternalCalls2D.SetFirst(EntityID, P.ParticlesOrder, value);
    }

    /// <summary>Within the sorting layer: higher is in front.</summary>
    public int OrderInLayer
    {
        get => (int)InternalCalls2D.GetVector(EntityID, P.ParticlesOrder).Y;
        set => InternalCalls2D.SetSecond(EntityID, P.ParticlesOrder, value);
    }
}

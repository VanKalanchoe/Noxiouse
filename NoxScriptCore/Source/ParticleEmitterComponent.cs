namespace Nox;

/// <summary>
/// The entity's Particle Emitter (fire, smoke, sparks, dust). Its look and motion are set in the editor; scripts start and stop it
/// and fire bursts: <c>GetComponent&lt;ParticleEmitterComponent&gt;().Emit(40)</c> where a bullet hits.
/// </summary>
public sealed class ParticleEmitterComponent : Component
{
    internal override ComponentType Type => ComponentType.ParticleEmitter;

    /// <summary>Starts spawning; <paramref name="restart"/> also clears the particles and starts its timeline (and burst) over.</summary>
    public void Play(bool restart = false) => InternalCalls.PlayParticles(EntityID, restart);

    /// <summary>Stops spawning; the particles already out live on until their lifetime ends.</summary>
    public void Stop() => InternalCalls.StopParticles(EntityID);

    /// <summary>Spawns this many particles at once (on its next update), whether it is emitting or not.</summary>
    public void Emit(int count) => InternalCalls.EmitParticles(EntityID, count);

    /// <summary>
    /// Spawns this many particles at once at a place in the world, whatever the emitter's own: one emitter per effect (sparks, blood,
    /// smoke) serves every hit of a frame. <paramref name="direction"/> is where the emitter's up (+Y, the cone's axis) points there --
    /// e.g. the surface's normal; up when left out. Max Particles is shared by all of them. For an emitter simulated on the CPU (a GPU
    /// one spawns where it stands: use <c>Vfx.Spawn</c> for such an effect).
    /// </summary>
    public void EmitAt(Vector3d position, int count, Vector3 direction) => InternalCallsGame.EmitParticlesAt(EntityID, position, direction, count);
    public void EmitAt(Vector3d position, int count) => EmitAt(position, count, new Vector3(0.0f, 1.0f, 0.0f));

    public bool IsEmitting => InternalCalls.IsEmittingParticles(EntityID);

    /// <summary>How many particles are alive.</summary>
    public int ParticleCount => InternalCalls.GetParticleCount(EntityID);
}

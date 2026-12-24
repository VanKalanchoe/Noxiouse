#include "ParticleSystem.h"

#include "NoxCore/Math/Math.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <glm/gtc/constants.hpp>

#include "NoxCore/Core/WorldUnits.h"

namespace Nox::ParticleSystem
{
    namespace
    {
        // xorshift32 in [0, 1).
        float Next(uint32_t& state)
        {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            return static_cast<float>(state >> 8) * (1.0f / 16777216.0f);
        }

        float Range(uint32_t& state, float a, float b) { return a + (b - a) * Next(state); }
        float Signed(uint32_t& state) { return Next(state) * 2.0f - 1.0f; }

        // The emitter's rotation (its scale sizes the shape, never the speed).
        glm::mat3 RotationOf(const glm::mat4& world)
        {
            glm::mat3 rotation(world);
            for (int column = 0; column < 3; ++column)
            {
                const float length = glm::length(rotation[column]);
                if (length > 1e-6f)
                    rotation[column] /= length;
            }
            return rotation;
        }

        // `place`: spawns there instead of at the emitter (`world`), in the same space.
        void Spawn(ParticleEmitterComponent& emitter, const glm::mat4& world, uint32_t count, const glm::mat4* place = nullptr)
        {
            ParticleSimulation& simulation = emitter.Simulation;
            const size_t room = emitter.MaxParticles > simulation.Particles.size() ? emitter.MaxParticles - simulation.Particles.size() : 0;
            count = static_cast<uint32_t>(std::min<size_t>(count, room));
            if (count == 0)
                return;

            const float unit = WorldUnits::PerMeter();
            // What takes a new particle's local place into the simulation's space.
            const bool stay = emitter.LocalSpace && !place;
            const glm::mat4 toSimulation = !place ? world : emitter.LocalSpace ? glm::inverse(world) * *place : *place;
            const glm::mat3 rotation = RotationOf(toSimulation);
            uint32_t& random = simulation.Random;
            simulation.Particles.reserve(simulation.Particles.size() + count);
            for (uint32_t index = 0; index < count; ++index)
            {
                ParticleSimulation::Particle particle;
                glm::vec3 local(0.0f);
                glm::vec3 velocity = emitter.Velocity;
                switch (emitter.Shape)
                {
                case ParticleShape::Sphere:
                {
                    glm::vec3 point;
                    do
                        point = glm::vec3(Signed(random), Signed(random), Signed(random));
                    while (glm::dot(point, point) > 1.0f);
                    local = point * emitter.ShapeSize.x;
                    break;
                }
                case ParticleShape::Box:
                    local = glm::vec3(Signed(random), Signed(random), Signed(random)) * emitter.ShapeSize;
                    break;
                case ParticleShape::Cone:
                {
                    // From a disc (uniform), along a direction within the cone around +Y, at the speed of Velocity.
                    const float radius = emitter.ShapeSize.x * std::sqrt(Next(random));
                    const float around = glm::two_pi<float>() * Next(random);
                    local = glm::vec3(radius * std::cos(around), 0.0f, radius * std::sin(around));
                    const float cosMax = std::cos(glm::radians(glm::clamp(emitter.ConeAngle, 0.0f, 180.0f)));
                    const float cosTheta = 1.0f - (1.0f - cosMax) * Next(random);
                    const float sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));
                    const float phi = glm::two_pi<float>() * Next(random);
                    velocity = glm::vec3(sinTheta * std::cos(phi), cosTheta, sinTheta * std::sin(phi)) * glm::length(emitter.Velocity);
                    break;
                }
                case ParticleShape::Point:
                case ParticleShape::MeshSurface:
                    break;
                }
                velocity += glm::vec3(Signed(random), Signed(random), Signed(random)) * emitter.VelocityRandom;
                local *= unit;
                velocity *= unit;

                if (stay)
                {
                    particle.Position = local;
                    particle.Velocity = velocity;
                }
                else
                {
                    particle.Position = glm::vec3(toSimulation * glm::vec4(local, 1.0f));
                    particle.Velocity = rotation * velocity;
                }
                particle.Lifetime = std::max(Range(random, emitter.LifetimeMin, emitter.LifetimeMax), 0.01f);
                particle.Rotation = glm::two_pi<float>() * Next(random);
                particle.Spin = glm::radians(Range(random, emitter.SpinMin, emitter.SpinMax));
                particle.SizeScale = std::max(1.0f + glm::clamp(emitter.SizeRandom, 0.0f, 1.0f) * Signed(random), 0.05f);
                particle.Variation = Next(random);
                simulation.Particles.push_back(particle);
            }
        }
    }

    void Restart(ParticleEmitterComponent& emitter)
    {
        ParticleSimulation& simulation = emitter.Simulation;
        simulation.Particles.clear();
        simulation.Time = 0.0f;
        simulation.SpawnCarry = 0.0f;
        simulation.BurstDone = false;
        simulation.Started = true;
        simulation.PendingGpuSpawnCount = 0;
        simulation.GpuNeedsReset = true;
        // Emitters differ (one sequence each), whatever their settings.
        simulation.Random = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&emitter) * 2654435761u) | 1u;
    }

    void Simulate(ParticleEmitterComponent& emitter, const glm::dmat4& worldTransform, float dt)
    {
        ParticleSimulation& simulation = emitter.Simulation;
        if (!simulation.Started)
            Restart(emitter);
        simulation.BurstEvents = 0;
        // World-space particles live relative to the simulation's origin (large world coordinates). It moves to the emitter when
        // there is nothing to carry over, or once the emitter is a kilometre away (the particles are moved with it).
        const glm::dvec3 emitterPosition(worldTransform[3]);
        const double rebaseDistance = WorldUnits::FromMeters(1000.0f);
        if (simulation.Particles.empty() || emitter.LocalSpace || glm::length(emitterPosition - simulation.Origin) > rebaseDistance)
        {
            const glm::vec3 shift = glm::vec3(simulation.Origin - emitterPosition);
            if (!emitter.LocalSpace)
            {
                for (ParticleSimulation::Particle& particle : simulation.Particles)
                    particle.Position += shift;
            }
            simulation.Origin = emitterPosition;
        }
        const glm::mat4 world = Math::RelativeTo(worldTransform, simulation.Origin);
        dt = glm::clamp(dt, 0.0f, 0.1f); // a hitch does not throw every particle across the scene

        // 1. Move and retire. Gravity points down the world; in the emitter's space it turns with the entity.
        glm::vec3 gravity(0.0f, -9.81f * emitter.Gravity * WorldUnits::PerMeter(), 0.0f);
        if (emitter.LocalSpace)
            gravity = glm::transpose(RotationOf(world)) * gravity;
        const float drag = emitter.Drag > 0.0f ? std::exp(-emitter.Drag * dt) : 1.0f;
        std::vector<ParticleSimulation::Particle>& particles = simulation.Particles;
        for (size_t index = 0; index < particles.size();)
        {
            ParticleSimulation::Particle& particle = particles[index];
            particle.Age += dt;
            if (particle.Age >= particle.Lifetime)
            {
                particle = particles.back();
                particles.pop_back();
                continue;
            }
            particle.Velocity = (particle.Velocity + gravity * dt) * drag;
            particle.Position += particle.Velocity * dt;
            particle.Rotation += particle.Spin * dt;
            ++index;
        }

        // 2. Spawn.
        if (simulation.PendingBurst > 0)
        {
            Spawn(emitter, world, simulation.PendingBurst);
            simulation.PendingBurst = 0;
            ++simulation.BurstEvents;
        }
        for (const ParticleSimulation::BurstAt& burst : simulation.PendingBurstsAt)
        {
            // The emitter's scale (it sizes the shape), turned so that its +Y is the burst's direction.
            const float length = glm::length(burst.Direction);
            const glm::vec3 up = length > 1e-6f ? burst.Direction / length : glm::vec3(0.0f, 1.0f, 0.0f);
            const glm::vec3 side = glm::normalize(glm::cross(std::abs(up.x) < 0.9f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 0.0f, 1.0f), up));
            const glm::vec3 scale(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])));
            const glm::mat4 place(glm::vec4(side * scale.x, 0.0f), glm::vec4(up * scale.y, 0.0f), glm::vec4(glm::cross(side, up) * scale.z, 0.0f),
                                  glm::vec4(glm::vec3(burst.Position - simulation.Origin), 1.0f));
            Spawn(emitter, world, burst.Count, &place);
        }
        simulation.PendingBurstsAt.clear();
        if (!emitter.Emitting)
            return;
        const float duration = std::max(emitter.Duration, 0.01f);
        if (!simulation.BurstDone)
        {
            Spawn(emitter, world, emitter.Burst);
            simulation.BurstDone = true;
            simulation.BurstEvents += emitter.Burst > 0;
        }
        if (emitter.Looping || simulation.Time < duration)
        {
            simulation.SpawnCarry += std::max(emitter.SpawnRate, 0.0f) * dt;
            const float whole = std::floor(simulation.SpawnCarry);
            simulation.SpawnCarry -= whole;
            Spawn(emitter, world, static_cast<uint32_t>(std::min(whole, 1.0e6f)));
        }
        simulation.Time += dt;
        if (emitter.Looping && simulation.Time >= duration)
        {
            simulation.Time = std::fmod(simulation.Time, duration);
            simulation.BurstDone = false;
        }
    }

    void StepGpuTimeline(ParticleEmitterComponent& emitter, float dt)
    {
        ParticleSimulation& simulation = emitter.Simulation;
        simulation.BurstEvents = 0;
        simulation.PendingGpuSpawnCount = 0;
        if (dt <= 0.0f)
            return;
        dt = std::min(dt, 0.1f);
        const float duration = std::max(emitter.Duration, 0.01f);
        uint32_t toSpawn = 0;
        if (simulation.PendingBurst > 0)
        {
            toSpawn += simulation.PendingBurst;
            simulation.PendingBurst = 0;
            simulation.BurstEvents += 1;
        }
        if (emitter.Emitting)
        {
            if (!simulation.BurstDone)
            {
                toSpawn += emitter.Burst;
                simulation.BurstDone = true;
                simulation.BurstEvents += emitter.Burst > 0 ? 1u : 0u;
            }
            if (emitter.Looping || simulation.Time < duration)
            {
                simulation.SpawnCarry += std::max(emitter.SpawnRate, 0.0f) * dt;
                const float whole = std::floor(simulation.SpawnCarry);
                simulation.SpawnCarry -= whole;
                toSpawn += static_cast<uint32_t>(std::min(whole, 1.0e6f));
            }
            simulation.Time += dt;
            if (emitter.Looping && simulation.Time >= duration)
            {
                simulation.Time = std::fmod(simulation.Time, duration);
                simulation.BurstDone = false;
            }
        }
        simulation.PendingGpuSpawnCount = std::min(toSpawn, std::max(emitter.MaxParticles, 1u));
    }

    namespace
    {
        // Linear between the keys around t; the keys need not be sorted.
        template<typename Key, typename Value, typename Get>
        Value EvaluateKeys(const std::vector<Key>& keys, float t, Get get)
        {
            const Key* before = nullptr;
            const Key* after = nullptr;
            for (const Key& key : keys)
            {
                if (key.Time <= t && (!before || key.Time >= before->Time))
                    before = &key;
                if (key.Time >= t && (!after || key.Time <= after->Time))
                    after = &key;
            }
            if (!before)
                return get(*after);
            if (!after)
                return get(*before);
            const float span = after->Time - before->Time;
            return span > 1e-6f ? glm::mix(get(*before), get(*after), (t - before->Time) / span) : get(*before);
        }
    }

    glm::vec4 ColorOverLife(const ParticleEmitterComponent& emitter, float t)
    {
        if (emitter.ColorOverLife.size() >= 2)
            return EvaluateKeys<ParticleColorKey, glm::vec4>(emitter.ColorOverLife, t, [](const ParticleColorKey& key) { return key.Color; });
        return glm::mix(emitter.ColorStart, emitter.ColorEnd, t);
    }

    float SizeOverLife(const ParticleEmitterComponent& emitter, float t)
    {
        if (emitter.SizeOverLife.size() >= 2)
            return EvaluateKeys<ParticleSizeKey, float>(emitter.SizeOverLife, t, [](const ParticleSizeKey& key) { return key.Size; });
        return glm::mix(emitter.SizeStart, emitter.SizeEnd, t);
    }

    Appearance Evaluate(const ParticleEmitterComponent& emitter, const ParticleSimulation::Particle& particle, const glm::dmat4& worldTransform,
                        const glm::dvec3& space, float dt)
    {
        const float t = glm::clamp(particle.Age / particle.Lifetime, 0.0f, 1.0f);
        Appearance appearance;
        const glm::vec3 previous = particle.Position - particle.Velocity * std::max(dt, 0.0f);
        if (emitter.LocalSpace)
        {
            const glm::mat4 world = Math::RelativeTo(worldTransform, space);
            appearance.Position = glm::vec3(world * glm::vec4(particle.Position, 1.0f));
            appearance.PreviousPosition = glm::vec3(world * glm::vec4(previous, 1.0f));
        }
        else
        {
            const glm::vec3 offset = glm::vec3(emitter.Simulation.Origin - space);
            appearance.Position = particle.Position + offset;
            appearance.PreviousPosition = previous + offset;
        }
        appearance.Size = std::max(SizeOverLife(emitter, t), 0.0f) * particle.SizeScale * WorldUnits::PerMeter();
        appearance.Color = ColorOverLife(emitter, t);
        appearance.Color = glm::vec4(glm::vec3(appearance.Color) * std::max(emitter.Intensity, 0.0f), glm::clamp(appearance.Color.a, 0.0f, 1.0f));

        const uint32_t frames = std::max(emitter.FlipbookColumns, 1u) * std::max(emitter.FlipbookRows, 1u);
        uint32_t frame = 0;
        appearance.FrameBlend = 0.0f;
        if (frames > 1)
        {
            // Spread over the life, blended: the last frame is reached exactly at its end.
            const float at = emitter.FlipbookFPS > 0.0f ? particle.Age * emitter.FlipbookFPS + particle.Variation * static_cast<float>(frames)
                                                        : t * static_cast<float>(emitter.FlipbookBlend ? frames - 1 : frames);
            frame = emitter.FlipbookFPS > 0.0f ? static_cast<uint32_t>(at) % frames : std::min(static_cast<uint32_t>(at), frames - 1);
            if (emitter.FlipbookBlend)
                appearance.FrameBlend = at - std::floor(at);
        }
        appearance.Frame = frame;

        appearance.Direction = 0;
        appearance.Stretch = 0.0f;
        if (emitter.AlignToVelocity)
        {
            const glm::vec3 flight = emitter.LocalSpace ? RotationOf(glm::mat4(worldTransform)) * particle.Velocity : particle.Velocity;
            if (const float speed = glm::length(flight); speed > 1e-4f)
            {
                glm::vec3 n = flight / (std::abs(flight.x) + std::abs(flight.y) + std::abs(flight.z));
                if (n.z < 0.0f)
                    n = glm::vec3((1.0f - std::abs(n.y)) * (n.x >= 0.0f ? 1.0f : -1.0f), (1.0f - std::abs(n.x)) * (n.y >= 0.0f ? 1.0f : -1.0f), 0.0f);
                appearance.Direction = glm::packUnorm2x16(glm::vec2(n) * 0.5f + 0.5f);
                appearance.Stretch = 1.0f + speed / WorldUnits::PerMeter() * std::max(emitter.VelocityStretch, 0.0f);
            }
        }
        return appearance;
    }
}

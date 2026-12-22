#include "ParticleSimulation2D.h"

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>

namespace Nox
{
    namespace
    {
        using Particle = Particles2DComponent::Particle;

        uint32_t Scramble(uint32_t value) // (neighbouring seeds give unrelated numbers; never 0, where the generator would stay)
        {
            value = (value ^ (value >> 16)) * 0x7FEB352Du;
            value = (value ^ (value >> 15)) * 0x846CA68Bu;
            value ^= value >> 16;
            return value != 0 ? value : 0x9E3779B9u;
        }

        float Random01(uint32_t& state)
        {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            return static_cast<float>(state >> 8) * (1.0f / 16777216.0f);
        }

        float RandomRange(uint32_t& state, const glm::vec2& range) { return glm::mix(range.x, range.y, Random01(state)); }

        // The exact way under gravity and drag (dv/dt = g - k v), so particles fly the same at 30 and at 240 frames per second.
        void Move(Particle& particle, const glm::vec2& gravity, float damping, float seconds)
        {
            if (damping > 1e-4f)
            {
                const float decay = std::exp(-damping * seconds);
                const float reach = (1.0f - decay) / damping;
                const glm::vec2 terminal = gravity / damping;
                particle.Position += glm::dvec2(particle.Velocity * reach + terminal * (seconds - reach));
                particle.Velocity = terminal + (particle.Velocity - terminal) * decay;
            }
            else
            {
                particle.Position += glm::dvec2(particle.Velocity * seconds + gravity * (0.5f * seconds * seconds));
                particle.Velocity += gravity * seconds;
            }
            particle.Angle += particle.AngularSpeed * seconds;
            particle.Age += seconds;
        }

        // `age`: born this long before the end of the update; `along`: how much of the emitter's way of this update was left then.
        void Spawn(Particles2DComponent& p, const Emitter2D& emitter, float age, float along)
        {
            // Every number is drawn for every particle, so a seed gives the same ones whatever the frame rate.
            Particle particle;
            const float lifetimeCut = Random01(p.Random) * std::clamp(p.LifetimeRandomness, 0.0f, 1.0f);
            const float a = Random01(p.Random), b = Random01(p.Random);
            const float direction = glm::radians(p.DirectionDegrees + (Random01(p.Random) * 2.0f - 1.0f) * p.SpreadDegrees);
            const float speed = RandomRange(p.Random, p.InitialSpeed);
            particle.Angle = glm::radians(RandomRange(p.Random, p.AngleDegrees));
            particle.AngularSpeed = glm::radians(RandomRange(p.Random, p.AngularSpeed));
            particle.Size = RandomRange(p.Random, p.StartSize);
            const int32_t pictures = std::max(p.HFrames, 1) * std::max(p.VFrames, 1);
            particle.Frame = std::min(static_cast<int32_t>(Random01(p.Random) * static_cast<float>(pictures)), pictures - 1);
            if (p.AnimateFrames)
                particle.Frame = 0;
            particle.Lifetime = std::max(p.Lifetime, 0.001f) * (1.0f - lifetimeCut);
            if (age >= particle.Lifetime)
                return;

            glm::vec2 place(0.0f);
            const float around = a * glm::two_pi<float>();
            switch (p.EmissionShape)
            {
            case Particles2DComponent::Shape::Point: break;
            case Particles2DComponent::Shape::Circle: place = glm::vec2(std::cos(around), std::sin(around)) * (p.EmissionExtents.x * std::sqrt(b)); break;
            case Particles2DComponent::Shape::Ring: place = glm::vec2(std::cos(around), std::sin(around)) * p.EmissionExtents.x; break;
            case Particles2DComponent::Shape::Box: place = (glm::vec2(a, b) * 2.0f - 1.0f) * p.EmissionExtents; break;
            }
            const glm::vec2 velocity = glm::vec2(std::cos(direction), std::sin(direction)) * speed;
            if (p.LocalSpace)
            {
                particle.Position = glm::dvec2(place);
                particle.Velocity = velocity;
            }
            else
            {
                particle.Position = glm::mix(emitter.Origin, p.LastOrigin, static_cast<double>(along)) + glm::dvec2(emitter.Basis * place);
                particle.Velocity = emitter.Basis * velocity;
                particle.Angle += std::atan2(emitter.Basis[0].y, emitter.Basis[0].x);
                particle.Size *= std::sqrt(std::abs(glm::determinant(emitter.Basis)));
            }
            Move(particle, p.Gravity, p.Damping, age);
            p.Particles.push_back(particle);
        }

        void Step(Particles2DComponent& p, const Emitter2D& emitter, float seconds)
        {
            size_t kept = 0;
            for (Particle& particle : p.Particles) // (their order is the drawing order: it stays)
            {
                Move(particle, p.Gravity, p.Damping, seconds);
                if (particle.Age < particle.Lifetime)
                    p.Particles[kept++] = particle;
            }
            p.Particles.resize(kept);

            if (p.Emitting && !p.WasEmitting) // switched on: a new cycle
            {
                p.EmitTime = 0.0f;
                p.Emitted = 0;
                p.Finished = false;
            }
            p.WasEmitting = p.Emitting;
            if (p.Emitting && !p.Finished)
            {
                const float cycle = std::max(p.Lifetime, 0.001f);
                const float spread = cycle * (1.0f - std::clamp(p.Explosiveness, 0.0f, 1.0f));
                const int32_t amount = std::clamp(p.Amount, 1, 100000);
                float time = p.EmitTime + seconds;
                if (!p.OneShot && time > cycle * 2.0f) // a hitch: what was born before the last cycle is dead anyway
                {
                    time = std::fmod(time, cycle) + cycle;
                    p.Emitted = 0;
                }
                while (true)
                {
                    while (p.Emitted < amount)
                    {
                        const float due = spread * static_cast<float>(p.Emitted) / static_cast<float>(amount);
                        if (due > time)
                            break;
                        const float age = time - due;
                        Spawn(p, emitter, age, seconds > 0.0f ? std::min(age / seconds, 1.0f) : 0.0f);
                        ++p.Emitted;
                    }
                    if (time < cycle)
                        break;
                    if (p.OneShot)
                    {
                        p.Finished = true;
                        break;
                    }
                    time -= cycle;
                    p.Emitted = 0;
                }
                p.EmitTime = time;
            }

            for (int32_t i = 0; i < p.Burst; ++i)
                Spawn(p, emitter, 0.0f, 0.0f);
            p.Burst = 0;
            p.LastOrigin = emitter.Origin;
        }
    }

    void AdvanceParticles2D(Particles2DComponent& particles, const Emitter2D& emitter, float deltaTime, uint32_t entropy)
    {
        const float speed = std::max(particles.SpeedScale, 0.0f);
        if (!particles.Started)
        {
            particles.Started = true;
            particles.Random = Scramble(particles.Seed != 0 ? particles.Seed : entropy);
            particles.Particles.clear();
            particles.EmitTime = 0.0f;
            particles.Emitted = 0;
            particles.Finished = false;
            particles.WasEmitting = false;
            particles.LastOrigin = emitter.Origin;
            // Already going when it comes into view: rain, a waterfall. (No more than what can still be seen of it.)
            const float before = std::min(particles.Preprocess, std::max(particles.Lifetime, 0.0f) * 2.0f + 1.0f);
            if (particles.Emitting && before > 0.0f)
            {
                const int32_t steps = std::max(static_cast<int32_t>(std::ceil(before * 30.0f)), 1);
                for (int32_t i = 0; i < steps; ++i)
                    Step(particles, emitter, before / static_cast<float>(steps));
            }
        }
        if (deltaTime > 0.0f && speed > 0.0f)
            Step(particles, emitter, deltaTime * speed);
        else if (particles.Burst > 0 || (particles.Emitting && !particles.WasEmitting))
            Step(particles, emitter, 0.0f); // (standing still: what was asked for shows)
    }
}

#pragma once
// The simulation of a Particles 2D component (Godot's CPUParticles2D): born over a cycle of Lifetime seconds, moved exactly whatever the
// frame's length. No scene here, so the tests run it on its own; Scene::UpdateSprites2D calls it, Renderer2D draws the particles.

#include "NoxCore/Scene/Components2D.h"

#include <cstdint>

namespace Nox
{
    // Where the emitter is: its world transform in the 2D plane.
    struct Emitter2D
    {
        glm::dvec2 Origin{ 0.0 };
        glm::mat2 Basis{ 1.0f }; // rotation and scale (x axis, y axis)
    };

    // `entropy`: what a component without a Seed starts its random numbers from (other for each emitter and run).
    // World-space particles are kept in the world with the emitter's rotation and scale in their velocity and size, Local Space ones in the
    // emitter's own space.
    void AdvanceParticles2D(Particles2DComponent& particles, const Emitter2D& emitter, float deltaTime, uint32_t entropy);
}

#pragma once

#include <glm/glm.hpp>
#include <cstdint>
#include "NoxCore/Scene/Entity.h"

namespace Nox {

    namespace PhysicsLayers {
        // Object Layers (16-bit)
        static constexpr uint16_t NON_MOVING = 0;
        static constexpr uint16_t MOVING     = 1;
        static constexpr uint16_t TRIGGER    = 2;
        static constexpr uint16_t CHARACTER  = 3;
        static constexpr uint16_t NUM_LAYERS = 4;

        // Masks
        static constexpr uint16_t MASK_ALL     = 0xFFFF;
        static constexpr uint16_t MASK_STATIC  = (1 << NON_MOVING);
        static constexpr uint16_t MASK_DYNAMIC = (1 << MOVING);
        static constexpr uint16_t MASK_ACTORS  = (1 << MOVING) | (1 << CHARACTER);
    }

    struct RayCastHit
    {
        bool Hit = false;
        Entity HitEntity{};
        glm::dvec3 Position{ 0.0 }; // world (double precision)
        glm::vec3 Normal{ 0.0f, 1.0f, 0.0f };
        float Distance = 0.0f;
        float Fraction = 0.0f; // [0, 1] along ray
        // A mesh collider's triangle: the submesh it belongs to (its material: what the hit surface is made of). -1: not a mesh
        // collider's triangle (a box, sphere ... -- the entity's material counts).
        int32_t Submesh = -1;
    };

    // A contact that began between two bodies, one of which reports them (an Impact Sound or a script on it): Unreal's hit event.
    struct PhysicsContact3D
    {
        Entity A{};                 // the bodies' entities (A: the first, or invalid for one without)
        Entity B{};
        glm::dvec3 Position{ 0.0 }; // world (double precision)
        glm::vec3 Normal{ 0.0f, 1.0f, 0.0f }; // out of A, into B
        float ApproachSpeed = 0.0f; // m/s: how fast they closed in along the normal (before the solver stopped them)
        bool Began = false;         // the pair's first contact: they did not touch before (OnCollisionEnter)
    };

    struct ShapeCastHit
    {
        bool Hit = false;
        Entity HitEntity{};
        glm::dvec3 ContactPosition{ 0.0 }; // world (double precision)
        glm::vec3 ContactNormal{ 0.0f, 1.0f, 0.0f };
        float Distance = 0.0f;
        float Fraction = 0.0f;
    };

} // namespace Nox

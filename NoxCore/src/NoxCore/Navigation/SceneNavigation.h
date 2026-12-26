#pragma once

#include "NoxCore/Navigation/NavTypes.h"
#include "NoxCore/Navigation/NavWorld.h"
#include "NoxCore/Scene/Components.h"

#include <filesystem>

namespace Nox
{
    class Scene;

    // Collects navigable 3D/2D scene geometry from ECS components (StaticMeshes, DynamicMeshes, Colliders,
    // VoxelWorld chunks, NavModifiers, NavLinks) and handles .nnav VFS/disk serialization.
    class SceneNavigation
    {
    public:
        static NavAgentProfile ProfileFromBounds(const NavBoundsComponent& bounds);

        static void CollectGeometry3D(
            Scene& scene,
            const NavBoundsComponent& bounds,
            const glm::dmat4& boundsWorldMatrix,
            NavInputGeometry3D& outGeo);

        static void CollectGeometry2D(
            Scene& scene,
            const NavBoundsComponent& bounds,
            const glm::dmat4& boundsWorldMatrix,
            NavInputGeometry2D& outGeo);

        // Saves a baked NavWorld to disk (.nnav, Zstd-compressed NOXNAV01).
        static bool SaveToFile(const NavWorld& world, const std::filesystem::path& filepath);

        // Loads a baked NavWorld via VFS (loose file in Editor, or mounted Content.npak in packaged client/server).
        static bool LoadFromFile(NavWorld& world, const std::filesystem::path& filepath);
    };
}

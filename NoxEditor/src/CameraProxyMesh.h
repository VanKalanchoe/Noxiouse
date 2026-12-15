#pragma once

#include "NoxCore/Asset/Asset.h"

namespace Nox
{
    // Builds (or returns) a multi-material, smooth-shaded PBR Studio Cinema Camera proxy mesh
    // (modern UE5 CineCamera-style top carry handle with NATO rail & cold-shoe mount, lathe-turned
    // telephoto lens with focus rings, convex coated glass, flared matte box with French flag,
    // side viewfinder, support rods, and beveled body).
    // Local space: lens looks down -Z, front hood begins at Z = +0.02 m so the camera's own
    // live PiP preview never clips its own proxy mesh.
    AssetHandle CreateStudioCameraProxyMesh();
}

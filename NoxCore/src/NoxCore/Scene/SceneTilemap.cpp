// The scene's tilemaps: drawing (called by Scene::Submit2D) and their static colliders.
#include "Scene.h"

#include "Components.h"
#include "Entity.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Renderer/Renderer2D.h"
#include "NoxCore/Tilemap/TilemapData.h"

namespace Nox
{
    void Scene::SubmitTilemaps()
    {
    }

    // Play / Simulate, main thread, before the 2D world steps: makes or renews the colliders of maps whose cells changed.
    void Scene::UpdateTilemapColliders()
    {
    }
}

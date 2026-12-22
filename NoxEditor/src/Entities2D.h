#pragma once
// Ready-made 2D entities: the Add Entity menu's "2D" (a sprite, a tilemap, a camera that follows ...) and what a texture, a Sprite
// Frames or a Tile Set asset becomes when it is dropped into a scene.

#include <functional>
#include <span>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Scene/Entity.h"
#include <NoxUI/Widgets/UIMenu.h>

namespace Nox
{
    class Scene;
}

namespace Nox::Entities2D
{
    enum class Kind : uint8_t { Sprite, AnimatedSprite, Tilemap, Camera, Light, Particles, Environment };

    struct Entry
    {
        Kind Type;
        const char* Label;
        const char* Tooltip;
    };
    std::span<const Entry> List();

    // The menu "2D" with an item per kind (a second Environment 2D is not offered: a scene has one).
    NoxUI::UIMenuItem Menu(const Scene& scene, std::function<void(Kind)> create);

    Entity Create(Scene& scene, Kind kind, const glm::dvec3& position = glm::dvec3(0.0));

    // The 2D project template's scene: a camera, a floor and a box that falls on it.
    void BuildTemplate(Scene& scene);

    // The Scene Hierarchy's icon of a 2D entity (null: not one of these).
    const char* Icon(Entity entity);

    // Whether the scene is a 2D one: it has 2D components, or its main camera is orthographic and looks along -Z.
    bool IsScene2D(const Scene& scene);

    // An asset that becomes a 2D entity: a texture (a sprite), a Sprite Frames asset (a playing sprite), a Tile Set (a tilemap).
    bool CanPlace(AssetType type);
    Entity CreateFromAsset(Scene& scene, AssetHandle asset, const glm::dvec3& position);
}

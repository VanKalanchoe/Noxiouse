#pragma once
// The Inspector's 2D parts: the cards of the 2D components (which ones, in which order), rows for fields the reflected rows do not
// cover (whole-number pairs, layer masks, an animation picked by name) and what goes under a component's fields (editing points,
// painting tiles, hints on what is missing). InspectorPanel.cpp calls these from its reflected cards.

#include <functional>
#include <string>
#include <vector>

#include "NoxCore/Reflection/TypeMeta.h"
#include "NoxCore/Scene/Entity.h"
#include "Panels/InspectorWidgets.h"

namespace Nox
{
    class Scene;
}

namespace Nox::Inspector2D
{
    // The 2D components the Inspector shows with a reflected card besides those it names itself (Rigidbody 2D, box and circle
    // collider, Sprite Renderer), in the order of the registry.
    std::vector<const TypeDesc*> Cards();

    // A field's own row: true when it was made. `target` gives the component (or nested struct) now, null when it is gone.
    bool AddField(InspectorCardBuilder& c, const FieldDesc& field, const TypeDesc* component, Entity entity, Scene* scene, std::function<void*()> target,
                  std::function<void()> onChange);

    // Under the fields of a component's card.
    void AddRows(InspectorCardBuilder& c, const TypeDesc& component, Entity entity, Scene* scene, const std::function<void(AssetHandle)>& openAsset);

    // Changes when the cards must be built again (points added, a tool turned on, another Sprite Frames asset loaded).
    uint64_t Signature(Entity entity);

    // A button showing a 32-bit mask in words ("All", "1, 3"); a click opens a grid of the 32 layers to turn on and off, with
    // All and None. `first` is the first layer's number.
    Ref<NoxUI::UIElement> MakeMaskField(std::function<uint32_t()> get, std::function<void(uint32_t)> set, int first);
    std::string FormatMask(uint32_t mask, int first);
}

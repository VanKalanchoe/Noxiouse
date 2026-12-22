#include "Inspector2D.h"

#include <algorithm>
#include <format>

#include "Editor2D.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Reflection/ComponentReflection.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/Sprite2D/SpriteFramesAsset.h"
#include "NoxCore/Tilemap/TilemapData.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Widgets/UIDropdown.h>
#include <NoxUI/Widgets/UIPopup.h>
#include <NoxUI/Widgets/UISearchPicker.h>
#include <NoxUI/Widgets/UIVectorEdit.h>

namespace Nox::Inspector2D
{
    namespace
    {
        // Buttons side by side in a row's value column.
        Ref<NoxUI::UIElement> ButtonRow(std::vector<Ref<NoxUI::UIElement>> buttons)
        {
            auto wrap = NoxUI::Wrap(6.0f, 6.0f);
            wrap->StyleClass = "FieldWrap";
            wrap->WidthMode = NoxUI::UISizeMode::Fill;
            for (Ref<NoxUI::UIElement>& button : buttons)
                wrap->AddChild(button);
            return wrap.Get();
        }

        Ref<NoxUI::UIElement> MakeButton(const std::string& text, const char* icon, const std::string& tooltip, std::function<void()> onClick, bool enabled = true)
        {
            auto button = NoxUI::Button(text, std::move(onClick)).Tooltip(tooltip);
            button->Icon = icon;
            button->WidthMode = NoxUI::UISizeMode::Auto;
            button->SetEnabled(enabled);
            return button.Get();
        }

        // On while `on` holds (a tool that is in use).
        Ref<NoxUI::UIElement> MakeToggle(const std::string& text, const char* icon, const std::string& tooltip, std::function<void()> onClick, std::function<bool()> on,
                                         bool enabled = true)
        {
            Ref<NoxUI::UIElement> button = MakeButton(text, icon, tooltip, std::move(onClick), enabled);
            NoxUI::AppendSync(*button, [raw = button.get(), on = std::move(on)]() { raw->StyleVariant = on() ? "on" : ""; });
            return button;
        }

        bool HasBody2D(Entity entity)
        {
            return entity.HasComponent<RigidBody2DComponent>() || entity.HasComponent<CharacterBody2DComponent>();
        }

        bool HasCollider2D(Entity entity)
        {
            return entity.HasComponent<BoxCollider2DComponent>() || entity.HasComponent<CircleCollider2DComponent>() ||
                   entity.HasComponent<CapsuleCollider2DComponent>() || entity.HasComponent<PolygonCollider2DComponent>();
        }

        Environment2DComponent* FindEnvironment(Scene& scene)
        {
            for (auto handle : scene.GetAllEntitiesWith<Environment2DComponent>())
                return &Entity(handle, &scene).GetComponent<Environment2DComponent>();
            return nullptr;
        }

        void AddPointRows(InspectorCardBuilder& c, Entity entity, Editor2D::PointsOf which)
        {
            const std::vector<glm::vec2>* points = Editor2D::GetPoints(entity, which);
            if (!points)
                return;
            const size_t needed = Editor2D::PointsClosed(entity, which) ? 3 : 2;
            if (points->empty())
                c.AddStatusNote(which == Editor2D::PointsOf::Occluder ? "No points of its own: the entity's 2D collider blocks the light." : "No points yet.");
            else if (points->size() < needed)
                c.AddStatusNote(std::format("At least {} points are needed.", needed), "warning");
            c.AddReadonly("Points", std::to_string(points->size()));

            auto mutate = c.OnMutate;
            c.AddRow("Shape", ButtonRow({
                MakeToggle("Edit Points", "lucide:pencil", "Drag a point to move it, click an edge to add one, Delete removes the selected one.",
                    [entity, which, mutate]()
                    {
                        Editor2D& tool = Editor2D::Get();
                        const bool on = tool.Mode == Editor2DMode::Points && tool.Points == which;
                        tool.SetMode(on ? Editor2DMode::None : Editor2DMode::Points);
                        tool.Points = which;
                        // (nothing to drag yet: an outline to start from)
                        if (std::vector<glm::vec2>* list = Editor2D::GetPoints(entity, which); !on && list && list->empty())
                        {
                            *list = Editor2D::DefaultPoints(entity, which);
                            if (mutate)
                                mutate(true);
                        }
                    },
                    [which]() { return Editor2D::Get().Mode == Editor2DMode::Points && Editor2D::Get().Points == which; }),
                MakeButton("Reset", "lucide:rotate-ccw", "The outline of the entity's sprite, or a one-metre square.", [entity, which, mutate]()
                {
                    if (std::vector<glm::vec2>* list = Editor2D::GetPoints(entity, which))
                    {
                        *list = Editor2D::DefaultPoints(entity, which);
                        Editor2D::Get().SelectedPoint = -1;
                        if (mutate)
                            mutate(true);
                    }
                }),
            }));
        }
    }

    std::vector<const TypeDesc*> Cards()
    {
        auto& registry = TypeRegistry::Get();
        const TypeDesc* own[] = { registry.Find<RigidBody2DComponent>(), registry.Find<BoxCollider2DComponent>(), registry.Find<CircleCollider2DComponent>() };
        std::vector<const TypeDesc*> cards;
        for (const char* category : { "2D", "Physics 2D" })
            for (const TypeDesc* desc : registry.ComponentsInCategory(category))
                if (!desc->HasFlag(TypeFlags::CustomInspector) && std::find(std::begin(own), std::end(own), desc) == std::end(own))
                    cards.push_back(desc);
        return cards;
    }

    std::string FormatMask(uint32_t mask, int first)
    {
        if (mask == 0xFFFFFFFFu)
            return "All";
        if (mask == 0)
            return "None";
        // Runs of three and more as "1-4": eight layers on still read at a glance ("-4 to -1" with negative numbers).
        std::string text;
        for (int bit = 0; bit < 32; ++bit)
        {
            if (!(mask & (1u << bit)))
                continue;
            int last = bit;
            while (last + 1 < 32 && (mask & (1u << (last + 1))))
                ++last;
            if (!text.empty())
                text += ", ";
            text += std::to_string(bit + first);
            if (last > bit)
                text += (last == bit + 1 ? ", " : first < 0 ? " to " : "-") + std::to_string(last + first);
            bit = last;
        }
        return text;
    }

    Ref<NoxUI::UIElement> MakeMaskField(std::function<uint32_t()> get, std::function<void(uint32_t)> set, int first)
    {
        auto field = NoxUI::Button(FormatMask(get(), first));
        field->AutoIcon = false;
        field->Chevron = true;
        field->AlignStart = true;
        field->WidthMode = NoxUI::UISizeMode::Fill;
        NoxUI::UIButton* raw = field.Get().get();
        NoxUI::AppendSync(*raw, [raw, get, first]()
        {
            if (const std::string text = FormatMask(get(), first); raw->GetText() != text)
                raw->SetText(text);
        });
        raw->OnClick = [raw, get, set, first]()
        {
            NoxUI::UIContext* context = NoxUI::UIContext::GetCurrent();
            if (!context)
                return;
            auto grid = NoxUI::Grid(8, 4.0f, 4.0f, {});
            for (int bit = 0; bit < 32; ++bit)
            {
                auto cell = NoxUI::Button(std::to_string(bit + first), [get, set, bit]() { set(get() ^ (1u << bit)); });
                cell->AutoIcon = false;
                cell->StyleClass = "ToolButton";
                cell->WidthMode = NoxUI::UISizeMode::Fixed;
                cell->FixedSize = { 38.0f, 30.0f };
                NoxUI::AppendSync(*cell, [button = cell.Get().get(), get, bit]() { button->StyleVariant = (get() & (1u << bit)) ? "on" : ""; });
                grid->AddChild(cell);
            }
            auto card = NoxUI::VStack(10.0f, { grid, ButtonRow({
                MakeButton("All", "lucide:check-check", "Every layer", [set]() { set(0xFFFFFFFFu); }),
                MakeButton("None", "lucide:x", "No layer", [set]() { set(0u); }),
            }) });
            card->StyleClass = "Popover";
            card->DrawBackground = true;
            card->PaddingFromStyle = true;
            card->WidthMode = NoxUI::UISizeMode::Auto;
            card->HeightMode = NoxUI::UISizeMode::Auto;
            NoxUI::UIPopup::Show(*context, raw->GetBounds(), card.Get(), true);
        };
        return field.Get();
    }

    bool AddField(InspectorCardBuilder& c, const FieldDesc& field, const TypeDesc* component, Entity entity, Scene* scene, std::function<void*()> target,
                  std::function<void()> onChange)
    {
        auto changed = [onChange = std::move(onChange), mutate = c.OnMutate]()
        {
            if (onChange)
                onChange();
            if (mutate)
                mutate(false);
        };
        const FieldDesc* desc = &field;
        const std::string& label = field.Label();

        if (field.Kind == FieldKind::IVec2)
        {
            const void* now = target();
            if (!now)
                return true;
            const float low = field.HasMin ? static_cast<float>(field.Min) : -1.0e9f, high = field.HasMax ? static_cast<float>(field.Max) : 1.0e9f;
            auto edit = NoxUI::MakeUI<NoxUI::UIVectorEdit>(2, glm::vec4(glm::vec2(field.ConstRef<glm::ivec2>(now)), 0.0f, 0.0f), std::max(field.Speed, 1.0f),
                [desc, target, changed, low, high](const glm::vec4& value)
                {
                    if (void* instance = target())
                    {
                        desc->Ref<glm::ivec2>(instance) = glm::ivec2(glm::clamp(glm::round(glm::vec2(value)), glm::vec2(low), glm::vec2(high)));
                        changed();
                    }
                });
            edit->SetFormat("{:.0f}");
            c.AddRow(label, edit, field.Tooltip);
            NoxUI::AppendSync(*edit, [raw = Raw(edit), desc, target]()
            {
                if (raw->IsEditing())
                    return;
                if (const void* instance = target())
                    raw->SetValue(glm::vec4(glm::vec2(desc->ConstRef<glm::ivec2>(instance)), 0.0f, 0.0f), false);
            });
            return true;
        }

        // Another entity of the scene, by name.
        if (field.Kind == FieldKind::EntityUUID && entity && scene)
        {
            const auto name = [desc, target, scene]() -> std::string
            {
                const void* instance = target();
                const UUID id = instance ? desc->ConstRef<UUID>(instance) : UUID(0);
                if (id == 0)
                    return "None";
                Entity other = scene->GetEntityByUUID(id);
                return other ? other.GetName() : "Missing entity"; // (deleted: the reference stays until another is picked)
            };
            auto pick = NoxUI::Button(name());
            pick->AutoIcon = false;
            pick->Chevron = true;
            pick->AlignStart = true;
            pick->WidthMode = NoxUI::UISizeMode::Fill;
            NoxUI::UIButton* raw = pick.Get().get();
            NoxUI::AppendSync(*raw, [raw, name]()
            {
                if (const std::string text = name(); raw->GetText() != text)
                    raw->SetText(text);
            });
            raw->OnClick = [raw, desc, target, changed, self = static_cast<uint64_t>(entity.GetUUID()), scene]()
            {
                NoxUI::UIContext* context = NoxUI::UIContext::GetCurrent();
                const void* instance = target();
                if (!context || !instance)
                    return;
                std::vector<NoxUI::UISearchPickerOption> options;
                for (auto handle : scene->GetAllEntitiesWith<IDComponent, TagComponent>())
                {
                    Entity other(handle, scene);
                    if (const uint64_t id = other.GetUUID(); id != self)
                        options.push_back({ other.GetName(), "", id });
                }
                std::sort(options.begin(), options.end(), [](const auto& a, const auto& b) { return a.Label < b.Label; });
                NoxUI::UISearchPickerSettings settings;
                settings.Placeholder = "Search entities";
                settings.NoneLabel = "None";
                settings.NoMatches = "No entity of that name";
                NoxUI::UISearchPicker::Show(*context, raw->GetBounds(), std::move(options), static_cast<uint64_t>(desc->ConstRef<UUID>(instance)),
                    [desc, target, changed](uint64_t id)
                    {
                        if (void* instance = target())
                        {
                            desc->Ref<UUID>(instance) = UUID(id);
                            changed();
                        }
                    }, std::move(settings));
            };
            c.AddRow(label, pick, field.Tooltip);
            return true;
        }

        // A layer mask: 32 layers by number, not one big number.
        const bool twoD = component && (component->Category == "2D" || component->Category == "Physics 2D");
        if (twoD && field.Kind == FieldKind::UInt32 && !field.Enum &&
            (field.Name == "Layer" || field.Name == "Mask" || field.Name == "CollisionLayer" || field.Name == "CollisionMask"))
        {
            const bool mask = field.Name == "Mask" || field.Name == "CollisionMask";
            const std::string tooltip = !field.Tooltip.empty() ? field.Tooltip
                                        : mask ? "The layers this collides with."
                                               : "The layers this is on: others collide with it when their mask has one of them.";
            c.AddRow(label, MakeMaskField([desc, target]() { const void* instance = target(); return instance ? desc->ConstRef<uint32_t>(instance) : 0u; },
                                          [desc, target, changed](uint32_t value)
                                          {
                                              if (void* instance = target())
                                              {
                                                  desc->Ref<uint32_t>(instance) = value;
                                                  changed();
                                              }
                                          }, 1), tooltip);
            return true;
        }

        // The animation shown, from the names in the Sprite Frames asset (a plain text field until it is loaded).
        if (component && component->Name == "AnimatedSpriteComponent" && field.Name == "Animation" && entity && entity.HasComponent<AnimatedSpriteComponent>())
        {
            const auto& sprite = entity.GetComponent<AnimatedSpriteComponent>();
            if (sprite.Frames == 0 || AssetManager::RequestAsset(sprite.Frames) != AssetState::Ready)
                return false;
            const auto* frames = AssetManager::FindLoadedAsset<SpriteFramesAsset>(sprite.Frames);
            if (!frames || frames->Data.Animations.empty())
                return false;
            std::vector<std::string> names;
            int selected = -1;
            for (const SpriteAnimation& animation : frames->Data.Animations)
            {
                if (animation.Name == sprite.Animation)
                    selected = static_cast<int>(names.size());
                names.push_back(animation.Name);
            }
            std::vector<std::string> shown = names;
            if (selected < 0)
            {
                // (a name the asset does not have stays until another is picked: a rename in the asset must not lose it silently)
                selected = static_cast<int>(names.size());
                names.push_back(sprite.Animation);
                shown.push_back(sprite.Animation.empty() ? "(none)" : sprite.Animation + " (missing)");
            }
            c.AddEnum(label, std::move(shown), selected, [desc, target, names, changed](int index)
            {
                if (void* instance = target(); instance && index >= 0 && index < static_cast<int>(names.size()))
                {
                    desc->Ref<std::string>(instance) = names[static_cast<size_t>(index)];
                    changed();
                }
            }, field.Tooltip);
            return true;
        }
        return false;
    }

    void AddRows(InspectorCardBuilder& c, const TypeDesc& component, Entity entity, Scene* scene, const std::function<void(AssetHandle)>& openAsset)
    {
        auto mutate = c.OnMutate;
        if (component.Name == "TilemapComponent" && entity.HasComponent<TilemapComponent>())
        {
            const auto& map = entity.GetComponent<TilemapComponent>();
            const AssetHandle tileSet = map.TileSet;
            if (map.Data && map.Data->HasUnreadText())
                c.AddStatusNote("The saved cells could not be read. They are kept in the scene file.", "error");
            if (tileSet == 0)
                c.AddStatusNote("Pick a Tile Set to paint with.", "warning");
            c.AddRow("Tiles", ButtonRow({
                MakeToggle("Paint", "lucide:paintbrush", "Paints this layer in the viewport and opens the Tile Palette.", []()
                {
                    Editor2D& tool = Editor2D::Get();
                    const bool on = tool.Mode == Editor2DMode::Tiles;
                    tool.SetMode(on ? Editor2DMode::None : Editor2DMode::Tiles);
                    if (!on && tool.ShowPalette)
                        tool.ShowPalette();
                }, []() { return Editor2D::Get().Mode == Editor2DMode::Tiles; }, tileSet != 0),
                MakeButton("Edit Tile Set", "lucide:grid-2x2", "Opens the tile set: pictures, collision, terrains, animation.",
                           [openAsset, tileSet]() { if (openAsset) openAsset(tileSet); }, tileSet != 0 && static_cast<bool>(openAsset)),
            }));
            auto count = NoxUI::Label("");
            NoxUI::AppendSync(*count, [raw = count.Get().get(), entity]() mutable
            {
                if (!entity || !entity.HasComponent<TilemapComponent>())
                    return;
                const auto& data = entity.GetComponent<TilemapComponent>().Data;
                raw->Text = data ? std::to_string(data->Count()) : std::string("0");
            });
            c.AddRow("Placed", count);
        }
        else if (component.Name == "AnimatedSpriteComponent" && entity.HasComponent<AnimatedSpriteComponent>())
        {
            const AssetHandle frames = entity.GetComponent<AnimatedSpriteComponent>().Frames;
            if (!entity.HasComponent<SpriteRendererComponent>())
            {
                c.AddStatusNote("It needs a Sprite Renderer to show its pictures.", "warning");
                c.AddRow("", ButtonRow({ MakeButton("Add Sprite Renderer", "lucide:plus", "", [entity, mutate]() mutable
                {
                    if (!entity.HasComponent<SpriteRendererComponent>())
                        entity.AddComponent<SpriteRendererComponent>().PixelsPerUnit = 1.0f;
                    mutate(true);
                }) }));
            }
            if (frames != 0 && openAsset)
                c.AddRow("", ButtonRow({ MakeButton("Edit Sprite Frames", "lucide:film", "Opens the animations: frames, speed, events.",
                                                    [openAsset, frames]() { openAsset(frames); }) }));
        }
        else if (component.Name == "Camera2DComponent" && !entity.HasComponent<CameraComponent>())
        {
            c.AddStatusNote("It moves the Camera of this entity, which has none.", "warning");
        }
        else if (component.Name == "Light2DComponent" && entity.HasComponent<Light2DComponent>())
        {
            c.AddRow("Lit Layers", MakeMaskField([entity]() mutable { return entity && entity.HasComponent<Light2DComponent>() ? entity.GetComponent<Light2DComponent>().LayerMask : 0u; },
                [entity, mutate](uint32_t value) mutable
                {
                    if (entity && entity.HasComponent<Light2DComponent>())
                    {
                        entity.GetComponent<Light2DComponent>().LayerMask = value;
                        mutate(false);
                    }
                }, -16), "The sorting layers this light shines on.");
            if (scene)
            {
                const Environment2DComponent* environment = FindEnvironment(*scene);
                if (!environment || !environment->Lighting)
                {
                    c.AddStatusNote(environment ? "2D Lighting is off in the scene's Environment 2D: lights do nothing." : "The scene has no Environment 2D: lights do nothing.", "warning");
                    c.AddRow("", ButtonRow({ MakeButton("Turn On 2D Lighting", "lucide:lightbulb", "Turns on 2D Lighting in the Environment 2D (made when there is none), with a darker ambient light.",
                        [scene, mutate]()
                        {
                            Environment2DComponent* settings = FindEnvironment(*scene);
                            if (!settings)
                                settings = &scene->CreateEntity("Environment 2D").AddComponent<Environment2DComponent>();
                            settings->Lighting = true;
                            if (settings->AmbientColor == glm::vec3(1.0f) && settings->AmbientEnergy == 1.0f)
                                settings->AmbientEnergy = 0.35f; // (full ambient would hide what the light does)
                            mutate(true);
                        }) }));
                }
            }
        }
        else if (component.Name == "LightOccluder2DComponent")
            AddPointRows(c, entity, Editor2D::PointsOf::Occluder);
        else if (component.Name == "LineRenderer2DComponent")
            AddPointRows(c, entity, Editor2D::PointsOf::Line);
        else if (component.Name == "PolygonCollider2DComponent")
            AddPointRows(c, entity, Editor2D::PointsOf::Polygon);
        else if (component.Name == "CharacterBody2DComponent" && !HasCollider2D(entity))
            c.AddStatusNote("It has no 2D collider: it collides with nothing.", "warning");
        else if (component.Name == "Joint2DComponent" && !HasBody2D(entity))
            c.AddStatusNote("A joint needs a Rigidbody 2D on this entity.", "warning");
    }

    uint64_t Signature(Entity entity)
    {
        if (!entity)
            return 0;
        uint64_t signature = 1469598103934665603ull;
        auto mix = [&](uint64_t value) { signature = (signature ^ value) * 1099511628211ull; };
        for (const auto which : { Editor2D::PointsOf::Polygon, Editor2D::PointsOf::Occluder, Editor2D::PointsOf::Line })
            if (const std::vector<glm::vec2>* points = Editor2D::GetPoints(entity, which))
                mix(points->size() + 1);
        mix(HasCollider2D(entity) ? 1 : 0);
        mix(HasBody2D(entity) ? 1 : 0);
        if (entity.HasComponent<TilemapComponent>())
        {
            const auto& map = entity.GetComponent<TilemapComponent>();
            mix(static_cast<uint64_t>(map.TileSet));
            mix(map.Data && map.Data->HasUnreadText() ? 1 : 0);
        }
        if (entity.HasComponent<AnimatedSpriteComponent>())
        {
            const auto& sprite = entity.GetComponent<AnimatedSpriteComponent>();
            mix(static_cast<uint64_t>(sprite.Frames));
            mix(entity.HasComponent<SpriteRendererComponent>() ? 1 : 0);
            if (sprite.Frames != 0)
                if (const auto* frames = AssetManager::FindLoadedAsset<SpriteFramesAsset>(sprite.Frames))
                    for (const SpriteAnimation& animation : frames->Data.Animations)
                        mix(std::hash<std::string>{}(animation.Name));
        }
        return signature;
    }
}

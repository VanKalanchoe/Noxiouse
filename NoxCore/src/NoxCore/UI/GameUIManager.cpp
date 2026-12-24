#include "GameUIManager.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <unordered_set>

#include <SDL3/SDL_keyboard.h>

#include <NoxUI/Core/UIMarkup.h>
#include <NoxUI/Core/UIReflection.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIProgressBar.h>
#include <NoxUI/Widgets/UISlider.h>
#include <NoxUI/Widgets/UITextInput.h>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/UIDocumentAsset.h"
#include "NoxCore/Core/Input.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Math/Math.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Renderer/Renderer2D.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Scene.h"

namespace Nox
{
    namespace
    {
        // Appends src draw list onto dst, offsetting clip indices so multiple screen-space HUD documents
        // composite cleanly in a single GPU pass.
        void AppendDrawList(NoxUI::UIDrawList& dst, const NoxUI::UIDrawList& src)
        {
            if (src.IsEmpty())
                return;
            dst.AppendFrom(src,
                           0u,
                           static_cast<uint32_t>(src.GetPrimitives().size()),
                           0u,
                           static_cast<uint32_t>(src.GetClipRects().size()),
                           0u);
        }
    }

    GameUIManager::GameUIManager() = default;

    GameUIManager::~GameUIManager()
    {
        Clear(nullptr);
    }

    GameUIManager::UIInstance& GameUIManager::GetOrCreateInstance(UUID entityId)
    {
        auto& ptr = m_Instances[static_cast<uint64_t>(entityId)];
        if (!ptr)
        {
            ptr = std::make_unique<UIInstance>();
            ptr->EntityId = entityId;
            ptr->Theme = NoxUI::UITheme::CreateDefault();
            ptr->Context.SetTheme(ptr->Theme);
        }
        return *ptr;
    }

    GameUIManager::UIInstance* GameUIManager::FindInstance(UUID entityId)
    {
        auto it = m_Instances.find(static_cast<uint64_t>(entityId));
        return it != m_Instances.end() ? it->second.get() : nullptr;
    }

    const GameUIManager::UIInstance* GameUIManager::FindInstance(UUID entityId) const
    {
        auto it = m_Instances.find(static_cast<uint64_t>(entityId));
        return it != m_Instances.end() ? it->second.get() : nullptr;
    }

    void GameUIManager::RebindHandlers(UIInstance& inst)
    {
        if (!inst.Document.Root)
            return;

        // Re-apply scalar overrides set from C#/C++ scripts
        for (const auto& [k, v] : inst.PendingScalars)
            inst.Document.SampleData.Set(k, v);
        for (const auto& [k, rows] : inst.PendingItems)
            inst.Document.SampleData.SetItems(k, rows);

        // Re-apply MVVM Command handlers
        for (const auto& [cmd, fn] : inst.CommandHandlers)
            inst.Document.SampleData.BindCommand(cmd, fn);

        // Re-apply direct OnClick handlers on named buttons
        for (const auto& [elName, fn] : inst.ClickHandlers)
        {
            if (auto* btn = NoxUI::UIMarkup::FindByName<NoxUI::UIButton>(*inst.Document.Root, elName))
                btn->OnClick = fn;
        }

        inst.Document.SampleData.ApplyToTree(inst.Document.Root.get());
        inst.BindingsDirty = false;
    }

    void GameUIManager::Install(UIInstance& inst, NoxUI::UIDocument document)
    {
        inst.Document = std::move(document);
        inst.Started = false;
        inst.Theme = NoxUI::UITheme::CreateDefault();
        if (!inst.Document.Css.empty())
            inst.Theme->LoadFromCssString(inst.Document.Css);
        inst.Context.SetTheme(inst.Theme);
        inst.Context.SetRoot(inst.Document.Root);
        RebindHandlers(inst);
        for (const auto& [target, value] : inst.PendingProperties)
            ApplyProperty(inst, target.first, target.second, value);
        for (const auto& [element, value] : inst.PendingProgress)
            ApplyProgress(inst, element, value);
    }

    void GameUIManager::InstallDocument(UUID entityId, NoxUI::UIDocument document)
    {
        Install(GetOrCreateInstance(entityId), std::move(document));
    }

    uint32_t GameUIManager::ApplyPendingBindings()
    {
        uint32_t written = 0;
        for (auto& [_, inst] : m_Instances)
        {
            if (!inst->BindingsDirty || !inst->Document.Root)
                continue;
            RebindHandlers(*inst);
            ++written;
        }
        return written;
    }

    void GameUIManager::ReportOnce(const std::string& message)
    {
        if (m_Reported.insert(message).second)
            NOX_CORE_ERROR("{}", message);
    }

    bool GameUIManager::ApplyProperty(UIInstance& inst, const std::string& elementName, const std::string& property, const std::string& value)
    {
        NoxUI::UIElement* element = NoxUI::UIMarkup::FindByName(*inst.Document.Root, elementName);
        if (!element)
        {
            ReportOnce("UI Document: no element is named '" + elementName + "' (SetProperty " + property + ")");
            return false;
        }
        if (!NoxUI::UIRegistry::Get().SetProperty(*element, property, value))
        {
            ReportOnce("UI Document: '" + elementName + "' has no attribute '" + property + "' that takes '" + value + "'");
            return false;
        }
        return true;
    }

    bool GameUIManager::SetElementProperty(UUID entityId, const std::string& elementName, const std::string& property, const std::string& value)
    {
        UIInstance& inst = GetOrCreateInstance(entityId);
        if (!inst.Document.Root)
        {
            inst.PendingProperties[{ elementName, property }] = value; // (applied, and checked, when the document is there)
            return true;
        }
        if (!ApplyProperty(inst, elementName, property, value))
            return false;
        inst.PendingProperties[{ elementName, property }] = value;
        return true;
    }

    void GameUIManager::SetItems(UUID entityId, const std::string& key, std::vector<NoxUI::UIDataContext::DataRow> rows)
    {
        UIInstance& inst = GetOrCreateInstance(entityId);
        inst.PendingItems[key] = std::move(rows);
        inst.BindingsDirty = true;
    }

    std::string GameUIManager::GetElementAt(UUID entityId, float x, float y) const
    {
        const UIInstance* inst = FindInstance(entityId);
        if (!inst || !inst->Document.Root || !inst->Visible)
            return {};
        const float scale = std::max(inst->Context.GetEffectiveUIScale(), 0.001f);
        const glm::vec2 point = PointIn(*inst, x, y) / scale;
        for (const NoxUI::UIElement* element = inst->Document.Root->HitTest({ point.x, point.y }); element; element = element->GetParent())
            if (!element->Name.empty())
                return element->Name;
        return {};
    }

    bool GameUIManager::GetElementRect(UUID entityId, const std::string& elementName, glm::vec4& outMinMax) const
    {
        const UIInstance* inst = FindInstance(entityId);
        if (!inst || !inst->Document.Root)
            return false;
        const NoxUI::UIElement* element = NoxUI::UIMarkup::FindByName(*inst->Document.Root, elementName);
        if (!element || element->GetBounds().Width() <= 0.0f)
            return false;
        const NoxUI::UIRect& bounds = element->GetBounds();
        outMinMax = glm::vec4(bounds.Min.x, bounds.Min.y, bounds.Max.x, bounds.Max.y) * inst->Context.GetEffectiveUIScale();
        if (inst->Effect.Curvature != 0.0f) // where it is seen: the box around its bent corners
        {
            const glm::vec2 view{ static_cast<float>(m_LastViewportW), static_cast<float>(m_LastViewportH) };
            const glm::vec2 a = inst->Effect.ScreenAt({ outMinMax.x, outMinMax.y }, view), b = inst->Effect.ScreenAt({ outMinMax.z, outMinMax.y }, view),
                            c = inst->Effect.ScreenAt({ outMinMax.x, outMinMax.w }, view), d = inst->Effect.ScreenAt({ outMinMax.z, outMinMax.w }, view);
            outMinMax = glm::vec4(glm::min(glm::min(a, b), glm::min(c, d)), glm::max(glm::max(a, b), glm::max(c, d)));
        }
        return true;
    }

    float GameUIManager::GetScale(UUID entityId) const
    {
        const UIInstance* inst = FindInstance(entityId);
        return inst ? inst->Context.GetEffectiveUIScale() : 1.0f;
    }

    void GameUIManager::SortActiveLists()
    {
        std::sort(m_ScreenOrder.begin(), m_ScreenOrder.end(),
            [](const UIInstance* a, const UIInstance* b)
            {
                if (a->SortOrder != b->SortOrder)
                    return a->SortOrder < b->SortOrder;
                return static_cast<uint64_t>(a->EntityId) < static_cast<uint64_t>(b->EntityId);
            });
    }

    void GameUIManager::SyncAndUpdate(Scene& scene,
                                      Renderer* renderer,
                                      Renderer2D* renderer2D,
                                      float dt,
                                      bool isRuntime,
                                      uint32_t viewportW,
                                      uint32_t viewportH)
    {
        m_EffectTime = std::fmod(m_EffectTime + dt, 1000.0f);
        m_LastViewportW = std::max(1u, viewportW);
        m_LastViewportH = std::max(1u, viewportH);
        m_ScreenOrder.clear();
        m_WorldList.clear();

        if (renderer)
            renderer->ClearGameUISubmissions();

        std::unordered_set<uint64_t> seenEntities;
        auto view = scene.m_Registry.view<IDComponent, WorldTransformComponent, UIDocumentComponent>(
            entt::exclude<InactiveInHierarchyComponent>);

        for (auto entity : view)
        {
            const auto& idComp = view.get<IDComponent>(entity);
            const auto& worldComp = view.get<WorldTransformComponent>(entity);
            const auto& uiComp = view.get<UIDocumentComponent>(entity);
            const uint64_t key = static_cast<uint64_t>(idComp.ID);
            seenEntities.insert(key);

            if (uiComp.Document == 0 || !uiComp.Visible)
            {
                if (UIInstance* hidden = FindInstance(idComp.ID))
                    hidden->Visible = false; // (nothing of it is under the mouse)
                continue;
            }

            // Screen-Space HUDs only render during Play / Runtime so they don't obstruct the Editor scene viewport.
            // World-Space 3D UI canvases render in BOTH Edit preview and Play / Runtime!
            if (uiComp.RenderSpace == UIRenderSpace::ScreenSpace && !isRuntime)
                continue;

            Ref<UIDocumentAsset> asset = AssetManager::GetAsset<UIDocumentAsset>(uiComp.Document);
            if (!asset)
                continue;

            UIInstance& inst = GetOrCreateInstance(idComp.ID);
            inst.RenderSpace = uiComp.RenderSpace;
            inst.SortOrder = uiComp.SortOrder;
            inst.Visible = uiComp.Visible;
            inst.Interactable = uiComp.Interactable;
            inst.WorldMatrix = worldComp.WorldMatrix;
            inst.WorldSizeMeters = { std::max(0.05f, uiComp.WorldSize.x), std::max(0.05f, uiComp.WorldSize.y) };
            inst.DoubleSided = uiComp.DoubleSided;
            inst.Effect = {};
            if (uiComp.RenderSpace == UIRenderSpace::ScreenSpace)
                inst.Effect = { uiComp.Curvature, uiComp.Glow, uiComp.ColorSplit, uiComp.Tear, uiComp.Scanlines, uiComp.Shade, m_EffectTime };

            // Instantiate or hot-reload when asset changes or was saved in NoxStudio
            if (inst.LoadedHandle != uiComp.Document || inst.LoadedVersion != asset->GetVersion() || !inst.Document.Root)
            {
                std::string err;
                NoxUI::UIDocument freshDoc;
                if (asset->Instantiate(freshDoc, &err) && freshDoc.Root)
                {
                    inst.LoadedHandle = uiComp.Document;
                    inst.LoadedVersion = asset->GetVersion();
                    Install(inst, std::move(freshDoc));
                }
                else
                {
                    NOX_CORE_WARN("GameUIManager: failed to instantiate UIDocument {}: {}", static_cast<uint64_t>(uiComp.Document), err);
                    continue;
                }
            }

            if (inst.BindingsDirty)
                RebindHandlers(inst);

            if (isRuntime && uiComp.PlayOnStart && !inst.Started)
            {
                inst.Started = true;
                if (!inst.Document.Storyboard.Tracks.empty())
                    inst.Document.PlayStoryboard(true);
            }

            if (isRuntime)
                inst.Document.UpdateStoryboard(dt);

            if (uiComp.RenderSpace == UIRenderSpace::ScreenSpace)
            {
                if (uiComp.AutoScale && uiComp.ReferenceResolution.x > 1.0f && uiComp.ReferenceResolution.y > 1.0f)
                {
                    inst.Context.SetReferenceResolution({ uiComp.ReferenceResolution.x, uiComp.ReferenceResolution.y });
                    inst.Context.SetWholeNumberScale(uiComp.WholeNumberScale);
                }
                else
                    inst.Context.SetReferenceResolution({ 0.0f, 0.0f });
                m_ScreenOrder.push_back(&inst);
            }
            else
            {
                inst.Context.SetReferenceResolution({ 0.0f, 0.0f });
                const uint32_t texW = static_cast<uint32_t>(std::clamp(uiComp.WorldPixelSize.x, 64, 4096));
                const uint32_t texH = static_cast<uint32_t>(std::clamp(uiComp.WorldPixelSize.y, 64, 4096));
                if (renderer && (!inst.OffscreenTarget || inst.TexW != texW || inst.TexH != texH))
                {
                    inst.OffscreenTarget = renderer->CreateWorldUITexture(texW, texH);
                    inst.TexW = texW;
                    inst.TexH = texH;
                    if (inst.ViewportSlot == 0)
                        inst.ViewportSlot = m_NextWorldSlot++;
                }

                if (inst.OffscreenTarget && renderer)
                {
                    inst.Context.UpdateAndRender(inst.DrawList, { static_cast<float>(inst.TexW), static_cast<float>(inst.TexH) }, isRuntime ? dt : 0.0f);
                    renderer->SubmitWorldUISurface(&inst.DrawList, inst.OffscreenTarget, inst.ViewportSlot);

                    if (renderer2D)
                    {
                        const float unit = WorldUnits::PerMeter();
                        const glm::dvec3 renderOrigin = renderer->GetRenderOrigin();
                        const glm::mat4 localWorld = Math::RelativeTo(worldComp.WorldMatrix, renderOrigin);
                        const glm::mat4 quadTransform = localWorld * glm::scale(glm::mat4(1.0f),
                            glm::vec3(inst.WorldSizeMeters.x * unit, inst.WorldSizeMeters.y * unit, 1.0f));
                        const float e = std::max(0.0f, uiComp.EmissiveIntensity);
                        renderer2D->DrawQuad(quadTransform, inst.OffscreenTarget, 1.0f,
                            glm::vec4(e, e, e, 1.0f), static_cast<int>(entity));
                    }
                }
                m_WorldList.push_back(&inst);
            }
        }

        // Prune instances for destroyed entities
        for (auto it = m_Instances.begin(); it != m_Instances.end();)
        {
            if (!seenEntities.contains(it->first))
            {
                if (renderer && it->second && it->second->ViewportSlot != 0)
                    renderer->ReleaseGameUIViewportSlot(it->second->ViewportSlot);
                it = m_Instances.erase(it);
            }
            else
            {
                ++it;
            }
        }

        SortActiveLists();

        // The Screen-Space documents in their order: one with a screen effect is a layer of its own, those between them share one.
        // (laid out without a renderer too: where an element is does not depend on one)
        {
            const glm::vec2 viewport{ static_cast<float>(m_LastViewportW), static_cast<float>(m_LastViewportH) };
            NoxUI::UIDrawList* shared = nullptr;
            for (UIInstance* inst : m_ScreenOrder)
            {
                inst->Context.UpdateAndRender(inst->DrawList, viewport, dt);
                if (!renderer)
                    continue;
                if (inst->Effect.Active())
                {
                    renderer->SubmitGameUILayer(&inst->DrawList, inst->Effect);
                    shared = nullptr;
                    continue;
                }
                if (!shared)
                    shared = renderer->AddGameUILayer(viewport);
                AppendDrawList(*shared, inst->DrawList);
            }
        }
    }

    glm::vec2 GameUIManager::PointIn(const UIInstance& inst, float x, float y) const
    {
        const glm::vec2 point{ x, y };
        return inst.Effect.Curvature == 0.0f ? point : inst.Effect.SourceAt(point, { static_cast<float>(m_LastViewportW), static_cast<float>(m_LastViewportH) });
    }

    void GameUIManager::Clear(Renderer* renderer)
    {
        if (renderer)
        {
            renderer->ClearGameUISubmissions();
            for (const auto& [_, inst] : m_Instances)
            {
                if (inst && inst->ViewportSlot != 0)
                    renderer->ReleaseGameUIViewportSlot(inst->ViewportSlot);
            }
        }
        m_Instances.clear();
        m_ScreenOrder.clear();
        m_WorldList.clear();
        m_LastPointerConsumed = false;
    }

    void GameUIManager::InvalidateAsset(AssetHandle handle)
    {
        if (handle == 0)
            return;
        for (auto& [_, inst] : m_Instances)
        {
            if (inst && inst->LoadedHandle == handle)
                inst->LoadedVersion = 0; // Triggers clean re-instantiation on next SyncAndUpdate
        }
    }

    bool GameUIManager::RaycastWorldQuad(const UIInstance& inst,
                                         const glm::dvec3& rayOrigin,
                                         const glm::vec3& rayDir,
                                         float& outDist,
                                         float& outPxX,
                                         float& outPxY) const
    {
        if (inst.TexW == 0 || inst.TexH == 0)
            return false;

        const double unit = static_cast<double>(WorldUnits::PerMeter());
        const glm::dmat4 invWorld = glm::inverse(inst.WorldMatrix);
        const glm::dvec3 localOrigin = glm::dvec3(invWorld * glm::dvec4(rayOrigin, 1.0));
        const glm::dvec3 localDir = glm::dvec3(invWorld * glm::dvec4(glm::dvec3(rayDir), 0.0));

        if (std::abs(localDir.z) < 1e-6)
            return false;
        if (!inst.DoubleSided && localDir.z > 0.0)
            return false;

        const double t = -localOrigin.z / localDir.z;
        if (t <= 0.0)
            return false;

        const glm::dvec3 hit = localOrigin + localDir * t;
        const double halfW = 0.5 * static_cast<double>(inst.WorldSizeMeters.x) * unit;
        const double halfH = 0.5 * static_cast<double>(inst.WorldSizeMeters.y) * unit;
        if (std::abs(hit.x) > halfW || std::abs(hit.y) > halfH)
            return false;

        const float u = static_cast<float>((hit.x + halfW) / (2.0 * halfW));
        const float v = static_cast<float>(1.0 - (hit.y + halfH) / (2.0 * halfH));
        outDist = static_cast<float>(t);
        outPxX = std::clamp(u, 0.0f, 1.0f) * static_cast<float>(inst.TexW);
        outPxY = std::clamp(v, 0.0f, 1.0f) * static_cast<float>(inst.TexH);
        return true;
    }

    bool GameUIManager::IgnoresRealPointer() const
    {
        return !m_DispatchingInjected && Input::HasInjectedCursor();
    }

    void GameUIManager::DispatchInjectedInput(Scene& scene, uint32_t viewportW, uint32_t viewportH)
    {
        const std::string text = Input::TakeInjectedText();
        const InputDeviceState& devices = Input::GetInjectedDevices();
        const float scroll = Input::GetInjectedScroll();
        if (m_ScreenOrder.empty() && m_WorldList.empty())
            return;

        const glm::vec2 cursor = Input::GetGameCursor();
        const float x = cursor.x * static_cast<float>(viewportW), y = cursor.y * static_cast<float>(viewportH);
        // (a ray only when a document stands in the world: it may be what is pointed at)
        glm::dvec3 origin{};
        glm::vec3 direction{};
        const bool hasRay = !m_WorldList.empty() && scene.ScreenPointToRay(cursor, origin, direction);
        const glm::dvec3* rayOrigin = hasRay ? &origin : nullptr;
        const glm::vec3* rayDirection = hasRay ? &direction : nullptr;

        m_DispatchingInjected = true;
        // Every frame, not only when it moved: a menu that opens under a cursor at rest is hovered too.
        if (Input::HasInjectedCursor())
            DispatchPointerMove(x, y, rayOrigin, rayDirection);
        for (int button = 1; button <= 5; ++button)
        {
            const Key key = Input::MouseButtonKey(button);
            if (devices.WasPressed(key))
                DispatchPointerDown(x, y, button, rayOrigin, rayDirection);
            if (devices.WasReleased(key))
                DispatchPointerUp(x, y, button, rayOrigin, rayDirection);
        }
        if (scroll != 0.0f)
            DispatchScroll(x, y, 0.0f, scroll, rayOrigin, rayDirection);
        if (WantsCaptureKeyboard())
        {
            uint16_t mods = SDL_KMOD_NONE;
            for (const auto& [key, mod] : { std::pair{ Key::LeftShift, SDL_KMOD_LSHIFT }, std::pair{ Key::RightShift, SDL_KMOD_RSHIFT },
                                            std::pair{ Key::LeftControl, SDL_KMOD_LCTRL }, std::pair{ Key::RightControl, SDL_KMOD_RCTRL },
                                            std::pair{ Key::LeftAlt, SDL_KMOD_LALT }, std::pair{ Key::RightAlt, SDL_KMOD_RALT } })
                if (devices.IsDown(key))
                    mods = static_cast<uint16_t>(mods | mod);
            for (Key key : AllKeys())
            {
                if (GetKeyDevice(key) != KeyDevice::Keyboard || (!devices.WasPressed(key) && !devices.WasReleased(key)))
                    continue;
                // (a key's number is its scancode; the documents know keys by what the keyboard layout has there, as the events do)
                const auto uiKey = static_cast<NoxUI::UIKey>(SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(key), SDL_KMOD_NONE, true));
                if (devices.WasPressed(key))
                    DispatchKeyDown(uiKey, mods);
                if (devices.WasReleased(key))
                    DispatchKeyUp(uiKey, mods);
            }
            if (!text.empty())
                DispatchTextInput(text);
        }
        m_DispatchingInjected = false;
    }

    bool GameUIManager::DispatchPointerMove(float x, float y, const glm::dvec3* rayOrigin, const glm::vec3* rayDir)
    {
        if (IgnoresRealPointer())
            return false;
        bool consumed = false;
        for (auto it = m_ScreenOrder.rbegin(); it != m_ScreenOrder.rend(); ++it)
        {
            UIInstance* inst = *it;
            if (!inst->Interactable)
                continue;
            if (inst->Context.OnPointerMove(PointIn(*inst, x, y)) && !consumed)
                consumed = true;
        }

        if (!consumed && rayOrigin && rayDir && !m_WorldList.empty())
        {
            UIInstance* bestInst = nullptr;
            float bestDist = 1e30f;
            float bestPxX = 0.0f, bestPxY = 0.0f;
            for (UIInstance* inst : m_WorldList)
            {
                if (!inst->Interactable)
                    continue;
                float dist = 0.0f, px = 0.0f, py = 0.0f;
                if (RaycastWorldQuad(*inst, *rayOrigin, *rayDir, dist, px, py) && dist < bestDist)
                {
                    bestDist = dist;
                    bestInst = inst;
                    bestPxX = px;
                    bestPxY = py;
                }
            }
            if (bestInst)
                consumed = bestInst->Context.OnPointerMove({ bestPxX, bestPxY });
        }

        m_LastPointerConsumed = consumed;
        return consumed;
    }

    bool GameUIManager::DispatchPointerDown(float x, float y, int button, const glm::dvec3* rayOrigin, const glm::vec3* rayDir)
    {
        if (IgnoresRealPointer())
            return false;
        for (auto it = m_ScreenOrder.rbegin(); it != m_ScreenOrder.rend(); ++it)
        {
            UIInstance* inst = *it;
            if (!inst->Interactable)
                continue;
            if (inst->Context.OnPointerDown(PointIn(*inst, x, y), button))
            {
                m_LastPointerConsumed = true;
                return true;
            }
        }

        if (rayOrigin && rayDir && !m_WorldList.empty())
        {
            UIInstance* bestInst = nullptr;
            float bestDist = 1e30f;
            float bestPxX = 0.0f, bestPxY = 0.0f;
            for (UIInstance* inst : m_WorldList)
            {
                if (!inst->Interactable)
                    continue;
                float dist = 0.0f, px = 0.0f, py = 0.0f;
                if (RaycastWorldQuad(*inst, *rayOrigin, *rayDir, dist, px, py) && dist < bestDist)
                {
                    bestDist = dist;
                    bestInst = inst;
                    bestPxX = px;
                    bestPxY = py;
                }
            }
            if (bestInst)
            {
                m_LastPointerConsumed = bestInst->Context.OnPointerDown({ bestPxX, bestPxY }, button);
                return m_LastPointerConsumed;
            }
        }

        m_LastPointerConsumed = false;
        return false;
    }

    bool GameUIManager::DispatchPointerUp(float x, float y, int button, const glm::dvec3* rayOrigin, const glm::vec3* rayDir)
    {
        if (IgnoresRealPointer())
            return false;
        bool consumed = false;
        for (auto it = m_ScreenOrder.rbegin(); it != m_ScreenOrder.rend(); ++it)
        {
            UIInstance* inst = *it;
            if (!inst->Interactable)
                continue;
            if (inst->Context.OnPointerUp(PointIn(*inst, x, y), button) && !consumed)
                consumed = true;
        }
        if (rayOrigin && rayDir)
        {
            for (UIInstance* inst : m_WorldList)
            {
                if (!inst->Interactable)
                    continue;
                float dist = 0.0f, px = 0.0f, py = 0.0f;
                if (RaycastWorldQuad(*inst, *rayOrigin, *rayDir, dist, px, py))
                {
                    if (inst->Context.OnPointerUp({ px, py }, button))
                        consumed = true;
                }
            }
        }
        return consumed;
    }

    bool GameUIManager::DispatchScroll(float x, float y, float deltaX, float deltaY, const glm::dvec3* rayOrigin, const glm::vec3* rayDir)
    {
        if (IgnoresRealPointer())
            return false;
        for (auto it = m_ScreenOrder.rbegin(); it != m_ScreenOrder.rend(); ++it)
        {
            UIInstance* inst = *it;
            if (!inst->Interactable)
                continue;
            inst->Context.OnPointerMove(PointIn(*inst, x, y));
            if (inst->Context.OnScroll({ deltaX, deltaY }))
                return true;
        }
        if (rayOrigin && rayDir)
        {
            for (UIInstance* inst : m_WorldList)
            {
                if (!inst->Interactable)
                    continue;
                float dist = 0.0f, px = 0.0f, py = 0.0f;
                if (RaycastWorldQuad(*inst, *rayOrigin, *rayDir, dist, px, py))
                {
                    inst->Context.OnPointerMove({ px, py });
                    if (inst->Context.OnScroll({ deltaX, deltaY }))
                        return true;
                }
            }
        }
        return false;
    }

    bool GameUIManager::DispatchKeyDown(NoxUI::UIKey key, uint16_t mods, bool repeat)
    {
        for (auto it = m_ScreenOrder.rbegin(); it != m_ScreenOrder.rend(); ++it)
        {
            if ((*it)->Interactable && (*it)->Context.GetFocused() != nullptr)
                return (*it)->Context.OnKeyDown(key, mods, repeat);
        }
        for (UIInstance* inst : m_WorldList)
        {
            if (inst->Interactable && inst->Context.GetFocused() != nullptr)
                return inst->Context.OnKeyDown(key, mods, repeat);
        }
        return false;
    }

    bool GameUIManager::DispatchKeyUp(NoxUI::UIKey key, uint16_t mods)
    {
        for (auto it = m_ScreenOrder.rbegin(); it != m_ScreenOrder.rend(); ++it)
        {
            if ((*it)->Interactable && (*it)->Context.GetFocused() != nullptr)
            {
                (*it)->Context.OnKeyUp(key, mods);
                return true;
            }
        }
        for (UIInstance* inst : m_WorldList)
        {
            if (inst->Interactable && inst->Context.GetFocused() != nullptr)
            {
                inst->Context.OnKeyUp(key, mods);
                return true;
            }
        }
        return false;
    }

    bool GameUIManager::DispatchTextInput(const std::string& utf8)
    {
        for (auto it = m_ScreenOrder.rbegin(); it != m_ScreenOrder.rend(); ++it)
        {
            if ((*it)->Interactable && (*it)->Context.GetFocused() != nullptr)
                return (*it)->Context.OnTextInput(utf8);
        }
        for (UIInstance* inst : m_WorldList)
        {
            if (inst->Interactable && inst->Context.GetFocused() != nullptr)
                return inst->Context.OnTextInput(utf8);
        }
        return false;
    }

    bool GameUIManager::WantsCaptureKeyboard() const
    {
        for (const UIInstance* inst : m_ScreenOrder)
            if (inst->Interactable && inst->Context.GetFocused() != nullptr)
                return true;
        for (const UIInstance* inst : m_WorldList)
            if (inst->Interactable && inst->Context.GetFocused() != nullptr)
                return true;
        return false;
    }

    void GameUIManager::SetBinding(UUID entityId, const std::string& key, const std::string& value)
    {
        UIInstance& inst = GetOrCreateInstance(entityId);
        if (const auto it = inst.PendingScalars.find(key); it != inst.PendingScalars.end() && it->second == value)
            return; // (a HUD that sets the same value every frame costs nothing)
        inst.PendingScalars[key] = value;
        inst.BindingsDirty = true; // written once, at the frame's SyncAndUpdate
    }

    std::string GameUIManager::GetBinding(UUID entityId, const std::string& key) const
    {
        const UIInstance* inst = FindInstance(entityId);
        if (!inst)
            return {};
        if (auto it = inst->PendingScalars.find(key); it != inst->PendingScalars.end())
            return it->second;
        return inst->Document.SampleData.Get(key);
    }

    void GameUIManager::BindCommand(UUID entityId, const std::string& commandName, std::function<void(const std::string&)> handler)
    {
        UIInstance& inst = GetOrCreateInstance(entityId);
        inst.CommandHandlers[commandName] = std::move(handler);
        inst.BindingsDirty = true;
    }

    void GameUIManager::OnClick(UUID entityId, const std::string& elementName, std::function<void()> handler)
    {
        UIInstance& inst = GetOrCreateInstance(entityId);
        inst.ClickHandlers[elementName] = handler;
        if (inst.Document.Root)
        {
            if (auto* btn = NoxUI::UIMarkup::FindByName<NoxUI::UIButton>(*inst.Document.Root, elementName))
                btn->OnClick = std::move(handler);
        }
        else
        {
            inst.BindingsDirty = true;
        }
    }

    // What a script sets on an element is kept like SetElementProperty's values: a script may run before the document is loaded, and a
    // document saved again while the game runs is a new tree. (Without it a game's title screen was missing when the page came late.)
    bool GameUIManager::SetElementText(UUID entityId, const std::string& elementName, const std::string& text)
    {
        UIInstance& inst = GetOrCreateInstance(entityId);
        inst.PendingProperties[{ elementName, "Text" }] = text;
        if (!inst.Document.Root)
            return true; // (applied when the document is there)
        NoxUI::UIElement* el = NoxUI::UIMarkup::FindByName(*inst.Document.Root, elementName);
        if (!el)
        {
            inst.PendingProperties.erase({ elementName, "Text" });
            return false;
        }
        if (auto* lbl = dynamic_cast<NoxUI::UILabel*>(el)) { lbl->Text = text; return true; }
        if (auto* btn = dynamic_cast<NoxUI::UIButton*>(el)) { btn->SetText(text); return true; }
        if (auto* inp = dynamic_cast<NoxUI::UITextInput*>(el)) { inp->Text = text; return true; }
        return false;
    }

    bool GameUIManager::SetElementVisible(UUID entityId, const std::string& elementName, bool visible)
    {
        UIInstance& inst = GetOrCreateInstance(entityId);
        inst.PendingProperties[{ elementName, "Visible" }] = visible ? "true" : "false";
        if (visible)
            inst.PendingProperties[{ elementName, "Visibility" }] = "Visible"; // (shown is shown, also when the document begins with it Hidden)
        if (!inst.Document.Root)
            return true; // (applied when the document is there)
        NoxUI::UIElement* el = NoxUI::UIMarkup::FindByName(*inst.Document.Root, elementName);
        if (!el)
        {
            inst.PendingProperties.erase({ elementName, "Visible" });
            inst.PendingProperties.erase({ elementName, "Visibility" });
            return false;
        }
        el->Visible = visible;
        if (visible)
            el->Visibility = NoxUI::UIVisibility::Visible;
        return true;
    }

    bool GameUIManager::SetElementOpacity(UUID entityId, const std::string& elementName, float opacity)
    {
        opacity = std::clamp(opacity, 0.0f, 1.0f);
        UIInstance& inst = GetOrCreateInstance(entityId);
        inst.PendingProperties[{ elementName, "Opacity" }] = std::format("{}", opacity);
        if (!inst.Document.Root)
            return true; // (applied when the document is there)
        NoxUI::UIElement* el = NoxUI::UIMarkup::FindByName(*inst.Document.Root, elementName);
        if (!el)
        {
            inst.PendingProperties.erase({ elementName, "Opacity" });
            return false;
        }
        el->Opacity = opacity;
        return true;
    }

    bool GameUIManager::SetElementProgress(UUID entityId, const std::string& elementName, float value)
    {
        UIInstance& inst = GetOrCreateInstance(entityId);
        inst.PendingProgress[elementName] = value;
        if (!inst.Document.Root)
            return true; // (applied when the document is there)
        if (ApplyProgress(inst, elementName, value))
            return true;
        inst.PendingProgress.erase(elementName);
        return false;
    }

    bool GameUIManager::ApplyProgress(UIInstance& inst, const std::string& elementName, float value)
    {
        NoxUI::UIElement* el = NoxUI::UIMarkup::FindByName(*inst.Document.Root, elementName);
        if (!el)
            return false;
        if (auto* bar = dynamic_cast<NoxUI::UIProgressBar*>(el)) { bar->SetFraction(value); return true; }
        if (auto* sld = dynamic_cast<NoxUI::UISlider*>(el)) { sld->Value = value; return true; }
        return false;
    }

    bool GameUIManager::PlayStoryboard(UUID entityId, const std::string& storyboardName, bool restart)
    {
        UIInstance* inst = FindInstance(entityId);
        if (!inst || !inst->Document.Root)
            return false;
        if (storyboardName.empty())
        {
            inst->Document.PlayStoryboard(restart);
            return true;
        }
        if (!inst->Document.FindStoryboard(storyboardName))
            return false;
        inst->Document.PlayStoryboardByName(storyboardName, restart);
        return true;
    }

    bool GameUIManager::StopStoryboard(UUID entityId, const std::string& storyboardName)
    {
        UIInstance* inst = FindInstance(entityId);
        if (!inst || !inst->Document.Root)
            return false;
        if (storyboardName.empty())
        {
            inst->Document.Storyboard.Stop();
            return true;
        }
        if (!inst->Document.FindStoryboard(storyboardName))
            return false;
        inst->Document.StopStoryboardByName(storyboardName);
        return true;
    }

    bool GameUIManager::LoadDocument(Scene& scene, UUID entityId, const std::filesystem::path& assetPath)
    {
        const AssetHandle handle = AssetManager::ResolvePath(assetPath, AssetType::UIDocument);
        if (handle == 0)
            return false;
        Entity entity = scene.GetEntityByUUID(entityId);
        if (!entity)
            return false;
        auto& comp = entity.HasComponent<UIDocumentComponent>()
            ? entity.GetComponent<UIDocumentComponent>()
            : entity.AddComponent<UIDocumentComponent>();
        comp.Document = handle;
        if (UIInstance* inst = FindInstance(entityId))
            inst->LoadedHandle = 0; // Forces immediate re-instantiation
        return true;
    }

    void GameUIManager::UnloadDocument(UUID entityId)
    {
        if (UIInstance* inst = FindInstance(entityId))
        {
            inst->Document = {};
            inst->Context.SetRoot(nullptr);
            inst->LoadedHandle = 0;
            inst->LoadedVersion = 0;
            inst->Started = false;
        }
    }

    UUID GameUIManager::FindPrimaryScreenEntity(Scene& scene) const
    {
        if (!m_ScreenOrder.empty())
            return m_ScreenOrder.back()->EntityId;
        auto view = scene.m_Registry.view<IDComponent, UIDocumentComponent>(entt::exclude<InactiveInHierarchyComponent>);
        for (auto entity : view)
        {
            if (view.get<UIDocumentComponent>(entity).RenderSpace == UIRenderSpace::ScreenSpace)
                return view.get<IDComponent>(entity).ID;
        }
        return 0;
    }
}

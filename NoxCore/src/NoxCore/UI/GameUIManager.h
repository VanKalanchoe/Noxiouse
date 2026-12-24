#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <glm/glm.hpp>

#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Core/UIDocument.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Rendering/UIDrawList.h>

#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Core/UUID.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/UI/UIScreenEffect.h"

namespace Nox
{
    class Scene;
    class Renderer;
    class Renderer2D;
    class Texture2D;

    // Runtime manager for all in-game NoxUI documents (both Screen-Space HUD/Menus and World-Space 3D diegetic UI).
    // Completely isolated from NoxEditor's UILayer so game UI never interferes with Editor chrome and runs identically
    // in Editor Play-in-Viewport and standalone NoxRuntime.
    class GameUIManager
    {
    public:
        GameUIManager();
        ~GameUIManager();

        GameUIManager(const GameUIManager&) = delete;
        GameUIManager& operator=(const GameUIManager&) = delete;

        // Synchronizes live document instances with entities carrying UIDocumentComponent, ticks animations & bindings,
        // composites Screen-Space documents into renderer->GetGameUIDrawList(), renders World-Space canvases to
        // offscreen GPU textures, and submits their 3D quads to renderer2D.
        void SyncAndUpdate(Scene& scene,
                           Renderer* renderer,
                           Renderer2D* renderer2D,
                           float dt,
                           bool isRuntime,
                           uint32_t viewportW,
                           uint32_t viewportH);

        // Releases all live instances and offscreen GPU targets (called on OnRuntimeStop / Scene destruction).
        void Clear(Renderer* renderer = nullptr);

        // Forces hot-reload of any live instance referencing this UIDocument asset handle.
        void InvalidateAsset(AssetHandle handle);

        // ---------------------------------------------------------------------
        // Input dispatch (Screen-Space sorted top-down + World-Space 3D raycast)
        // ---------------------------------------------------------------------
        // Coordinates (x, y) are in viewport pixel space (0..viewportW, 0..viewportH).
        // Optional camera ray (rayOrigin, rayDir in world space) enables 3D diegetic UI pointer interaction.
        bool DispatchPointerMove(float x, float y, const glm::dvec3* rayOrigin = nullptr, const glm::vec3* rayDir = nullptr);
        bool DispatchPointerDown(float x, float y, int button, const glm::dvec3* rayOrigin = nullptr, const glm::vec3* rayDir = nullptr);
        bool DispatchPointerUp(float x, float y, int button, const glm::dvec3* rayOrigin = nullptr, const glm::vec3* rayDir = nullptr);
        bool DispatchScroll(float x, float y, float deltaX, float deltaY, const glm::dvec3* rayOrigin = nullptr, const glm::vec3* rayDir = nullptr);
        bool DispatchKeyDown(NoxUI::UIKey key, uint16_t mods, bool repeat = false);
        bool DispatchKeyUp(NoxUI::UIKey key, uint16_t mods);
        bool DispatchTextInput(const std::string& utf8);

        // The injected input (Input::SetInjectedCursor, SetInjectedKey, ...: an automation tool's) to the documents, as the window's
        // events would bring it: the pointer moves, presses, releases and scrolls at the game's cursor, keys and text go to the focused
        // element. The scene calls it at the start of its update. While there is an injected cursor the real pointer events are left out.
        void DispatchInjectedInput(Scene& scene, uint32_t viewportW, uint32_t viewportH);

        // Returns true if any active screen-space or world-space game UI currently wants pointer focus.
        bool WantsCaptureMouse() const { return m_LastPointerConsumed; }
        bool WantsCaptureKeyboard() const;

        // ---------------------------------------------------------------------
        // Scripting & MVVM Data Binding API (C++ and C# DotNetBackend)
        // ---------------------------------------------------------------------
        void SetBinding(UUID entityId, const std::string& key, const std::string& value);
        std::string GetBinding(UUID entityId, const std::string& key) const;
        void BindCommand(UUID entityId, const std::string& commandName, std::function<void(const std::string&)> handler);
        void OnClick(UUID entityId, const std::string& elementName, std::function<void()> handler);

        // Any reflected attribute of a named element (the .nui file's names). Kept and applied when the document is not loaded yet or is
        // loaded again. An unknown element or attribute, or a value that does not parse: false, and an error once.
        bool SetElementProperty(UUID entityId, const std::string& elementName, const std::string& property, const std::string& value);
        void SetItems(UUID entityId, const std::string& key, std::vector<NoxUI::UIDataContext::DataRow> rows);
        // The nearest named element at a viewport position ("" for none), where a named element is (min, max in viewport pixels), and
        // the document's scale (viewport pixels per unit).
        std::string GetElementAt(UUID entityId, float x, float y) const;
        bool GetElementRect(UUID entityId, const std::string& elementName, glm::vec4& outMinMax) const;
        float GetScale(UUID entityId) const;

        // Gives an entity's instance a document (SyncAndUpdate does it from the component's asset).
        void InstallDocument(UUID entityId, NoxUI::UIDocument document);
        // Values set since the last call reach the elements: once a frame, however many were set. Counts the documents written.
        uint32_t ApplyPendingBindings();

        bool SetElementText(UUID entityId, const std::string& elementName, const std::string& text);
        bool SetElementVisible(UUID entityId, const std::string& elementName, bool visible);
        bool SetElementOpacity(UUID entityId, const std::string& elementName, float opacity);
        bool SetElementProgress(UUID entityId, const std::string& elementName, float value);
        bool PlayStoryboard(UUID entityId, const std::string& storyboardName, bool restart = true);
        bool StopStoryboard(UUID entityId, const std::string& storyboardName);

        bool LoadDocument(Scene& scene, UUID entityId, const std::filesystem::path& assetPath);
        void UnloadDocument(UUID entityId);

        // Finds the first entity with an active Screen-Space UIDocumentComponent (for static C# UI.* helpers).
        UUID FindPrimaryScreenEntity(Scene& scene) const;

        struct UIInstance
        {
            UUID EntityId = 0;
            AssetHandle LoadedHandle = 0;
            uint64_t LoadedVersion = 0;
            UIRenderSpace RenderSpace = UIRenderSpace::ScreenSpace;
            int32_t SortOrder = 0;
            bool Visible = true;
            bool Interactable = true;
            bool Started = false;
            bool BindingsDirty = true;
            UIScreenEffect Effect; // the component's, this frame

            NoxUI::UIContext Context;
            Ref<NoxUI::UITheme> Theme;
            NoxUI::UIDocument Document;
            NoxUI::UIDrawList DrawList;

            // World-Space 3D state
            Ref<Texture2D> OffscreenTarget;
            uint32_t TexW = 0;
            uint32_t TexH = 0;
            uint32_t ViewportSlot = 0;
            glm::dmat4 WorldMatrix{ 1.0 };
            glm::vec2 WorldSizeMeters{ 2.0f, 1.125f };
            bool DoubleSided = true;

            // Persisted across hot-reloads so C# bindings survive live editing in NoxStudio!
            std::unordered_map<std::string, std::string> PendingScalars;
            std::unordered_map<std::string, std::vector<NoxUI::UIDataContext::DataRow>> PendingItems;
            std::map<std::pair<std::string, std::string>, std::string> PendingProperties; // (element, attribute) -> value
            std::map<std::string, float> PendingProgress; // element -> SetElementProgress
            std::unordered_map<std::string, std::function<void(const std::string&)>> CommandHandlers;
            std::unordered_map<std::string, std::function<void()>> ClickHandlers;
        };

    private:
        UIInstance& GetOrCreateInstance(UUID entityId);
        UIInstance* FindInstance(UUID entityId);
        const UIInstance* FindInstance(UUID entityId) const;
        void RebindHandlers(UIInstance& inst);
        void Install(UIInstance& inst, NoxUI::UIDocument document);
        bool ApplyProgress(UIInstance& inst, const std::string& elementName, float value);
        bool ApplyProperty(UIInstance& inst, const std::string& elementName, const std::string& property, const std::string& value);
        void ReportOnce(const std::string& message);
        bool RaycastWorldQuad(const UIInstance& inst, const glm::dvec3& rayOrigin, const glm::vec3& rayDir,
                              float& outDist, float& outPxX, float& outPxY) const;
        void SortActiveLists();
        // Where in a screen-space document a point of the view is (its glass may be bent).
        glm::vec2 PointIn(const UIInstance& inst, float x, float y) const;

        std::unordered_map<uint64_t, std::unique_ptr<UIInstance>> m_Instances;
        std::vector<UIInstance*> m_ScreenOrder; // Sorted ascending by SortOrder
        std::vector<UIInstance*> m_WorldList;
        std::unordered_set<std::string> m_Reported;
        uint32_t m_NextWorldSlot = 2000u;
        uint32_t m_LastViewportW = 1280u;
        uint32_t m_LastViewportH = 720u;
        float m_EffectTime = 0.0f; // seconds, for UIScreenEffect
        bool m_LastPointerConsumed = false;
        bool m_DispatchingInjected = false;
        // A real pointer event while an automation tool has the cursor.
        bool IgnoresRealPointer() const;
    };
}

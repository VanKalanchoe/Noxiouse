#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Core/UIDocument.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Rendering/UIDrawList.h>

#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Core/UUID.h"
#include "NoxCore/Scene/Components.h"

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
            std::unordered_map<std::string, std::function<void(const std::string&)>> CommandHandlers;
            std::unordered_map<std::string, std::function<void()>> ClickHandlers;
        };

    private:
        UIInstance& GetOrCreateInstance(UUID entityId);
        UIInstance* FindInstance(UUID entityId);
        const UIInstance* FindInstance(UUID entityId) const;
        void RebindHandlers(UIInstance& inst);
        bool RaycastWorldQuad(const UIInstance& inst, const glm::dvec3& rayOrigin, const glm::vec3& rayDir,
                              float& outDist, float& outPxX, float& outPxY) const;
        void SortActiveLists();

        std::unordered_map<uint64_t, std::unique_ptr<UIInstance>> m_Instances;
        std::vector<UIInstance*> m_ScreenOrder; // Sorted ascending by SortOrder
        std::vector<UIInstance*> m_WorldList;
        uint32_t m_NextWorldSlot = 2000u;
        uint32_t m_LastViewportW = 1280u;
        uint32_t m_LastViewportH = 720u;
        bool m_LastPointerConsumed = false;
    };
}

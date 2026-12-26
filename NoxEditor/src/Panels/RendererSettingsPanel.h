#pragma once

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "NoxCore/Core/Ref.h"
#include "NoxCore/Renderer/PostProcessSettings.h"
#include "NoxCore/Scene/Entity.h"

namespace NoxUI
{
        class UIContext;
        class UIElement;
        class UIPropertyRows;
        class UISettingsView;
    }

namespace Nox
{
    class EditorCamera;
    class Renderer;

    // The post-process rows (PostProcessSettings): Renderer Settings shows the editor's copy, a Post Process Volume's Inspector card
    // its own. `changed` after each edit.
    void AddPostProcessSettingsRows(NoxUI::UIPropertyRows& rows, PostProcessSettings& post, std::function<void()> changed = {});

    // The renderer's debug views by Renderer::setDebugMode number (Renderer Settings > View > Debug View, and the viewport's view
    // mode menu): 0 "Lit", 1 "Base Color" (the viewport's "Unlit"), then the buffers and the passes.
    const std::vector<std::string>& RendererDebugViewNames();

    // Window > Renderer Settings (a category list and one page per category, NoxUI::UISettingsView): how this session renders (debug views, exposure, anti-aliasing, DLSS, shadows, ray tracing, GI,
    // denoisers, streaming pools, the editor's post effects). Not saved: what a project keeps is in Project Settings (the render
    // quality preset and its overrides) and in the scene (a Post Process Volume). Every row reads the renderer each frame, so a
    // preset, the console or MCP changing a setting shows here at once.
    class RendererSettingsPanel
    {
    public:
        struct Hooks
        {
            Renderer* Render = nullptr;
            EditorCamera* Camera = nullptr;
            std::function<Entity()> Hovered;          // the entity under the pointer (the old Stats window)
            std::function<bool()> DumpFrameGraph;     // writes SceneUpdate.dot; false: nothing to dump
        };

        void SetHooks(Hooks hooks) { m_Hooks = std::move(hooks); }
        void ShowShadows();
        const Ref<NoxUI::UIElement>& BuildUI(NoxUI::UIContext* context);
        const Ref<NoxUI::UIElement>& GetRoot() const { return m_Root; }
        // Once a frame while it is shown: the rows follow the renderer.
        void Update();

    private:
        Hooks m_Hooks;
        Ref<NoxUI::UIElement> m_Root;
        Ref<NoxUI::UISettingsView> m_View; // the category list and the pages (the pick and the search kept while the editor runs)
        glm::vec3 m_FogAlbedo{ 1.0f };
    };
}

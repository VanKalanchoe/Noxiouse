#pragma once

#include "EditorUIState.h"
#include <functional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "NoxCore/Core/Ref.h"
#include "NoxCore/Scene/WorldPartition.h"

namespace NoxUI
{
        class UIContext;
        class UIElement;
        class UIStackBox;
        class UILabel;
    }

namespace Nox
{
    class HLODBuilder;
    class Scene;
    class WorldPartitionMap;

    // Window > World Partition (Unreal's World Partition window; the editor UI plan's concept A): a tool strip (Load Around Camera,
    // Load All, Unload All | Load Selected, Unload Selected); the world's cells on a top-down map (unloaded, loading, loaded,
    // activated; their content bounds; the editor camera and its loading range; right-click: Load / Unload Selected) with Follow
    // Camera / Show in Viewport over it and the map key under it; beside it the details column (Settings, HLOD), under the map in a
    // narrow window; the cell summary as the footer. A scene that is not a world shows Convert to World Partition there instead. In
    // Play and Simulate the streaming's state, read-only.
    class WorldPartitionPanel
    {
    public:
        struct Hooks
        {
            std::function<Ref<Scene>()> ActiveScene;
            std::function<bool()> Editing;
            std::function<glm::dvec3()> StreamingSource;   // the camera the cells stream around
            std::function<void()> Save;
            std::function<void()> SceneChanged;            // a world setting changed (an undo step; unsaved)
            std::function<void()> BuildHLODs;
            std::function<const HLODBuilder*()> RunningBuild;
            std::function<void(const std::string& text, std::function<void()> save, std::function<void()> dontSave)> AskSave;
        };

        void SetHooks(Hooks hooks) { m_Hooks = std::move(hooks); }
        const Ref<NoxUI::UIElement>& BuildUI(NoxUI::UIContext* context);
        const Ref<NoxUI::UIElement>& GetRoot() const { return m_Root; }
        void Update();
        // The loaded cells' content bounds drawn in the viewports (while the window is open and Show in Viewport is on).
        bool ShowCellsInViewport() const { return m_ShowInViewport; }

    private:
        uint64_t Signature() const;
        void Rebuild();
        // Unloads the cells, asking first (Save / Don't Save / Cancel) when one has unsaved changes.
        void RequestUnload(std::vector<WorldCellCoord> cells);
        void Changed() const;

        Hooks m_Hooks;
        NoxUI::UIContext* m_Context = nullptr;
        Ref<NoxUI::UIElement> m_Root;
        Ref<NoxUI::UIStackBox> m_Details;    // the details column's sections (rebuilt when the signature changes)
        Ref<NoxUI::UIElement> m_Strip;       // the tool strip (only for a world)
        Ref<NoxUI::UIElement> m_WorldBody;   // the map with its bars and the details column (only for a world)
        Ref<NoxUI::UIElement> m_ConvertScroll;
        Ref<NoxUI::UIStackBox> m_ConvertPage; // Convert to World Partition (a scene that is not a world)
        Ref<NoxUI::UIElement> m_Footer;      // the summary (only for a world)
        Ref<NoxUI::UIElement> m_Map;         // (a WorldPartitionMap, defined in the .cpp)
        EditorSectionState m_Expanded{ "WorldPartition" }; // (which sections are open, saved per project)
        uint64_t m_Signature = 0;
        bool m_Rebuild = true;
        bool m_ShowInViewport = true;
        bool m_FollowCamera = true;
        WorldPartitionSettings m_NewSettings;  // the convert / cell size fields
        const Scene* m_SettingsScene = nullptr; // the scene they were taken from
        std::set<WorldCellCoord> m_Selection;   // cells picked on the map
    };
}

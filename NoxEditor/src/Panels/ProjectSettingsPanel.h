#pragma once

#include "EditorUIState.h"
#include <cstdint>
#include <functional>
#include <future>
#include <string>
#include <unordered_map>
#include <vector>

#include "NoxCore/Core/Ref.h"
#include "Panels/InputSettingsPage.h"
#include <NoxUI/Widgets/UIPropertyRows.h>

namespace NoxUI
{
        class UIContext;
        class UIElement;
        class UIStackBox;
        class UITextInput;
        class UISettingsView;
        class UIPropertyRows;
    }

namespace Nox
{
    class Renderer;

    // Window > Project Settings: a category list with search at the left, the picked category's page at the right (flat rows,
    // help in tooltips). What the project keeps (the .nproj, saved at each change): the start scene, the render quality
    // preset and the renderer settings saved on top of it, the packaged game's window, the physical surfaces. Split from the old
    // editor's Settings window, which mixed these with session-only renderer switches (those are in Renderer Settings).
    class ProjectSettingsPanel
    {
    public:
        struct Hooks
        {
            Renderer* Render = nullptr;
            // Applies a quality preset (the editor keeps an orthographic view raster only).
            std::function<void(int quality)> ApplyQuality;
            // A physical surface was renamed: what uses the old name in the open scene follows (materials are done here).
            std::function<void(const std::string& from, const std::string& to)> SurfaceRenamed;
            // Opens an asset's editor (Input > Open Context / Open Action).
            std::function<void(uint64_t handle)> OpenAsset;
            // The Input page (InputSettingsPage::Hooks): an asset's window with unsaved edits, the page wrote an asset, new files.
            std::function<bool(uint64_t handle)> HasUnsavedEditor;
            std::function<void(uint64_t handle)> AssetWritten;
            std::function<void()> AssetsCreated;
            // C# Scripts > Choose Folder: moves the scripts folder to `relative` (inside the project folder); the editor saves the .nproj
            // and points its script build at the new place. Returns what went wrong, or warnings (empty: moved cleanly).
            std::function<std::string(const std::filesystem::path& relative, bool& moved)> MoveScriptsFolder;
        };

        void SetHooks(Hooks hooks)
        {
            m_Hooks = std::move(hooks);
            m_InputPage.SetHooks({ m_Hooks.OpenAsset, m_Hooks.HasUnsavedEditor, m_Hooks.AssetWritten, m_Hooks.AssetsCreated });
        }
        const Ref<NoxUI::UIElement>& BuildUI(NoxUI::UIContext* context);
        const Ref<NoxUI::UIElement>& GetRoot() const { return m_Root; }
        // Once a frame while shown.
        void Update();
        // Another project opened: the rows read its settings (built again).
        void MarkDirty() { m_Rebuild = true; m_AuditCompleted = false; m_ScriptsFolderMessage.clear(); m_InputPage.MarkDirty(); }

    private:
        struct MaterialAuditResult
        {
            std::vector<std::string> NonPhysical;
            size_t TotalMaterials = 0;
        };

        // A new page under its category (the list in ProjectSettingsPanel.cpp): its title, one muted line (the longer help in its
        // tooltip); its rows go into the returned builder.
        NoxUI::UIPropertyRows BeginPage(const std::string& id, const std::string& title, const std::string& subtitle,
                                        const std::string& subtitleTooltip = {});

        void StartMaterialAudit();
        void RebuildSurfaces();
        // The project's icon as a texture (Description > Icon), loaded again when the file changes; invalid without one.
        NoxUI::UITextureID LoadIconPreview();
        void CommitSurface(size_t index, const std::string& name);

        Hooks m_Hooks;
        InputSettingsPage m_InputPage;
        NoxUI::UIContext* m_Context = nullptr;
        Ref<NoxUI::UIElement> m_Root;
        Ref<NoxUI::UISettingsView> m_View; // the category list and the pages (the pick and the search kept while the editor runs)
        Ref<NoxUI::UIStackBox> m_Surfaces;
        std::vector<Ref<NoxUI::UITextInput>> m_SurfaceFields; // index i: surface i (none for "Default")
        NoxUI::UIPropertyRows::Style m_SurfaceStyle;             // the Surfaces card's rows' look (built again on their own)
        NoxUI::UITextureID m_IconTexture = NoxUI::kInvalidTextureID;
        std::string m_IconKey; // the icon file and its time the texture was made from
        std::future<MaterialAuditResult> m_AuditFuture;
        MaterialAuditResult m_AuditResult;
        bool m_AuditCompleted = false;
        bool m_AuditRunning = false;
        bool m_Rebuild = false;
        std::string m_ScriptsFolderMessage; // (C# Scripts: the last move's result)
        bool m_SurfacesDirty = false;
    };
}

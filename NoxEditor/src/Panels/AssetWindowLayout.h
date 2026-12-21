#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "NoxCore/Core/Ref.h"
#include <NoxUI/Layout/UIDockSpace.h>

namespace NoxUI
{
    class UIButton;
    class UIElement;
}

namespace Nox
{
    Ref<NoxUI::UIWindow> OpenRememberedWindow(NoxUI::UIDockSpace& dock, const std::string& title,
        const Ref<NoxUI::UIElement>& root, NoxUI::UIVec2 pos, NoxUI::UIVec2 size, const std::string& key);

    // An asset window's panels (Viewport, Details, Preview Scene Settings, ...) docked in a dock space of the window's own, as
    // Unreal's asset editors do (their tab manager): drag the line between two panels to resize them, drag a tab to move it beside,
    // over or under another panel (or out, floating inside the window), close a tab with its X (or right-click > Hide Tab), and get
    // it back from the toolbar's Window button, where it was. Window > Reset Layout puts the panels where they start.
    //
    // One layout per kind of window (`id`: "MaterialEditor"), kept in <Project>/Saved/Layout/<id>.nlayout next to the editor's own
    // layout: saved a moment after a change, read when a window of that kind opens. Two open windows of a kind share it (the one
    // changed last is what the next window opens with), as Unreal's editor layouts are per asset editor, not per asset.
    class AssetWindowLayout
    {
    public:
        explicit AssetWindowLayout(std::string id);
        ~AssetWindowLayout();
        AssetWindowLayout(const AssetWindowLayout&) = delete;
        AssetWindowLayout& operator=(const AssetWindowLayout&) = delete;

        // The default layout, panel by panel in order: the first fills the window; each next one docks at `zone` of the panel
        // `target` (Center: a tab beside it; Left / Right / Top / Bottom: a split, the new panel taking `ratio` of it). `tooltip`
        // is the Window menu's for it.
        void AddPanel(const std::string& title, const Ref<NoxUI::UIElement>& content,
                      NoxUI::UIDockDropZone zone = NoxUI::UIDockDropZone::Center, const std::string& target = {}, float ratio = 0.5f,
                      const std::string& tooltip = {});
        // The panel shown first in its tab group by default (the Details tab before Preview Scene Settings).
        void SetFrontByDefault(const std::string& title) { m_FrontByDefault.push_back(title); }

        // The dock space: the default layout, then the saved one over it (a saved file that cannot be read leaves the default).
        Ref<NoxUI::UIDockSpace> Build();
        const Ref<NoxUI::UIDockSpace>& GetDock() const { return m_Dock; }
        // A dock space a window built itself (UI Studio's workspace): its panels `titles` (the Window menu's), `dockDefaults`
        // puts them where they start (Reset Layout). The saved layout is read over it now, and kept as Build's.
        void Adopt(const Ref<NoxUI::UIDockSpace>& dock, const std::vector<std::string>& titles, std::function<void()> dockDefaults);

        // The toolbar's Window button (Unreal's Window menu): each panel with a check mark while open -- a click shows it (a closed
        // one comes back where it was) -- and Reset Layout.
        Ref<NoxUI::UIButton> MakeWindowButton();

        bool IsOpen(const std::string& title) const;
        // Open and in view: not closed, and the shown tab of its group (a preview behind another tab need not be drawn).
        bool IsShown(const std::string& title) const;
        // Shows the panel: brings a closed one back where it was, makes a docked one the shown tab of its group.
        void Show(const std::string& title);
        // Every panel where it starts (the default layout); the saved file is replaced.
        void ResetLayout();

        // Once a frame: the layout is saved 0.6 s after a change, not while a divider or tab is dragged.
        void Update();

    private:
        struct Panel
        {
            std::string Title;
            Ref<NoxUI::UIElement> Content;
            NoxUI::UIDockDropZone Zone = NoxUI::UIDockDropZone::Center;
            std::string Target;
            float Ratio = 0.5f;
            std::string Tooltip;
        };

        std::filesystem::path LayoutPath() const;
        void DockDefaults();
        void LoadSaved();
        void Save();

        std::string m_Id;
        std::vector<Panel> m_Panels;
        std::vector<std::string> m_FrontByDefault;
        std::function<void()> m_AdoptedDefaults;
        Ref<NoxUI::UIDockSpace> m_Dock;
        uint64_t m_SavedVersion = 0;
        bool m_SavePending = false;
        std::chrono::steady_clock::time_point m_ChangedAt{};
    };
}

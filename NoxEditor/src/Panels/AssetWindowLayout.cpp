#include "AssetWindowLayout.h"
#include <fstream>

#include "NoxCore/Core/Log.h"
#include "NoxCore/Project/Project.h"
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Layout/UITabPanel.h>
#include <NoxUI/Layout/UIWindow.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UIMenu.h>

namespace Nox
{
    Ref<NoxUI::UIWindow> OpenRememberedWindow(NoxUI::UIDockSpace& dock, const std::string& title,
        const Ref<NoxUI::UIElement>& root, NoxUI::UIVec2 pos, NoxUI::UIVec2 size, const std::string& key)
    {
        const auto path = Project::GetProjectDirectory() / "Saved" / "Layout" / (key + ".rect");
        std::error_code ec;
        bool writable = true;
        if (std::filesystem::exists(path, ec) || ec)
        {
            std::ifstream in(path);
            float x, y, w, h;
            if (in >> x >> y >> w >> h && std::isfinite(x) && std::isfinite(y) &&
                std::isfinite(w) && std::isfinite(h) && w > 0 && h > 0 && (in >> std::ws).eof())
            {
                pos = { x, y };
                size = { w, h };
            }
            else
            {
                writable = false;
                NOX_CORE_WARN("Unreadable window placement preserved: {}", path.string());
            }
        }
        const auto area = dock.GetBounds();
        if (area.Width() > 0 && area.Height() > 0)
        {
            size.x = std::min(size.x, area.Width());
            size.y = std::min(size.y, area.Height());
            pos.x = std::clamp(pos.x, 0.f, area.Width() - size.x);
            pos.y = std::clamp(pos.y, 0.f, area.Height() - size.y);
        }
        auto window = dock.FloatPanel(title, root, pos, size, false);
        if (window && writable)
            window->OnPlacementChanged = [path](const NoxUI::UIWindow& w)
            {
                std::error_code error;
                std::filesystem::create_directories(path.parent_path(), error);
                auto temp = path;
                temp += ".tmp";
                std::ofstream out(temp);
                out << w.AnchorOffsets.Left << ' ' << w.AnchorOffsets.Top << ' ' << w.FixedSize.x << ' ' << w.FixedSize.y;
                out.close();
                if (out) std::filesystem::rename(temp, path, error);
                if (!out || error) NOX_CORE_WARN("Could not save window placement: {}", path.string());
            };
        return window;
    }

    namespace
    {
        constexpr float kSaveDelaySeconds = 0.6f;
    }

    AssetWindowLayout::AssetWindowLayout(std::string id)
        : m_Id(std::move(id))
    {
    }

    AssetWindowLayout::~AssetWindowLayout()
    {
        if (m_SavePending)
            Save(); // (the window closed within the delay: what the user just did is kept)
    }

    void AssetWindowLayout::AddPanel(const std::string& title, const Ref<NoxUI::UIElement>& content, NoxUI::UIDockDropZone zone,
                                     const std::string& target, float ratio, const std::string& tooltip)
    {
        for (Panel& panel : m_Panels)
            if (panel.Title == title) // (a window built again: its new content, not a second panel)
            {
                panel = { title, content, zone, target, ratio, tooltip };
                return;
            }
        m_Panels.push_back({ title, content, zone, target, ratio, tooltip });
    }

    std::filesystem::path AssetWindowLayout::LayoutPath() const
    {
        if (!Project::GetActive())
            return {};
        return Project::GetProjectDirectory() / "Saved" / "Layout" / (m_Id + ".nlayout");
    }

    void AssetWindowLayout::DockDefaults()
    {
        if (m_AdoptedDefaults)
        {
            m_AdoptedDefaults();
            return;
        }
        for (const Panel& panel : m_Panels)
        {
            if (panel.Content && panel.Content->GetParent())
                panel.Content->GetParent()->RemoveChild(panel.Content); // (Reset Layout: out of the old tab panels first)
            m_Dock->AddPanel(panel.Title, panel.Content, panel.Zone, panel.Target, panel.Ratio);
        }
        for (const std::string& title : m_FrontByDefault)
            Show(title);
    }

    Ref<NoxUI::UIDockSpace> AssetWindowLayout::Build()
    {
        m_Dock = NoxUI::MakeUI<NoxUI::UIDockSpace>();
        m_Dock->WidthMode = NoxUI::UISizeMode::Fill;
        m_Dock->HeightMode = NoxUI::UISizeMode::Fill;
        // (no context set: menus and drags use the window the dock space is in, the editor's or one torn off; GetContext)
        m_Dock->SetTabsClosable(true);
        DockDefaults();
        LoadSaved();
        return m_Dock;
    }

    void AssetWindowLayout::Adopt(const Ref<NoxUI::UIDockSpace>& dock, const std::vector<std::string>& titles, std::function<void()> dockDefaults)
    {
        m_Dock = dock;
        m_AdoptedDefaults = std::move(dockDefaults);
        m_Panels.clear();
        for (const std::string& title : titles)
            m_Panels.push_back({ title, {} });
        if (m_Dock)
            LoadSaved();
    }

    void AssetWindowLayout::LoadSaved()
    {
        const std::filesystem::path path = LayoutPath();
        std::error_code ec;
        if (!path.empty() && std::filesystem::exists(path, ec))
        {
            const bool loaded = m_Dock->LoadLayout(path);
            // Every panel somewhere (open or closed); a file that could not be read gives the default layout.
            bool complete = loaded;
            for (const Panel& panel : m_Panels)
                complete = complete && (m_Dock->HasPanel(panel.Title) || m_Dock->IsPanelClosed(panel.Title));
            if (!complete)
            {
                NOX_CORE_WARN("{}: the saved layout {} could not be read; the default layout is used", m_Id, path.string());
                m_Dock->ClearPanels();
                DockDefaults();
            }
        }
        m_SavedVersion = m_Dock->GetLayoutVersion();
    }

    bool AssetWindowLayout::IsOpen(const std::string& title) const
    {
        return m_Dock && m_Dock->HasPanel(title);
    }

    bool AssetWindowLayout::IsShown(const std::string& title) const
    {
        if (!IsOpen(title))
            return false;
        for (const Panel& panel : m_Panels)
        {
            if (panel.Title != title)
                continue;
            for (const NoxUI::UIElement* e = panel.Content.get(); e; e = e->GetParent())
            {
                if (!e->Visible)
                    return false;
                if (e == m_Dock.get())
                    break;
            }
            return true;
        }
        return false;
    }

    void AssetWindowLayout::Show(const std::string& title)
    {
        if (!m_Dock)
            return;
        if (m_Dock->IsPanelClosed(title))
        {
            m_Dock->ReopenPanel(title);
            return;
        }
        if (const Ref<NoxUI::UIDockNode> node = m_Dock->FindNodeByPanelTitle(title); node && node->TabPanel)
        {
            for (size_t i = 0; i < node->TabPanel->GetTabCount(); ++i)
                if (node->TabPanel->GetTabTitle(i) == title)
                    node->TabPanel->SetActiveTab(i);
        }
        else if (const Ref<NoxUI::UIWindow> window = m_Dock->FindFloatingWindow(title); window && window->OnActivate)
        {
            window->OnActivate(); // (in front of the other floating panels)
        }
    }

    void AssetWindowLayout::ResetLayout()
    {
        if (!m_Dock)
            return;
        m_Dock->ClearPanels();
        DockDefaults();
        m_Dock->MarkLayoutDirty(); // (saved: the reset layout is the one the next window opens with)
    }

    Ref<NoxUI::UIButton> AssetWindowLayout::MakeWindowButton()
    {
        Ref<NoxUI::UIButton> button(new NoxUI::UIButton("Window"));
        button->StyleClass = "ToolButton";
        button->Icon = "lucide:layout-panel-left";
        button->AutoIcon = false;
        button->Chevron = true;
        button->Tooltip = "Window: show this window's panels (a closed one comes back where it was) or reset their layout";
        button->WidthMode = NoxUI::UISizeMode::Auto;
        button->HeightMode = NoxUI::UISizeMode::Auto;
        button->VAlign = NoxUI::UIAlignment::Center;
        NoxUI::UIButton* raw = button.get();
        button->OnClick = [this, raw]()
        {
            NoxUI::UIContext* context = NoxUI::UIContext::GetCurrent();
            if (!context)
                return;
            std::vector<NoxUI::UIMenuItem> items;
            for (const Panel& panel : m_Panels)
            {
                NoxUI::UIMenuItem item{ panel.Title };
                item.Checked = IsOpen(panel.Title);
                item.Tooltip = !panel.Tooltip.empty() ? panel.Tooltip
                                                      : (item.Checked ? "Open: a click shows it" : "Closed: a click brings it back where it was");
                const std::string title = panel.Title;
                item.OnTrigger = [this, title]() { Show(title); };
                items.push_back(std::move(item));
            }
            items.push_back({ "", "", {}, true });
            NoxUI::UIMenuItem reset{ "Reset Layout" };
            reset.Tooltip = "Every panel back where it starts in this kind of window (the saved layout is replaced)";
            reset.OnTrigger = [this]() { ResetLayout(); };
            items.push_back(std::move(reset));
            NoxUI::UIMenuPopup::ShowPopupMenu(*context, raw->GetBounds(), std::move(items), true);
        };
        return button;
    }

    void AssetWindowLayout::Update()
    {
        if (!m_Dock)
            return;
        const uint64_t version = m_Dock->GetLayoutVersion();
        if (version != m_SavedVersion)
        {
            m_SavedVersion = version;
            m_SavePending = true;
            m_ChangedAt = std::chrono::steady_clock::now();
        }
        if (!m_SavePending || m_Dock->IsDragging() || NoxUI::UIContext::IsMouseButtonHeld())
            return;
        const float waited = std::chrono::duration<float>(std::chrono::steady_clock::now() - m_ChangedAt).count();
        if (waited >= kSaveDelaySeconds)
        {
            m_SavePending = false;
            Save();
        }
    }

    void AssetWindowLayout::Save()
    {
        const std::filesystem::path path = LayoutPath();
        if (path.empty() || !m_Dock)
            return;
        if (!m_Dock->SaveLayout(path))
            NOX_CORE_WARN("{}: could not save the window layout to {}", m_Id, path.string());
    }
}

#include "AssetEditor.h"
#include "AssetWindowLayout.h"

#include <algorithm>

#include "Panels/InspectorWidgets.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/UI/Core/UILayer.h"
#include <NoxUI/Core/UIViewportManager.h>
#include <NoxUI/Layout/UIDockSpace.h>
#include <NoxUI/Layout/UITabPanel.h>
#include <NoxUI/Layout/UIWindow.h>
#include <NoxUI/Widgets/UIButton.h>

namespace Nox
{
    void RefreshSaveButton(NoxUI::UIButton& button, bool dirty, AssetHandle handle, const std::string& note)
    {
        const std::string file = AssetManager::GetMetadata(handle).FilePath.generic_string();
        std::string tooltip = dirty ? "Write the changes to " + (file.empty() ? std::string("its file") : file)
                                    : "Saved: " + (file.empty() ? std::string("nothing") : file + " has nothing") + " to save";
        if (!note.empty())
            tooltip += "\n" + note;
        if (button.IsEnabled() != dirty)
            button.SetEnabled(dirty);
        const char* variant = dirty ? "on" : "";
        if (button.StyleVariant != variant)
            button.StyleVariant = variant;
        if (button.Tooltip != tooltip)
            button.Tooltip = tooltip;
    }

    namespace
    {
        NoxUI::UIDockSpace* Dock()
        {
            UILayer* uiLayer = Application::Get().GetUILayer();
            return uiLayer ? uiLayer->GetDockSpaceRef().get() : nullptr;
        }

        void Raise(NoxUI::UIDockSpace& dock, const std::string& title)
        {
            if (const Ref<NoxUI::UIWindow> window = dock.FindFloatingWindow(title); window && window->OnActivate)
            {
                window->OnActivate();
                return;
            }
            if (Ref<NoxUI::UIDockNode> node = dock.FindNodeByPanelTitle(title); node && node->TabPanel)
                for (size_t i = 0; i < node->TabPanel->GetTabCount(); ++i)
                    if (node->TabPanel->GetTabTitle(i) == title)
                        node->TabPanel->SetActiveTab(i);
        }
    }

    void AssetEditorManager::Say(NoxUI::UINotificationSeverity severity, std::string title, std::string message) const
    {
        if (m_Hooks.Notify)
            m_Hooks.Notify({ severity, std::move(title), std::move(message) });
    }

    AssetEditorManager::OpenEditor* AssetEditorManager::FindByTitle(const std::string& title)
    {
        const auto found = std::find_if(m_Open.begin(), m_Open.end(), [&](const OpenEditor& open) { return open.Title == title; });
        return found == m_Open.end() ? nullptr : &*found;
    }

    bool AssetEditorManager::IsEditorWindow(const std::string& title) const
    {
        return std::any_of(m_Open.begin(), m_Open.end(), [&](const OpenEditor& open) { return open.Title == title; });
    }

    bool AssetEditorManager::Open(AssetHandle handle)
    {
        NoxUI::UIDockSpace* dock = Dock();
        if (!dock || handle == 0 || !AssetManager::IsAssetHandleValid(handle))
            return false;
        for (OpenEditor& open : m_Open)
        {
            if (open.Editor->GetHandle() == handle)
            {
                if (open.WorkspaceTab)
                    SetActiveWorkspaceTab(handle);
                else
                    Raise(*dock, open.Title);
                return true;
            }
        }
        const AssetEditorRegistry::Factory* factory = m_Registry.Find(AssetManager::GetAssetType(handle));
        if (!factory)
            return false;
        std::unique_ptr<AssetEditor> editor = (*factory)(handle);
        if (!editor || !editor->IsValid())
        {
            Say(NoxUI::UINotificationSeverity::Error, AssetDisplayName(handle) + " not opened", "It could not be loaded -- see the Output Log.");
            return false;
        }
        editor->Notify = m_Hooks.Notify;
        editor->OpenAsset = m_Hooks.OpenAsset;
        std::string title = editor->GetWindowTitle();
        const bool isTab = editor->OpensAsWorkspaceTab();
        const Ref<NoxUI::UIElement> root = editor->BuildUI();
        if (isTab)
        {
            m_Open.push_back({ std::move(editor), std::move(title), root, true, false });
            m_ActiveWorkspaceTab = handle;
            if (m_Hooks.OnWorkspaceTabsChanged)
                m_Hooks.OnWorkspaceTabsChanged();
            return true;
        }
        const float offset = static_cast<float>((m_Open.size() % 5) * 28);
        OpenRememberedWindow(*dock, title, root, { 220.0f + offset, 90.0f + offset }, editor->GetDefaultSize(), "Asset-" + std::to_string(uint64_t(handle)));
        m_Open.push_back({ std::move(editor), std::move(title), root, false, false });
        return true;
    }

    void AssetEditorManager::Update()
    {
        if (m_Open.empty())
            return;
        NoxUI::UIDockSpace* dock = Dock();
        bool tabsChanged = false;
        // A window open nowhere (not docked, floating or torn off) ends its editor. Closing asked about unsaved edits
        // (CanClosePanel); a window gone another way drops them (the asset is the file's again) and says so. An asset deleted
        // while open ends its editor too.
        std::erase_if(m_Open, [&](OpenEditor& open)
        {
            const AssetHandle h = open.Editor->GetHandle();
            const bool assetGone = !AssetManager::IsAssetHandleValid(h);
            if (open.WorkspaceTab)
            {
                if (!assetGone)
                    return false;
                open.Editor->EndPreview();
                if (open.Root)
                    open.Root->ClearSyncsRecursive();
                if (m_ActiveWorkspaceTab == h)
                    m_ActiveWorkspaceTab = 0;
                tabsChanged = true;
                return true;
            }
            if (!assetGone && dock && dock->HasPanel(open.Title))
                return false;
            if (assetGone && dock && !dock->RemovePanel(open.Title))
                if (UILayer* uiLayer = Application::Get().GetUILayer(); uiLayer && uiLayer->GetViewportManager())
                    uiLayer->GetViewportManager()->ClosePanel(open.Title);
            open.Editor->EndPreview();
            if (open.Root)
                open.Root->ClearSyncsRecursive();
            if (open.Editor->IsDirty() && !assetGone)
                Say(NoxUI::UINotificationSeverity::Warning, open.Editor->GetName() + ": unsaved changes dropped",
                    "Its window closed without the Save question; the asset is the file's version again.");
            return true;
        });
        for (OpenEditor& open : m_Open)
        {
            open.Editor->Update();
            if (open.WorkspaceTab)
            {
                const bool dirty = open.Editor->IsDirty();
                if (dirty != open.LastDirty)
                {
                    open.LastDirty = dirty;
                    tabsChanged = true;
                }
            }
        }
        if (tabsChanged && m_Hooks.OnWorkspaceTabsChanged)
            m_Hooks.OnWorkspaceTabsChanged();
    }

    std::vector<AssetEditorManager::WorkspaceTabInfo> AssetEditorManager::GetWorkspaceTabs() const
    {
        std::vector<WorkspaceTabInfo> tabs;
        for (const OpenEditor& open : m_Open)
        {
            if (!open.WorkspaceTab)
                continue;
            tabs.push_back({
                open.Editor->GetHandle(),
                open.Editor->GetName(),
                open.Title,
                open.Editor->GetKind(),
                open.Editor->IsDirty(),
                open.Root
            });
        }
        return tabs;
    }

    void AssetEditorManager::SetActiveWorkspaceTab(AssetHandle handle)
    {
        if (handle != 0)
        {
            const bool exists = std::any_of(m_Open.begin(), m_Open.end(), [&](const OpenEditor& open)
            {
                return open.WorkspaceTab && open.Editor->GetHandle() == handle;
            });
            if (!exists)
                handle = 0;
        }
        if (m_ActiveWorkspaceTab != handle)
        {
            m_ActiveWorkspaceTab = handle;
            if (m_Hooks.OnWorkspaceTabsChanged)
                m_Hooks.OnWorkspaceTabsChanged();
        }
    }

    void AssetEditorManager::CloseWorkspaceTabNow(AssetHandle handle)
    {
        bool removed = false;
        std::erase_if(m_Open, [&](OpenEditor& open)
        {
            if (!open.WorkspaceTab || open.Editor->GetHandle() != handle)
                return false;
            open.Editor->EndPreview();
            if (open.Root)
                open.Root->ClearSyncsRecursive();
            removed = true;
            return true;
        });
        if (!removed)
            return;
        if (m_ActiveWorkspaceTab == handle)
        {
            m_ActiveWorkspaceTab = 0;
            for (const OpenEditor& open : m_Open)
                if (open.WorkspaceTab)
                    m_ActiveWorkspaceTab = open.Editor->GetHandle();
        }
        if (m_Hooks.OnWorkspaceTabsChanged)
            m_Hooks.OnWorkspaceTabsChanged();
    }

    void AssetEditorManager::RequestCloseWorkspaceTab(AssetHandle handle)
    {
        auto it = std::find_if(m_Open.begin(), m_Open.end(), [&](const OpenEditor& open)
        {
            return open.WorkspaceTab && open.Editor->GetHandle() == handle;
        });
        if (it == m_Open.end())
            return;
        if (!it->Editor->IsDirty() || !m_Hooks.AskSave)
        {
            CloseWorkspaceTabNow(handle);
            return;
        }
        m_Hooks.AskSave("Save changes to the " + std::string(it->Editor->GetKind()) + " " + it->Editor->GetName() + " before closing it?",
            [this, handle]()
            {
                if (AssetEditor* ed = Find(handle))
                {
                    ed->Save();
                    if (!ed->IsDirty())
                        CloseWorkspaceTabNow(handle);
                }
            },
            [this, handle]()
            {
                if (AssetEditor* ed = Find(handle))
                {
                    if (ed->RevertToDisk())
                        CloseWorkspaceTabNow(handle);
                }
            });
    }

    void AssetEditorManager::CloseWindow(const std::string& title)
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer)
            return;
        bool closed = false;
        if (const auto& dock = uiLayer->GetDockSpaceRef())
            closed = dock->RemovePanel(title);
        if (!closed)
            if (NoxUI::UIViewportManager* windows = uiLayer->GetViewportManager())
                windows->ClosePanel(title);
    }

    bool AssetEditorManager::CanClosePanel(const std::string& title)
    {
        OpenEditor* open = FindByTitle(title);
        if (!open || !open->Editor->IsDirty())
            return true;
        if (!m_Hooks.AskSave)
            return true;
        // Kept open; the answer closes it (or not). Looked up by title again then: the dialog outlives this call.
        m_Hooks.AskSave("Save changes to the " + std::string(open->Editor->GetKind()) + " " + open->Editor->GetName() + " before closing it?",
            [this, title]()
            {
                OpenEditor* editor = FindByTitle(title);
                if (!editor)
                    return;
                editor->Editor->Save();
                if (!editor->Editor->IsDirty()) // (not written: the window stays, the toast says why)
                    CloseWindow(title);
            },
            [this, title]()
            {
                OpenEditor* editor = FindByTitle(title);
                if (editor && editor->Editor->RevertToDisk())
                    CloseWindow(title);
            });
        return false;
    }

    void AssetEditorManager::CloseAll()
    {
        const bool hadTabs = std::any_of(m_Open.begin(), m_Open.end(), [](const OpenEditor& o) { return o.WorkspaceTab; });
        for (const OpenEditor& open : m_Open)
        {
            open.Editor->EndPreview();
            if (open.Root)
                open.Root->ClearSyncsRecursive();
            if (!open.WorkspaceTab)
                CloseWindow(open.Title);
        }
        m_Open.clear(); // (edits not saved by now go back to the files: the caller asked)
        m_ActiveWorkspaceTab = 0;
        if (hadTabs && m_Hooks.OnWorkspaceTabsChanged)
            m_Hooks.OnWorkspaceTabsChanged();
    }

    AssetEditor* AssetEditorManager::Find(AssetHandle handle) const
    {
        for (const OpenEditor& open : m_Open)
            if (open.Editor->GetHandle() == handle)
                return open.Editor.get();
        return nullptr;
    }

    bool AssetEditorManager::AnyPreviewing() const
    {
        return std::any_of(m_Open.begin(), m_Open.end(), [](const OpenEditor& open) { return open.Editor->IsPreviewing(); });
    }

    void AssetEditorManager::EndPreviews()
    {
        for (OpenEditor& open : m_Open)
            open.Editor->EndPreview();
    }

    bool AssetEditorManager::HasUnsaved() const
    {
        return std::any_of(m_Open.begin(), m_Open.end(), [](const OpenEditor& open) { return open.Editor->IsDirty(); });
    }

    std::vector<std::string> AssetEditorManager::UnsavedNames() const
    {
        std::vector<std::string> names;
        for (const OpenEditor& open : m_Open)
            if (open.Editor->IsDirty())
                names.push_back("the " + std::string(open.Editor->GetKind()) + " " + open.Editor->GetName());
        return names;
    }

    void AssetEditorManager::SaveAll()
    {
        for (OpenEditor& open : m_Open)
            if (open.Editor->IsDirty())
                open.Editor->Save();
    }

    void AssetEditorManager::RevertAll()
    {
        for (OpenEditor& open : m_Open)
            if (open.Editor->IsDirty())
                open.Editor->RevertToDisk();
    }
}

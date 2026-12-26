#pragma once

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Core/Ref.h"
#include <NoxUI/Core/UITypes.h>

namespace NoxUI
{
        class UIButton;
        class UIDockSpace;
        class UIElement;
    }

namespace Nox
{

    // One asset open in its own editor window (Unreal's FAssetEditorToolkit): a graph, a material ... The window around it, the
    // "Save changes?" question when it closes and the editor's end belong to AssetEditorManager.
    class AssetEditor
    {
    public:
        virtual ~AssetEditor() = default;

        virtual AssetHandle GetHandle() const = 0;
        // The asset's name ("UAL_Locomotion") and what it is, for questions ("graph", "material").
        virtual const std::string& GetName() const = 0;
        virtual const char* GetKind() const = 0;
        // The window's title ("Graph: UAL_Locomotion"); one window per asset.
        virtual std::string GetWindowTitle() const = 0;
        virtual NoxUI::UIVec2 GetDefaultSize() const { return { 900.0f, 600.0f }; }
        // True: opens as a top-level Unreal-style full-workspace document tab (replacing the 3D Scene workspace while active).
        virtual bool OpensAsWorkspaceTab() const { return false; }

        // False: the asset could not be loaded (no window is made).
        virtual bool IsValid() const { return true; }
        virtual Ref<NoxUI::UIElement> BuildUI() = 0;
        // Once a frame while the window is open.
        virtual void Update() {}

        // Unsaved edits: asked about when the window closes or the editor would drop them.
        virtual bool IsDirty() const { return false; }
        // Writes the asset (IsDirty() then says whether it worked).
        virtual void Save() {}
        // Drops the unsaved edits (the asset is the file's again); false when that failed (the edits stay).
        virtual bool RevertToDisk() { return true; }

        // An editor that poses the scene to preview (a timeline): while it does, the scene's undo history waits (the poses are not
        // edits), and saving the scene or starting Play ends the preview first (what the targets had comes back).
        virtual bool IsPreviewing() const { return false; }
        virtual void EndPreview() {}

        // Set by the manager: toasts, and opening another asset (a material's texture).
        std::function<void(NoxUI::UINotification)> Notify;
        std::function<void(AssetHandle)> OpenAsset;
    };

    // The Save button every asset editor's toolbar has, kept up to date once a frame: lit ("on") while there are unsaved edits,
    // greyed out otherwise, its tooltip naming the file (`note` added on a line of its own). The file name is not repeated next to
    // the button: the tab names the asset (with "*" while unsaved), and saving says so in a toast (Notify).
    void RefreshSaveButton(NoxUI::UIButton& button, bool dirty, AssetHandle handle, const std::string& note = {});

    // Which editor opens an asset type (Unreal's asset type actions): a type registers a factory; the Content Browser and the
    // Inspector open assets through it, and the editor layer has no switch over asset types.
    class AssetEditorRegistry
    {
    public:
        using Factory = std::function<std::unique_ptr<AssetEditor>(AssetHandle)>;
        void Register(AssetType type, Factory factory) { m_Factories[type] = std::move(factory); }
        const Factory* Find(AssetType type) const
        {
            const auto found = m_Factories.find(type);
            return found == m_Factories.end() ? nullptr : &found->second;
        }

    private:
        std::unordered_map<AssetType, Factory> m_Factories;
    };

    // The open asset editors (Unreal's UAssetEditorSubsystem): opens one window per asset (or raises it), runs them each frame,
    // asks before a window with unsaved edits closes (Save / Don't Save / Cancel), and ends an editor when its window is gone.
    class AssetEditorManager
    {
    public:
        struct Hooks
        {
            std::function<void(NoxUI::UINotification)> Notify;
            // The "Save changes?" dialog: its text, then Save and Don't Save (Cancel does nothing).
            std::function<void(const std::string& text, std::function<void()> save, std::function<void()> dontSave)> AskSave;
            std::function<void(AssetHandle)> OpenAsset;
            // Fired whenever a top-level workspace document tab opens, closes, activates, or changes dirty state.
            std::function<void()> OnWorkspaceTabsChanged;
        };

        struct WorkspaceTabInfo
        {
            AssetHandle Handle = 0;
            std::string Name;
            std::string Title;
            const char* Kind = "";
            bool Dirty = false;
            Ref<NoxUI::UIElement> Root;
        };

        AssetEditorRegistry& GetRegistry() { return m_Registry; }
        void SetHooks(Hooks hooks) { m_Hooks = std::move(hooks); }

        bool HasEditorFor(AssetType type) const { return m_Registry.Find(type) != nullptr; }
        // Opens the asset's editor (as a full-workspace document tab if OpensAsWorkspaceTab(), else floating window),
        // or activates its existing tab/window.
        bool Open(AssetHandle handle);
        // Once a frame: editors whose window is gone end (unsaved edits dropped, said); the others update.
        void Update();

        // Top-level Unreal-style workspace document tabs (0 = 3D Scene workspace).
        std::vector<WorkspaceTabInfo> GetWorkspaceTabs() const;
        AssetHandle GetActiveWorkspaceTab() const { return m_ActiveWorkspaceTab; }
        void SetActiveWorkspaceTab(AssetHandle handle);
        void RequestCloseWorkspaceTab(AssetHandle handle);

        // UIDockSpace::CanClosePanel for the editors' windows: false keeps a window with unsaved edits open and asks.
        bool CanClosePanel(const std::string& title);
        bool IsEditorWindow(const std::string& title) const;
        // Every editor window closes now (the project changes, the layout is reset, the editor ends); asked about before.
        void CloseAll();

        // The open editor of the asset (null: none open).
        AssetEditor* Find(AssetHandle handle) const;
        bool AnyPreviewing() const;
        void EndPreviews();
        bool HasUnsaved() const;
        // "the graph UAL_Locomotion", one per editor with unsaved edits.
        std::vector<std::string> UnsavedNames() const;
        void SaveAll();
        void RevertAll();

    private:
        struct OpenEditor
        {
            std::unique_ptr<AssetEditor> Editor;
            std::string Title;
            Ref<NoxUI::UIElement> Root; // (its syncs are dropped before the editor goes: the window can show for one more frame)
            bool WorkspaceTab = false;
            bool LastDirty = false;
        };
        static void CloseWindow(const std::string& title);
        void CloseWorkspaceTabNow(AssetHandle handle);
        OpenEditor* FindByTitle(const std::string& title);
        void Say(NoxUI::UINotificationSeverity severity, std::string title, std::string message) const;

        AssetEditorRegistry m_Registry;
        Hooks m_Hooks;
        std::vector<OpenEditor> m_Open;
        AssetHandle m_ActiveWorkspaceTab = 0; // 0 = 3D Scene tab
    };
}

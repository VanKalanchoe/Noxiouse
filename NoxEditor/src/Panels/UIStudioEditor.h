#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include "Panels/AssetEditor.h"
#include "Panels/AssetWindowLayout.h"
#include <NoxUIEditor/UIEditorWorkspace.h>

namespace Nox
{
    class Scene;

    // First-class dockable / floating NoxStudio visual UI authoring tab inside NoxEditor.
    // Double-clicking any .nui asset in the Content Browser opens this full visual designer
    // (Canvas artboard, Hierarchy, Properties, VisualStates & Triggers, Keyframe Timeline,
    // MVVM Design-Time Data, CSS Stylesheets, Live Play preview, and .nuib v2 cooking).
    class UIStudioEditor final : public AssetEditor
    {
    public:
        struct Hooks
        {
            std::function<Ref<Scene>()> ActiveScene;
        };

        UIStudioEditor(AssetHandle docHandle, Hooks hooks);
        ~UIStudioEditor() override;

        AssetHandle GetHandle() const override { return m_Handle; }
        const std::string& GetName() const override { return m_Name; }
        const char* GetKind() const override { return "UI screen"; }
        std::string GetWindowTitle() const override { return "UI Studio: " + m_Name; }
        NoxUI::UIVec2 GetDefaultSize() const override { return { 1360.0f, 820.0f }; }
        bool OpensAsWorkspaceTab() const override { return true; }

        Ref<NoxUI::UIElement> BuildUI() override;
        void Update() override;
        bool IsDirty() const override { return m_Dirty; }
        void Save() override;
        bool RevertToDisk() override;

    private:
        void NotifySceneHotReload();

        AssetHandle m_Handle = 0;
        std::string m_Name;
        std::filesystem::path m_AbsolutePath;
        Hooks m_Hooks;
        bool m_Dirty = false;
        Ref<NoxUI::Editor::UIEditorWorkspace> m_Workspace;
        // The workspace's own dock space, its layout kept as the other asset windows' are (Saved/Layout/UIStudio.nlayout), with
        // a Window button at the bottom of its activity rail.
        std::unique_ptr<AssetWindowLayout> m_Layout;
    };
}

#include "Panels/UIStudioEditor.h"

#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/UI/Core/UILayer.h"
#include "NoxCore/UI/GameUIManager.h"
#include <NoxUI/Layout/UIDockSpace.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Widgets/UIButton.h>

namespace Nox
{
    UIStudioEditor::UIStudioEditor(AssetHandle docHandle, Hooks hooks)
        : m_Handle(docHandle)
        , m_Hooks(std::move(hooks))
    {
        if (Ref<Project> project = Project::GetActive())
        {
            if (auto assets = project->GetEditorAssetManager(); assets && assets->IsAssetHandleValid(m_Handle))
            {
                const AssetMetadata& meta = assets->GetMetadata(m_Handle);
                m_Name = meta.FilePath.stem().string();
                m_AbsolutePath = Project::GetActiveAssetDirectory() / meta.FilePath;
            }
        }
        if (m_Name.empty())
            m_Name = "UI Screen";
    }

    UIStudioEditor::~UIStudioEditor() = default;

    Ref<NoxUI::UIElement> UIStudioEditor::BuildUI()
    {
        NoxUI::UIContext* ctx = nullptr;
        if (UILayer* uiLayer = Application::Get().GetUILayer())
            ctx = &uiLayer->GetContext();

        NoxUI::Editor::UIEditorOptions opts{};
        opts.EmbeddedMode = true;
        opts.LoadDefaultTemplate = false;
        m_Workspace = NoxUI::CreateRef<NoxUI::Editor::UIEditorWorkspace>(ctx, opts);
        m_Workspace->WidthMode = NoxUI::UISizeMode::Fill;
        m_Workspace->HeightMode = NoxUI::UISizeMode::Fill;

        if (Project::GetActive())
            m_Workspace->SetProjectAssetRoot(Project::GetActiveAssetDirectory());

        m_Workspace->OnModified = [this]()
        {
            m_Dirty = true;
        };
        m_Workspace->OnDocumentSaved = [this](const std::filesystem::path&)
        {
            m_Dirty = false;
            NotifySceneHotReload();
        };

        if (!m_AbsolutePath.empty() && std::filesystem::exists(m_AbsolutePath))
            m_Workspace->LoadDocument(m_AbsolutePath);
        m_Dirty = false;

        if (m_Workspace->GetDockSpace())
        {
            m_Layout = std::make_unique<AssetWindowLayout>("UIStudio");
            NoxUI::Editor::UIEditorWorkspace* workspace = m_Workspace.get();
            m_Layout->Adopt(m_Workspace->GetDockSpace(), m_Workspace->GetDockPanelTitles(), [workspace]() { workspace->ResetDockLayout(); });
            if (const Ref<NoxUI::UIStackBox>& rail = m_Workspace->GetActivityRail())
            {
                // At the rail's foot: an icon (the rail is 42 wide); its menu as every asset window's Window button.
                auto filler = NoxUI::MakeUI<NoxUI::UIElement>();
                filler->HeightMode = NoxUI::UISizeMode::Fill;
                filler->HitTestMode = NoxUI::UIHitTestMode::None;
                rail->AddChild(filler);
                Ref<NoxUI::UIButton> window = m_Layout->MakeWindowButton();
                window->SetText("");
                window->Chevron = false;
                window->HAlign = NoxUI::UIAlignment::Center;
                rail->AddChild(window);
            }
        }
        return m_Workspace;
    }

    void UIStudioEditor::Update()
    {
        // UIEditorWorkspace updates itself via OnUpdate inside the UIContext tree.
        if (m_Layout)
            m_Layout->Update();
    }

    void UIStudioEditor::Save()
    {
        if (!m_Workspace || m_AbsolutePath.empty())
            return;
        if (m_Workspace->SaveDocument(m_AbsolutePath))
            m_Dirty = false;
    }

    bool UIStudioEditor::RevertToDisk()
    {
        if (!m_Workspace || m_AbsolutePath.empty() || !std::filesystem::exists(m_AbsolutePath))
            return false;
        const bool ok = m_Workspace->LoadDocument(m_AbsolutePath);
        if (ok)
            m_Dirty = false;
        return ok;
    }

    void UIStudioEditor::NotifySceneHotReload()
    {
        if (Ref<Project> project = Project::GetActive())
        {
            if (auto assets = project->GetEditorAssetManager(); assets && assets->IsAssetHandleValid(m_Handle))
                assets->ReimportAsset(m_Handle);
        }
        if (m_Hooks.ActiveScene)
        {
            if (Ref<Scene> scene = m_Hooks.ActiveScene())
                scene->GetGameUI().InvalidateAsset(m_Handle);
        }
    }
}

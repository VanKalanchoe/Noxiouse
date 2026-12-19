#include "MaterialEditor.h"

#include "Panels/AssetPreviewRenderer.h"
#include "Panels/LivePreviewImage.h"
#include "Panels/InspectorWidgets.h"
#include "Panels/MaterialEdits.h"
#include "Panels/PreviewScene.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Asset/Material.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Core/Input.h"
#include "NoxCore/UI/Core/UILayer.h"
#include "NoxCore/Project/Project.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UIImage.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIPropertyRows.h>
#include <NoxUI/Widgets/UIScrollView.h>
#include <NoxUI/Widgets/UISearchBar.h>

#include <SDL3/SDL_misc.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>

namespace Nox
{
    namespace
    {
        constexpr float kDefaultPitch = 22.0f;
        constexpr float kDefaultYaw = -35.0f;

        std::string Lower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            return text;
        }

        // A button of the toolbar (ToolButton) or of the preview's bar (ViewportBarButton): icon and text, or the icon alone.
        Ref<NoxUI::UIButton> MakeBarButton(const char* styleClass, const std::string& text, const char* icon, const std::string& tooltip,
                                           bool iconOnly, std::function<void()> onClick)
        {
            Ref<NoxUI::UIButton> button(new NoxUI::UIButton(text, std::move(onClick)));
            button->StyleClass = styleClass;
            button->Icon = icon;
            button->AutoIcon = false;
            button->IconReplacesText = iconOnly;
            button->Tooltip = tooltip;
            button->WidthMode = NoxUI::UISizeMode::Auto;
            button->HeightMode = NoxUI::UISizeMode::Auto;
            button->VAlign = NoxUI::UIAlignment::Center;
            return button;
        }

        // A row of buttons with the theme class's fill, padding and gap (ToolGroup, ViewportBar).
        Ref<NoxUI::UIStackBox> MakeBarGroup(const char* styleClass, std::vector<Ref<NoxUI::UIElement>> children)
        {
            auto group = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 2.0f);
            for (Ref<NoxUI::UIElement>& child : children)
                group->AddChild(std::move(child));
            group->StyleClass = styleClass;
            group->DrawBackground = true;
            group->PaddingFromStyle = true;
            group->WidthMode = NoxUI::UISizeMode::Auto;
            group->HeightMode = NoxUI::UISizeMode::Auto;
            group->VAlign = NoxUI::UIAlignment::Center;
            group->HitTestMode = NoxUI::UIHitTestMode::Self;
            return group;
        }

        Ref<NoxUI::UIElement> MakeFiller()
        {
            auto filler = NoxUI::MakeUI<NoxUI::UIElement>();
            filler->WidthMode = NoxUI::UISizeMode::Fill;
            filler->HitTestMode = NoxUI::UIHitTestMode::None;
            return filler;
        }
    }

    MaterialEditor::MaterialEditor(AssetHandle material)
        : m_Handle(material), m_Name(AssetDisplayName(material))
    {
        m_View.Pitch = kDefaultPitch;
        m_View.Yaw = kDefaultYaw;
        m_View.Scene = true; // (UE's Material Editor: the preview shape in the preview scene, on a floor, casting a shadow)
    }

    Ref<NoxUI::UIElement> MaterialEditor::BuildUI()
    {
        // Theme classes (style guide): MaterialEditorRoot (the page; a line under the toolbar), ToolStrip / ToolButton (the toolbar,
        // like the viewports' tool strip), MaterialPreview (the preview's backdrop), ViewportBarRow / ViewportBar / ViewportBarButton
        // (the bars over the preview, like a viewport's), InspectorHeader / InspectorSections / InspectorSection (as the Inspector);
        // the panels are docked (DockPanel, Tab: AssetWindowLayout).
        auto root = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        root->WidthMode = NoxUI::UISizeMode::Fill;
        root->HeightMode = NoxUI::UISizeMode::Fill;
        root->StyleClass = "MaterialEditorRoot";
        root->DrawBackground = true;
        root->PaddingFromStyle = true;
        root->ChildStyleVariant = "panel";

        // Toolbar: Save (lit while there is something to save), Revert; Find in Content Drawer; at the right Open Surface Graph
        // (only while the material has one).
        auto save = MakeBarButton("ToolButton", "Save", "lucide:save", "Save", false, [this]() { Save(); });
        m_SaveButton = save;
        auto revert = MakeBarButton("ToolButton", "Revert", "lucide:undo-2", "Drop the changes: the material as its file has it", false,
            [this]() { RevertToDisk(); });
        m_RevertButton = revert;
        auto find = MakeBarButton("ToolButton", "Find in Content Drawer", "lucide:folder-search", "Show this material in the Content Drawer",
            false, [this]() { RevealInContentDrawer(m_Handle); });
        auto graph = MakeBarButton("ToolButton", "Open Surface Graph", "lucide:workflow", "Open the material's surface graph (a Slang shader opens in your code editor)",
            false, [this]()
            {
                if (m_SurfaceGraph == 0)
                    return;
                const auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr;
                if (assets && assets->GetMetadata(m_SurfaceGraph).Type == AssetType::MaterialShader)
                {
                    const std::string url = "file:///" +
                        std::filesystem::absolute(Project::GetActiveAssetDirectory() / assets->GetMetadata(m_SurfaceGraph).FilePath).generic_string();
                    SDL_OpenURL(url.c_str());
                }
                else if (OpenAsset)
                    OpenAsset(m_SurfaceGraph);
            });
        graph->Visible = false;
        m_GraphButton = graph;

        auto toolbar = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
        toolbar->StyleClass = "ToolStrip";
        toolbar->DrawBackground = true;
        toolbar->PaddingFromStyle = true;
        toolbar->WidthMode = NoxUI::UISizeMode::Fill;
        toolbar->HeightMode = NoxUI::UISizeMode::Auto;
        toolbar->VAlign = NoxUI::UIAlignment::Center;
        toolbar->AddChild(MakeBarGroup("ToolGroup", { save, revert }));
        toolbar->AddChild(MakeBarGroup("ToolGroup", { find }));
        toolbar->AddChild(MakeFiller());
        toolbar->AddChild(MakeBarGroup("ToolGroup", { graph }));
        toolbar->AddChild(MakeBarGroup("ToolGroup", { m_Layout.MakeWindowButton() }));
        root->AddChild(toolbar);

        // The Viewport panel: the preview filling it, its bars over it (the shape; Preview Lights and Reset View), like a viewport's.
        auto stage = NoxUI::MakeUI<NoxUI::UIOverlayBox>();
        stage->StyleClass = "MaterialPreview";
        stage->DrawBackground = true;
        stage->WidthMode = NoxUI::UISizeMode::Fill;
        stage->HeightMode = NoxUI::UISizeMode::Fill;
        Ref<LivePreviewImage> preview(new LivePreviewImage(&m_View));
        preview->WidthMode = NoxUI::UISizeMode::Fill;
        preview->HeightMode = NoxUI::UISizeMode::Fill;
        m_Preview = preview;
        stage->AddChild(preview);

        const char* shapeIcons[] = { "lucide:circle", "lucide:box", "lucide:square" };
        const char* shapeNames[] = { "Sphere", "Box", "Plane" };
        const PrimitiveShape shapes[] = { PrimitiveShape::Sphere, PrimitiveShape::Cube, PrimitiveShape::Plane };
        std::vector<Ref<NoxUI::UIElement>> shapeButtons;
        for (int i = 0; i < 3; ++i)
        {
            m_ShapeButtons[i] = MakeBarButton("ViewportBarButton", shapeNames[i], shapeIcons[i], std::string("Show the material on a ") + Lower(shapeNames[i]),
                true, [this, shape = shapes[i]]() { SetShape(shape); });
            shapeButtons.push_back(m_ShapeButtons[i]);
        }
        // The preview's own lights (on) or the open scene's (off): AssetPreviewRenderer's PreviewLighting.
        m_LightsButton = MakeBarButton("ViewportBarButton", "Preview Lights", "lucide:sun",
            "Preview Lights: lit by the preview scene's light (Preview Scene Settings; L + drag turns it); off: by the open scene's lights", true, [this]()
        {
            m_View.Lighting.SceneLights = !m_View.Lighting.SceneLights;
            RefreshLightsButton();
        });
        auto reset = MakeBarButton("ViewportBarButton", "Reset View", "lucide:rotate-ccw", "Reset View: the first angle, distance and light", true, [this]()
        {
            m_View.Pitch = kDefaultPitch;
            m_View.Yaw = kDefaultYaw;
            m_View.Zoom = 1.0f;
            m_View.Lighting.LightYaw = 0.0f;
            m_View.Lighting.LightPitch = 0.0f;
        });
        auto bars = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
        bars->StyleClass = "ViewportBarRow";
        bars->PaddingFromStyle = true;
        bars->WidthMode = NoxUI::UISizeMode::Fill;
        bars->HeightMode = NoxUI::UISizeMode::Auto;
        bars->VAlign = NoxUI::UIAlignment::Start;
        bars->AddChild(MakeBarGroup("ViewportBar", std::move(shapeButtons)));
        bars->AddChild(MakeFiller());
        bars->AddChild(MakeBarGroup("ViewportBar", { m_LightsButton, reset }));
        stage->AddChild(bars);
        SetShape(m_View.Shape);
        RefreshLightsButton();

        // The Details panel: the filter and the sections, like the Inspector.
        auto details = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        details->StyleClass = "InspectorRoot";
        details->PaddingFromStyle = true;
        details->WidthMode = NoxUI::UISizeMode::Fill;
        details->HeightMode = NoxUI::UISizeMode::Fill;

        auto filter = NoxUI::MakeUI<NoxUI::UISearchBar>("Filter properties");
        filter->WidthMode = NoxUI::UISizeMode::Fill;
        filter->OnSearchChanged = [this](const std::string& text)
        {
            m_Filter = Lower(text);
            m_Rebuild = true;
        };
        Ref<NoxUI::UIElement> filterRef = filter;
        auto header = NoxUI::VStack(0.0f, { filterRef }).FillWidth().Get();
        header->StyleClass = "InspectorHeader";
        header->PaddingFromStyle = true;
        header->HeightMode = NoxUI::UISizeMode::Auto;
        details->AddChild(header);

        auto scroll = NoxUI::MakeUI<NoxUI::UIScrollView>();
        scroll->WidthMode = NoxUI::UISizeMode::Fill;
        scroll->HeightMode = NoxUI::UISizeMode::Fill;
        scroll->ChildSpacing = 0.0f;
        details->AddChild(scroll);

        m_Body = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        m_Body->StyleClass = "InspectorSections";
        m_Body->WidthMode = NoxUI::UISizeMode::Fill;
        m_Body->HeightMode = NoxUI::UISizeMode::Auto;
        scroll->AddChild(m_Body);

        // Viewport | Details, Preview Scene Settings a tab beside Details (Unreal's Material Editor has both beside its viewport).
        UILayer* uiLayer = Application::Get().GetUILayer();
        m_Layout.AddPanel("Viewport", stage, NoxUI::UIDockDropZone::Center, {}, 0.5f, "The live preview of the material");
        m_Layout.AddPanel("Details", details, NoxUI::UIDockDropZone::Right, "Viewport", 0.4f, "The material's properties");
        m_Layout.AddPanel("Preview Scene Settings", m_PreviewScene.BuildUI(uiLayer ? &uiLayer->GetContext() : nullptr),
                          NoxUI::UIDockDropZone::Center, "Details", 0.5f,
                          "The floor, light, environment and profile every asset window's preview shows (Unreal's panel of that name)");
        m_Layout.SetFrontByDefault("Details");
        root->AddChild(m_Layout.Build());

        m_Rebuild = true;
        Update();
        return root;
    }

    void MaterialEditor::SetShape(PrimitiveShape shape)
    {
        m_View.Shape = shape;
        const PrimitiveShape shapes[] = { PrimitiveShape::Sphere, PrimitiveShape::Cube, PrimitiveShape::Plane };
        for (int i = 0; i < 3; ++i)
            if (m_ShapeButtons[i])
                m_ShapeButtons[i]->StyleVariant = shapes[i] == shape ? "on" : "";
    }

    void MaterialEditor::RefreshLightsButton()
    {
        if (m_LightsButton)
            m_LightsButton->StyleVariant = m_View.Lighting.SceneLights ? "" : "on";
    }

    bool MaterialEditor::IsDirty() const { return MaterialEdits::IsUnsaved(m_Handle); }

    void MaterialEditor::Save()
    {
        if (!IsDirty())
            return;
        if (MaterialEdits::Save(m_Handle))
        {
            if (Notify)
                Notify({ NoxUI::UINotificationSeverity::Success, "Material saved", m_Name });
        }
        else if (Notify)
            Notify({ NoxUI::UINotificationSeverity::Error, "Material not saved", m_Name + " could not be written -- see the Output Log." });
    }

    bool MaterialEditor::RevertToDisk()
    {
        if (!IsDirty())
            return true;
        if (!MaterialEdits::Revert(m_Handle))
        {
            if (Notify)
                Notify({ NoxUI::UINotificationSeverity::Error, "Changes not discarded", m_Name + ": the file could not be read back. The edits stay." });
            return false;
        }
        m_Rebuild = true; // (the rows pointed at the values that were replaced)
        return true;
    }

    void MaterialEditor::Update()
    {
        if (!m_Body)
            return;
        const bool dirty = IsDirty();
        if (auto* save = static_cast<NoxUI::UIButton*>(m_SaveButton.get()))
            RefreshSaveButton(*save, dirty, m_Handle);
        if (m_RevertButton && m_RevertButton->IsEnabled() != dirty)
            m_RevertButton->SetEnabled(dirty);
        // (Not drawn while its Viewport panel is closed or behind another tab.)
        auto* preview = m_Layout.IsShown("Viewport") ? static_cast<NoxUI::UIImage*>(m_Preview.get()) : nullptr;
        if (preview)
        {
            // Drawn at the picture's size in pixels (the UI's scale included), so it stays sharp at any window size.
            const NoxUI::UIRect bounds = preview->GetBounds();
            const NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
            const float scale = ctx ? ctx->GetEffectiveUIScale() : 1.0f;
            const uint32_t width = static_cast<uint32_t>(std::max(bounds.Width() * scale, 0.0f));
            const uint32_t height = static_cast<uint32_t>(std::max(bounds.Height() * scale, 0.0f));
            Texture2D* image = width >= 16 && height >= 16 ? AssetPreviewRenderer::Get().GetLivePreview(m_Handle, width, height, m_View) : nullptr;
            preview->TextureId = image ? image->GetDescriptorIndexSlot() : ~0u;
        }
        if (const Ref<Project> proj = Project::GetActive())
        {
            const std::string& style = proj->GetConfig().RenderingStyle;
            if (style != m_LastRenderingStyle)
            {
                m_LastRenderingStyle = style;
                m_Rebuild = true;
            }
        }
        m_Layout.Update();
        if (m_Layout.IsOpen("Preview Scene Settings"))
            m_PreviewScene.Update();
        if (!m_Rebuild)
            return; // (the rows follow the material themselves: UIElement::OnSync)
        RebuildSections();
    }

    void MaterialEditor::RebuildSections()
    {
        m_Body->ClearChildren();
        Ref<Material> material = AssetManager::GetAsset<Material>(m_Handle);
        if (!material)
        {
            // (Still loading: built again next frame.)
            auto loading = NoxUI::Label("Loading material");
            loading->StyleClass = "InspectorNote";
            m_Body->AddChild(loading);
            return;
        }
        m_Rebuild = false;
        MaterialData& data = material->GetData();

        // The graph Open Surface Graph opens (a material graph, else a hand-written Slang shader).
        m_SurfaceGraph = 0;
        if (const auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr; assets && !data.SurfaceGraph.empty())
        {
            m_SurfaceGraph = assets->FindHandleByPath(data.SurfaceGraph, AssetType::MaterialGraph);
            if (m_SurfaceGraph == 0)
                m_SurfaceGraph = assets->FindHandleByPath(data.SurfaceGraph, AssetType::MaterialShader);
        }
        if (m_GraphButton)
            m_GraphButton->Visible = m_SurfaceGraph != 0;

        // The sections, in their order (DetailsSections, shared with the Inspector); a section whose title matches the filter shows
        // all its rows. While filtering, every section is open and the empty ones are left out.
        UILayer* uiLayer = Application::Get().GetUILayer();
        NoxUI::UIContext* context = uiLayer ? &uiLayer->GetContext() : nullptr;
        DetailsSections sections(m_Body, context, m_ExpandedSections, "MatSection_", m_Filter);
        for (const DetailsSections::Info& info : MaterialDetailsSections())
            sections.Add(info);

        InspectorCardBuilder unused{ m_Body, {}, context };
        MaterialPropertiesCallbacks callbacks;
        callbacks.OpenAsset = [this](AssetHandle child) { if (OpenAsset) OpenAsset(child); };
        callbacks.RequestRebuild = [this]() { m_Rebuild = true; };
        callbacks.Section = [&sections](const std::string& title) { return sections.Builder(title); };
        PopulateMaterialPropertiesUI(m_Handle, data, unused, m_ExpandedSections, callbacks);
        sections.Finish();
    }
}

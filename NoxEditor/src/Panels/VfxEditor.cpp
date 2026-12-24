#include "Panels/VfxEditor.h"

#include <algorithm>
#include <cstdio>

#include "Panels/InspectorWidgets.h"
#include "Panels/PanelChrome.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/UI/Core/UILayer.h"

#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Widgets/UIBadge.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UICheckBox.h>
#include <NoxUI/Widgets/UIColorPicker.h>
#include <NoxUI/Widgets/UICurveEditor.h>
#include <NoxUI/Widgets/UIDragScalar.h>
#include <NoxUI/Widgets/UIDropdown.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIPropertyRows.h>
#include <NoxUI/Widgets/UIScrollView.h>
#include <NoxUI/Layout/UIWrapBox.h>
#include <NoxUI/Widgets/UITextInput.h>
#include <NoxUI/Widgets/UITimeline.h>
#include <NoxUI/Widgets/UIVectorEdit.h>

namespace Nox
{
    namespace
    {
        const char* LayerTypeName(VfxLayerType t)
        {
            switch (t)
            {
            case VfxLayerType::Particles:  return "Particles";
            case VfxLayerType::Trail:      return "Trail";
            case VfxLayerType::Beam:       return "Beam";
            case VfxLayerType::Decal:      return "Decal";
            case VfxLayerType::Distortion: return "Distortion";
            case VfxLayerType::Volume:     return "Volume";
            case VfxLayerType::LocalFog:   return "LocalFog";
            case VfxLayerType::PointLight: return "Light";
            }
            return "Layer";
        }

        NoxUI::UIColor LayerTypeColor(VfxLayerType t)
        {
            switch (t)
            {
            case VfxLayerType::Particles:  return { 1.00f, 0.52f, 0.24f, 1.0f };
            case VfxLayerType::Trail:      return { 0.28f, 0.84f, 0.92f, 1.0f };
            case VfxLayerType::Beam:       return { 0.42f, 0.72f, 1.00f, 1.0f };
            case VfxLayerType::Decal:      return { 0.52f, 0.86f, 0.42f, 1.0f };
            case VfxLayerType::Distortion: return { 0.94f, 0.44f, 0.78f, 1.0f };
            case VfxLayerType::Volume:     return { 0.74f, 0.48f, 0.98f, 1.0f };
            case VfxLayerType::LocalFog:   return { 0.46f, 0.76f, 0.96f, 1.0f };
            case VfxLayerType::PointLight: return { 1.00f, 0.84f, 0.30f, 1.0f };
            }
            return { 0.7f, 0.7f, 0.75f, 1.0f };
        }

        void AddPropRow(const Ref<NoxUI::UIStackBox>& parent, const std::string& label, const Ref<NoxUI::UIElement>& control)
        {
            // The Inspector's property rows: the label column and the row height from the theme (PropertyRow), in a card's body.
            control->WidthMode = NoxUI::UISizeMode::Fill;
            NoxUI::UIPropertyRows(parent, nullptr).Row(label, control);
        }

        void AddFloatRow(const Ref<NoxUI::UIStackBox>& parent, const std::string& label, float* value,
                         float speed, float minVal, float maxVal, std::function<void()> onChange)
        {
            auto drag = NoxUI::MakeUI<NoxUI::UIDragScalar>(*value, speed);
            drag->Min = minVal;
            drag->Max = maxVal;
            drag->OnChanged = [value, onChange](float v) { *value = v; if (onChange) onChange(); };
            AddPropRow(parent, label, drag);
        }

        void AddBoolRow(const Ref<NoxUI::UIStackBox>& parent, const std::string& label, bool* value,
                        std::function<void()> onChange)
        {
            auto box = NoxUI::MakeUI<NoxUI::UICheckBox>("", *value);
            box->OnChanged = [value, onChange](bool v) { *value = v; if (onChange) onChange(); };
            AddPropRow(parent, label, box);
        }

        void AddVec3Row(const Ref<NoxUI::UIStackBox>& parent, const std::string& label, glm::vec3* value,
                        float speed, std::function<void()> onChange)
        {
            auto edit = NoxUI::MakeUI<NoxUI::UIVectorEdit>(3, glm::vec4(*value, 0.0f), speed);
            edit->OnChanged = [value, onChange](const glm::vec4& v) { *value = glm::vec3(v); if (onChange) onChange(); };
            AddPropRow(parent, label, edit);
        }

        void AddColor4Row(const Ref<NoxUI::UIStackBox>& parent, const std::string& label, glm::vec4* value,
                          std::function<void()> onChange)
        {
            auto picker = NoxUI::MakeUI<NoxUI::UIColorPicker>(*value);
            picker->StyleClasses = { "VfxColorPicker" }; // (its height)
            picker->OnColorChanged = [value, onChange](const NoxUI::UIColor& c)
            {
                *value = { c.r, c.g, c.b, c.a };
                if (onChange) onChange();
            };
            AddPropRow(parent, label, picker);
        }

        void AddColor3Row(const Ref<NoxUI::UIStackBox>& parent, const std::string& label, glm::vec3* value,
                          std::function<void()> onChange)
        {
            auto picker = NoxUI::MakeUI<NoxUI::UIColorPicker>(NoxUI::UIColor{ value->r, value->g, value->b, 1.0f });
            picker->ShowAlpha = false;
            picker->StyleClasses = { "VfxColorPicker" }; // (its height)
            picker->OnColorChanged = [value, onChange](const NoxUI::UIColor& c)
            {
                *value = { c.r, c.g, c.b };
                if (onChange) onChange();
            };
            AddPropRow(parent, label, picker);
        }
    }

    VfxEditor::VfxEditor(AssetHandle vfxHandle, Hooks hooks)
        : m_Handle(vfxHandle)
        , m_Name(AssetDisplayName(vfxHandle))
        , m_Hooks(std::move(hooks))
        , m_LastTick(std::chrono::steady_clock::now())
    {
        // Trigger synchronous load if not already in memory.
        AssetManager::GetAsset<VfxAsset>(m_Handle);
    }

    VfxEditor::~VfxEditor() = default;

    VfxAsset* VfxEditor::GetAsset() const
    {
        return const_cast<VfxAsset*>(AssetManager::FindLoadedAsset<VfxAsset>(m_Handle));
    }

    void VfxEditor::MarkDirty(bool restartPreview)
    {
        m_Dirty = true;
        SyncScenePreview(restartPreview);
        SyncTimelineMarkers();
    }

    void VfxEditor::SyncScenePreview(bool restart, float* scrubTime)
    {
        if (!m_Hooks.ActiveScene)
            return;
        Ref<Scene> scene = m_Hooks.ActiveScene();
        if (!scene)
            return;
        auto view = scene->GetRegistry().view<VfxComponent>();
        for (auto entity : view)
        {
            auto& comp = view.get<VfxComponent>(entity);
            if (comp.Vfx != m_Handle)
                continue;
            comp.Playing = m_Playing;
            if (restart)
                comp.Runtime.NeedsRestart = true;
            if (scrubTime)
                comp.Runtime.Time = *scrubTime;
        }
    }

    void VfxEditor::Save()
    {
        VfxAsset* asset = GetAsset();
        if (!asset)
            return;
        std::filesystem::path savePath = asset->FilePath;
        if (savePath.empty() && Project::GetActive())
        {
            if (auto mgr = Project::GetActive()->GetEditorAssetManager())
            {
                const AssetMetadata& meta = mgr->GetMetadata(m_Handle);
                if (!meta.FilePath.empty())
                    savePath = Project::GetAssetFileSystemPath(meta.FilePath);
            }
        }
        if (savePath.empty() || !asset->Save(savePath))
        {
            if (Notify)
                Notify({ NoxUI::UINotificationSeverity::Error, "Save failed", "Could not write .nvfx file." });
            return;
        }
        asset->FilePath = savePath;
        m_Dirty = false;
        if (Notify)
            Notify({ NoxUI::UINotificationSeverity::Success, "VFX saved", savePath.filename().string() });
    }

    bool VfxEditor::RevertToDisk()
    {
        VfxAsset* asset = GetAsset();
        if (!asset || asset->FilePath.empty())
            return false;
        if (!asset->Load(asset->FilePath))
            return false;
        m_Dirty = false;
        m_SelectedLayer = asset->Layers.empty() ? -1 : 0;
        RebuildLeftPane();
        RebuildDetailsPane();
        SyncScenePreview(true);
        return true;
    }

    void VfxEditor::SyncTimelineMarkers()
    {
        VfxAsset* asset = GetAsset();
        if (!asset || !m_Timeline)
            return;
        m_Timeline->SetDuration(std::max(asset->Duration, 0.5f));
        std::vector<float> markers;
        markers.reserve(asset->Layers.size());
        for (const auto& layer : asset->Layers)
            markers.push_back(layer.StartDelay);
        m_Timeline->SetKeyframes(std::move(markers));
    }

    Ref<NoxUI::UIElement> VfxEditor::BuildUI()
    {
        // Theme classes (style guide): EditorRoot (padding, gap), FieldRow (the toolbar), the panels docked (AssetWindowLayout),
        // EditorSection (a list's title), VfxColorPicker / VfxCurve (their heights); controls are the panel height (34).
        auto root = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        root->StyleClass = "EditorRoot"; // (theme: the page colour, padding and gap; panel-height controls)
        root->DrawBackground = true;
        root->PaddingFromStyle = true;
        root->ChildStyleVariant = "panel";
        root->WidthMode = NoxUI::UISizeMode::Fill;
        root->HeightMode = NoxUI::UISizeMode::Fill;

        // 1. Top Toolbar
        auto toolbar = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
        toolbar->StyleClass = "FieldRow";
        toolbar->VAlign = NoxUI::UIAlignment::Center;
        toolbar->WidthMode = NoxUI::UISizeMode::Fill;

        // Save (lit while unsaved; the tab names the asset, a toast says it was saved), Revert, the presets, the preview.
        auto saveBtn = NoxUI::Button("Save", [this]() { Save(); });
        m_SaveButton = saveBtn;
        toolbar->AddChild(saveBtn);

        auto revertBtn = NoxUI::Button("Revert", [this]()
        {
            if (!m_Dirty)
                return;
            const bool reverted = RevertToDisk();
            if (Notify)
                Notify(reverted ? NoxUI::UINotification{ NoxUI::UINotificationSeverity::Info, "VFX reverted", "Back to the saved file." }
                                : NoxUI::UINotification{ NoxUI::UINotificationSeverity::Error, "Not reverted", "The file could not be read back. The edits stay." });
        });
        revertBtn->Tooltip = "Drop the unsaved edits: the asset as its file has it";
        toolbar->AddChild(revertBtn);

        auto presetsLabel = NoxUI::Label("Presets").VAlign(NoxUI::UIAlignment::Center).Get();
        presetsLabel->StyleClass = "ToolbarGroupLabel"; // (muted, set apart from the buttons before it)
        presetsLabel->PaddingFromStyle = true;
        toolbar->AddChild(presetsLabel);
        for (const char* preset : { "Teleport", "Fireball", "Lightning" })
        {
            auto pBtn = NoxUI::Button(preset, [this, name = std::string(preset)]()
            {
                if (VfxAsset* a = GetAsset())
                {
                    a->LoadPreset(name);
                    m_SelectedLayer = a->Layers.empty() ? -1 : 0;
                    MarkDirty(true);
                    RebuildLeftPane();
                    RebuildDetailsPane();
                }
            });
            pBtn->AutoIcon = false; // a preset name, not an action
            toolbar->AddChild(pBtn);
        }

        auto playBtn = NoxUI::Button("Play / Pause", [this]()
        {
            m_Playing = !m_Playing;
            SyncScenePreview(false);
        });
        toolbar->AddChild(playBtn);

        auto restartBtn = NoxUI::Button("Restart", [this]()
        {
            m_Playing = true;
            m_Playhead = 0.0f;
            SyncScenePreview(true);
        });
        toolbar->AddChild(restartBtn);
        toolbar->AddChild(PanelChrome::Filler());
        toolbar->AddChild(m_Layout.MakeWindowButton());


        root->AddChild(toolbar);

        // 2. The panels, docked: Layers over Parameters at the left, the selected layer's Details (drag a tab to move it, its X
        // closes it, the toolbar's Window button brings it back).
        auto listPanel = []()
        {
            auto scroll = NoxUI::MakeUI<NoxUI::UIScrollView>();
            scroll->WidthMode = NoxUI::UISizeMode::Fill;
            scroll->HeightMode = NoxUI::UISizeMode::Fill;
            auto column = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
            column->StyleClass = "PanelColumn";
            column->PaddingFromStyle = true;
            column->WidthMode = NoxUI::UISizeMode::Fill;
            scroll->AddChild(column);
            return std::make_pair(scroll, column);
        };

        auto [layersScroll, layersCol] = listPanel();
        // The "add a layer" buttons wrap onto as many lines as the panel needs.
        Ref<NoxUI::UIWrapBox> addRow(new NoxUI::UIWrapBox());
        addRow->StyleClass = "FieldWrap";
        addRow->WidthMode = NoxUI::UISizeMode::Fill;
        for (int lt = 0; lt < 8; ++lt)
        {
            const auto type = static_cast<VfxLayerType>(lt);
            auto addBtn = NoxUI::Button(std::string(LayerTypeName(type)), [this, type]()
            {
                if (VfxAsset* a = GetAsset())
                {
                    VfxLayer nl{};
                    nl.Name = std::string(LayerTypeName(type)) + " " + std::to_string(a->Layers.size() + 1);
                    nl.Type = type;
                    nl.Enabled = true;
                    a->Layers.push_back(std::move(nl));
                    m_SelectedLayer = static_cast<int>(a->Layers.size()) - 1;
                    MarkDirty(true);
                    RebuildLeftPane();
                    RebuildDetailsPane();
                }
            });
            addBtn->Icon = "lucide:plus";
            addBtn->Tooltip = "Add a " + std::string(LayerTypeName(type)) + " layer";
            addRow->AddChild(addBtn);
        }
        layersCol->AddChild(addRow);
        m_LayersBox = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        m_LayersBox->StyleClass = "PanelColumn";
        m_LayersBox->WidthMode = NoxUI::UISizeMode::Fill;
        layersCol->AddChild(m_LayersBox);

        auto [paramsScroll, paramsCol] = listPanel();
        Ref<NoxUI::UIWrapBox> paramAddRow(new NoxUI::UIWrapBox());
        paramAddRow->StyleClass = "FieldWrap";
        paramAddRow->WidthMode = NoxUI::UISizeMode::Fill;
        for (int pt = 0; pt < 3; ++pt)
        {
            static const char* pNames[] = { "Float", "Vec3", "Color" };
            auto pBtn = NoxUI::Button(pNames[pt], [this, pt]()
            {
                if (VfxAsset* a = GetAsset())
                {
                    VfxParameter p{};
                    p.Name = "Param" + std::to_string(a->Parameters.size() + 1);
                    p.Type = static_cast<VfxParamType>(pt);
                    a->Parameters.push_back(std::move(p));
                    MarkDirty(false);
                    RebuildLeftPane();
                }
            });
            pBtn->Icon = "lucide:plus"; // adds a parameter of this type
            pBtn->Tooltip = std::string("Add a ") + pNames[pt] + " parameter";
            paramAddRow->AddChild(pBtn);
        }
        paramsCol->AddChild(paramAddRow);
        m_ParamsBox = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        m_ParamsBox->StyleClass = "PanelColumn";
        m_ParamsBox->WidthMode = NoxUI::UISizeMode::Fill;
        paramsCol->AddChild(m_ParamsBox);

        // The selected layer's settings in cards, as the Inspector's components (theme classes Card, CardBody, PropertyRow).
        auto rightScroll = NoxUI::MakeUI<NoxUI::UIScrollView>();
        rightScroll->WidthMode = NoxUI::UISizeMode::Fill;
        rightScroll->HeightMode = NoxUI::UISizeMode::Fill;
        m_DetailsBox = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        m_DetailsBox->StyleClass = "CardList";
        m_DetailsBox->WidthMode = NoxUI::UISizeMode::Fill;
        rightScroll->AddChild(m_DetailsBox);

        m_Layout.AddPanel("Details", rightScroll, NoxUI::UIDockDropZone::Center, {}, 0.5f, "The selected layer's settings and curves");
        m_Layout.AddPanel("Layers", layersScroll, NoxUI::UIDockDropZone::Left, "Details", 0.32f, "The effect's layers: add, pick, reorder");
        m_Layout.AddPanel("Parameters", paramsScroll, NoxUI::UIDockDropZone::Bottom, "Layers", 0.4f, "The effect's parameters (set per entity)");
        auto dock = m_Layout.Build();
        dock->WidthMode = NoxUI::UISizeMode::Fill;
        dock->HeightMode = NoxUI::UISizeMode::Fill;
        dock->FlexWeight = 1.0f;
        root->AddChild(dock);

        // 3. Bottom Timeline Scrubber Bar
        auto timeBar = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
        timeBar->StyleClass = "FieldRow";
        timeBar->VAlign = NoxUI::UIAlignment::Center;
        timeBar->WidthMode = NoxUI::UISizeMode::Fill;

        m_TimeLabel = NoxUI::Label("0.00s").Get();
        m_TimeLabel->StyleClass = "TimeReadout"; // (a fixed width, so the timeline does not move as the digits change)
        m_TimeLabel->VAlign = NoxUI::UIAlignment::Center;
        timeBar->AddChild(m_TimeLabel);

        const float initDur = GetAsset() ? std::max(GetAsset()->Duration, 0.5f) : 4.0f;
        m_Timeline = NoxUI::MakeUI<NoxUI::UITimeline>(initDur, 0.0f);
        m_Timeline->WidthMode = NoxUI::UISizeMode::Fill;
        m_Timeline->FlexWeight = 1.0f;
        m_Timeline->OnScrub = [this](float t)
        {
            m_Playhead = t;
            SyncScenePreview(false, &t);
        };
        timeBar->AddChild(m_Timeline);
        root->AddChild(timeBar);

        RebuildLeftPane();
        RebuildDetailsPane();
        SyncTimelineMarkers();
        return root;
    }

    void VfxEditor::RebuildLeftPane()
    {
        VfxAsset* asset = GetAsset();
        if (!asset || !m_LayersBox || !m_ParamsBox)
            return;

        m_LayersBox->ClearChildren();
        for (size_t i = 0; i < asset->Layers.size(); ++i)
        {
            VfxLayer& layer = asset->Layers[i];
            const bool selected = static_cast<int>(i) == m_SelectedLayer;

            auto row = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
            row->StyleClass = "FieldRow";
            row->VAlign = NoxUI::UIAlignment::Center;
            row->WidthMode = NoxUI::UISizeMode::Fill;

            auto enBox = NoxUI::MakeUI<NoxUI::UICheckBox>("", layer.Enabled);
            enBox->OnChanged = [this, &layer](bool v) { layer.Enabled = v; MarkDirty(false); };
            row->AddChild(enBox);

            auto badge = NoxUI::MakeUI<NoxUI::UIBadge>(LayerTypeName(layer.Type), LayerTypeColor(layer.Type));
            row->AddChild(badge);

            auto selBtn = NoxUI::Button(layer.Name, [this, i]()
            {
                m_SelectedLayer = static_cast<int>(i);
                RebuildLeftPane();
                RebuildDetailsPane();
            });
            selBtn->AutoIcon = false; // a layer name, not an action
            selBtn->WidthMode = NoxUI::UISizeMode::Fill;
            selBtn->FlexWeight = 1.0f;
            selBtn->StyleVariant = selected ? "on" : ""; // (the picked layer: the theme's "on" tone)
            row->AddChild(selBtn);

            auto dupBtn = NoxUI::Button("+", [this, asset, i]()
            {
                VfxLayer copy = asset->Layers[i];
                copy.Name += " Copy";
                asset->Layers.insert(asset->Layers.begin() + static_cast<ptrdiff_t>(i + 1), std::move(copy));
                m_SelectedLayer = static_cast<int>(i + 1);
                MarkDirty(true);
                RebuildLeftPane();
                RebuildDetailsPane();
            });
            dupBtn->Icon = "lucide:copy"; // duplicates the layer
            dupBtn->IconReplacesText = true;
            dupBtn->StyleClasses = { "RowIcon" }; // (a square button of the row's height)
            dupBtn->Tooltip = "Duplicate the layer";
            row->AddChild(dupBtn);

            auto delBtn = NoxUI::Button("x", [this, asset, i]()
            {
                asset->Layers.erase(asset->Layers.begin() + static_cast<ptrdiff_t>(i));
                if (m_SelectedLayer >= static_cast<int>(asset->Layers.size()))
                    m_SelectedLayer = static_cast<int>(asset->Layers.size()) - 1;
                MarkDirty(true);
                RebuildLeftPane();
                RebuildDetailsPane();
            });
            delBtn->Icon = "lucide:trash-2";
            delBtn->IconReplacesText = true;
            delBtn->StyleClasses = { "RowIcon" }; // (a square button of the row's height)
            delBtn->Tooltip = "Delete the layer";
            row->AddChild(delBtn);

            m_LayersBox->AddChild(row);
        }

        // Parameters Blackboard
        m_ParamsBox->ClearChildren();
        for (size_t i = 0; i < asset->Parameters.size(); ++i)
        {
            VfxParameter& p = asset->Parameters[i];
            auto row = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
            row->StyleClass = "FieldRow";
            row->WidthMode = NoxUI::UISizeMode::Fill;

            auto nameIn = NoxUI::MakeUI<NoxUI::UITextInput>(p.Name, "Name");
            nameIn->WidthMode = NoxUI::UISizeMode::Auto;
            nameIn->StyleClasses = { "FieldNarrow" }; // (its width)
            nameIn->OnChanged = [this, &p](const std::string& s) { p.Name = s; MarkDirty(false); };
            row->AddChild(nameIn);

            if (p.Type == VfxParamType::Float)
            {
                auto val = NoxUI::MakeUI<NoxUI::UIDragScalar>(p.FloatValue, 0.05f);
                val->Min = -1000.0f;
                val->Max = 1000.0f;
                val->WidthMode = NoxUI::UISizeMode::Fill;
                val->FlexWeight = 1.0f;
                val->OnChanged = [this, &p](float v) { p.FloatValue = v; MarkDirty(false); };
                row->AddChild(val);
            }
            else if (p.Type == VfxParamType::Color)
            {
                auto col = NoxUI::MakeUI<NoxUI::UIColorPicker>(p.ColorValue);
                col->WidthMode = NoxUI::UISizeMode::Fill;
                col->StyleClasses = { "VfxColorPicker" }; // (its height)
                col->FlexWeight = 1.0f;
                col->OnColorChanged = [this, &p](const NoxUI::UIColor& c) { p.ColorValue = { c.r, c.g, c.b, c.a }; MarkDirty(false); };
                row->AddChild(col);
            }
            else
            {
                auto vec = NoxUI::MakeUI<NoxUI::UIVectorEdit>(3, glm::vec4(p.Vec3Value, 0.0f), 0.05f);
                vec->WidthMode = NoxUI::UISizeMode::Fill;
                vec->FlexWeight = 1.0f;
                vec->OnChanged = [this, &p](const glm::vec4& v) { p.Vec3Value = glm::vec3(v); MarkDirty(false); };
                row->AddChild(vec);
            }

            auto delBtn = NoxUI::Button("x", [this, asset, i]()
            {
                asset->Parameters.erase(asset->Parameters.begin() + static_cast<ptrdiff_t>(i));
                MarkDirty(false);
                RebuildLeftPane();
            });
            delBtn->Icon = "lucide:trash-2";
            delBtn->IconReplacesText = true;
            delBtn->StyleClasses = { "RowIcon" }; // (a square button of the row's height)
            delBtn->Tooltip = "Delete the parameter";
            row->AddChild(delBtn);
            m_ParamsBox->AddChild(row);
        }
    }

    void VfxEditor::RebuildDetailsPane()
    {
        VfxAsset* asset = GetAsset();
        if (!asset || !m_DetailsBox)
            return;

        m_DetailsBox->ClearChildren();
        // One card per group of settings, open (theme classes Card, CardHeader, CardBody); rows go into the latest card's body.
        Ref<NoxUI::UIStackBox> body;
        auto section = [this](const std::string& title)
        {
            NoxUI::UICollapsibleCard card = NoxUI::UICollapsibleCard::Create(title, true);
            m_DetailsBox->AddChild(card.Card);
            return card.Body;
        };

        body = section("System");
        auto dirty = [this]() { MarkDirty(false); };
        auto dirtyRestart = [this]() { MarkDirty(true); };
        AddFloatRow(body, "Duration (s)", &asset->Duration, 0.1f, 0.1f, 120.0f, dirty);
        AddBoolRow(body, "Looping", &asset->Looping, dirty);

        if (m_SelectedLayer < 0 || m_SelectedLayer >= static_cast<int>(asset->Layers.size()))
        {
            auto none = NoxUI::Label("No layer selected").Get();
            none->StyleClass = "InspectorNote";
            m_DetailsBox->AddChild(none);
            return;
        }

        VfxLayer& layer = asset->Layers[static_cast<size_t>(m_SelectedLayer)];
        body = section(std::string("Layer (") + LayerTypeName(layer.Type) + ")");

        auto nameInput = NoxUI::MakeUI<NoxUI::UITextInput>(layer.Name, "Layer Name");
        nameInput->OnChanged = [this, &layer](const std::string& s) { layer.Name = s; MarkDirty(false); RebuildLeftPane(); };
        AddPropRow(body, "Layer Name", nameInput);
        AddBoolRow(body, "Enabled", &layer.Enabled, dirty);
        AddVec3Row(body, "Local Offset (m)", &layer.LocalOffset, 0.05f, dirty);
        AddVec3Row(body, "Local Rotation (deg)", &layer.LocalRotation, 0.5f, dirty);
        AddFloatRow(body, "Start Delay (s)", &layer.StartDelay, 0.05f, 0.0f, 60.0f, dirty);
        AddFloatRow(body, "Layer Duration (s)", &layer.Duration, 0.05f, 0.0f, 60.0f, dirty);

        if (layer.Type != VfxLayerType::Particles) // (particles have their own groups)
            body = section(LayerTypeName(layer.Type));
        switch (layer.Type)
        {
        case VfxLayerType::Particles:
        {
            auto& p = layer.Particle;
            UILayer* uiLayer = Application::Get().GetUILayer();
            NoxUI::UIContext* uiContext = uiLayer ? &uiLayer->GetContext() : nullptr;
            body = section("Spawn & Lifetime");
            AddBoolRow(body, "GPU Simulated", &p.GpuSimulated, dirtyRestart);
            AddFloatRow(body, "Spawn Rate (/s)", &p.SpawnRate, 5.0f, 0.0f, 100000.0f, dirty);
            {
                InspectorCardBuilder rows{ body, {}, uiContext };
                rows.AddUInt32("Burst", &p.Burst, 0, 100000, dirtyRestart, "Particles spawned at once when a loop starts.");
                rows.AddUInt32("Max Particles", &p.MaxParticles, 64, 250000, dirtyRestart);
                rows.AddEnum("Shape", { "Point", "Sphere", "Box", "Cone", "Mesh Surface" }, static_cast<int>(p.Shape),
                    [&p, dirtyRestart](int i) { p.Shape = static_cast<ParticleShape>(i); dirtyRestart(); });
            }
            AddFloatRow(body, "Lifetime Min (s)", &p.LifetimeMin, 0.05f, 0.02f, 30.0f, dirty);
            AddFloatRow(body, "Lifetime Max (s)", &p.LifetimeMax, 0.05f, 0.02f, 30.0f, dirty);
            AddVec3Row(body, "Shape Size (m)", &p.ShapeSize, 0.05f, dirty);
            AddFloatRow(body, "Cone Angle (deg)", &p.ConeAngle, 0.5f, 0.0f, 90.0f, dirty);
            AddVec3Row(body, "Velocity (m/s)", &p.Velocity, 0.05f, dirty);
            AddVec3Row(body, "Velocity Random", &p.VelocityRandom, 0.05f, dirty);
            AddFloatRow(body, "Gravity", &p.Gravity, 0.05f, -10.0f, 10.0f, dirty);
            AddFloatRow(body, "Drag", &p.Drag, 0.05f, 0.0f, 20.0f, dirty);

            body = section("Appearance");
            AddFloatRow(body, "Size Start (m)", &p.SizeStart, 0.01f, 0.001f, 10.0f, dirty);
            AddFloatRow(body, "Size End (m)", &p.SizeEnd, 0.01f, 0.0f, 10.0f, dirty);
            AddFloatRow(body, "HDR Intensity", &p.Intensity, 0.1f, 0.0f, 50.0f, dirty);
            AddColor4Row(body, "Color Start", &p.ColorStart, dirty);
            AddColor4Row(body, "Color End", &p.ColorEnd, dirty);
            {
                InspectorCardBuilder rows{ body, {}, uiContext };
                rows.AddSlider("Size Random", &p.SizeRandom, 0.0f, 1.0f, dirty, "Each particle is bigger or smaller by up to this fraction.");
                rows.AddFloat("Spin Min (deg/s)", &p.SpinMin, 1.0f, -3600.0f, 3600.0f, "{:.0f}", dirty);
                rows.AddFloat("Spin Max (deg/s)", &p.SpinMax, 1.0f, -3600.0f, 3600.0f, "{:.0f}", dirty);
                rows.AddEnum("Blend", { "Additive", "Alpha" }, static_cast<int>(p.Blend), [&p, dirty](int i) { p.Blend = static_cast<ParticleBlend>(i); dirty(); });
                rows.AddBool("Lit", &p.Lit, dirty, "Shaded by the scene's lights; off: it glows by itself.");
                rows.AddBool("Soft Particles", &p.SoftParticles, dirty, "Fades out where it meets geometry instead of cutting into it.");
                rows.AddBool("Align To Velocity", &p.AlignToVelocity, dirty, "The sprite's up lies along the way it flies (no spin then); a mesh particle points that way.");
                rows.AddFloat("Velocity Stretch", &p.VelocityStretch, 0.01f, 0.0f, 10.0f, "{:.2f}", dirty, "Sprites along their flight get longer by this fraction per meter a second: sparks, rain.");

                rows.Body = section("Texture & Flipbook");
                rows.AddAssetSlot("Texture", p.Texture, { AssetType::Texture2D }, [&p, dirty](AssetHandle h) { p.Texture = h; dirty(); }, "Soft Dot");
                rows.AddUInt32("Flipbook Columns", &p.FlipbookColumns, 1, 64, dirty, "How many pictures the sheet has beside each other. 1 x 1: the whole texture.");
                rows.AddUInt32("Flipbook Rows", &p.FlipbookRows, 1, 64, dirty, "How many pictures the sheet has below each other. They play left to right, top to bottom.");
                rows.AddFloat("Flipbook Frame Rate", &p.FlipbookFPS, 0.5f, 0.0f, 240.0f, "{:.1f}", dirty, "Pictures per second, looping, each particle from a picture of its own. 0: the whole sheet once over each particle's life.");
                rows.AddBool("Blend Frames", &p.FlipbookBlend, dirty, "Fades each picture into the next, so a sheet of a few pictures looks smooth.");
            }

            // Interactive Size Over Life Curve Editor (NoxUI::UICurveEditor)
            body = section("Size Over Life");
            std::vector<NoxUI::UIVec2> pts;
            if (p.SizeOverLife.size() >= 2)
            {
                for (const auto& k : p.SizeOverLife)
                    pts.push_back({ k.Time, std::clamp(k.Size, 0.0f, 1.0f) });
            }
            else
            {
                pts = { { 0.0f, std::clamp(p.SizeStart, 0.01f, 1.0f) }, { 1.0f, std::clamp(p.SizeEnd, 0.0f, 1.0f) } };
            }
            auto curve = NoxUI::MakeUI<NoxUI::UICurveEditor>(pts);
            curve->WidthMode = NoxUI::UISizeMode::Fill;
            curve->StyleClasses = { "VfxCurve" }; // (its height)
            curve->OnCurveChanged = [this, &p](const std::vector<NoxUI::UIVec2>& updated)
            {
                p.SizeOverLife.clear();
                for (const auto& pt : updated)
                    p.SizeOverLife.push_back({ pt.x, pt.y });
                MarkDirty(false);
            };
            body->AddChild(curve);

            body = section("Forces");
            AddBoolRow(body, "Curl Noise", &p.CurlNoiseEnabled, dirty);
            AddFloatRow(body, "Curl Strength", &p.CurlNoiseStrength, 0.1f, 0.0f, 50.0f, dirty);
            AddFloatRow(body, "Curl Frequency", &p.CurlNoiseFrequency, 0.05f, 0.01f, 20.0f, dirty);
            AddBoolRow(body, "Vortex", &p.VortexEnabled, dirty);
            AddFloatRow(body, "Vortex Strength", &p.VortexStrength, 0.2f, -50.0f, 50.0f, dirty);
            AddFloatRow(body, "Vortex Pull", &p.VortexRadialPull, 0.1f, -50.0f, 50.0f, dirty);
            AddFloatRow(body, "Vortex Radius", &p.VortexRadius, 0.1f, 0.1f, 50.0f, dirty);
            AddBoolRow(body, "Attractor", &p.AttractorEnabled, dirty);
            AddFloatRow(body, "Attractor Strength", &p.AttractorStrength, 0.2f, 0.0f, 100.0f, dirty);
            AddBoolRow(body, "Depth Collision", &p.DepthCollisionEnabled, dirty);
            AddFloatRow(body, "Restitution", &p.CollisionRestitution, 0.02f, 0.0f, 1.0f, dirty);
            break;
        }
        case VfxLayerType::Trail:
        {
            auto& t = layer.Trail;
            AddBoolRow(body, "Emitting", &t.Emitting, dirty);
            AddFloatRow(body, "Lifetime (s)", &t.Lifetime, 0.05f, 0.02f, 20.0f, dirty);
            AddFloatRow(body, "Width Start (m)", &t.WidthStart, 0.02f, 0.01f, 10.0f, dirty);
            AddFloatRow(body, "Width End (m)", &t.WidthEnd, 0.02f, 0.0f, 10.0f, dirty);
            AddFloatRow(body, "HDR Intensity", &t.Intensity, 0.1f, 0.0f, 50.0f, dirty);
            AddColor4Row(body, "Color Start", &t.ColorStart, dirty);
            AddColor4Row(body, "Color End", &t.ColorEnd, dirty);
            break;
        }
        case VfxLayerType::Beam:
        {
            auto& b = layer.Beam;
            AddVec3Row(body, "Target Offset (m)", &b.TargetOffset, 0.1f, dirty);
            AddBoolRow(body, "Local Target", &b.LocalTarget, dirty);
            AddFloatRow(body, "Width Start (m)", &b.WidthStart, 0.01f, 0.005f, 5.0f, dirty);
            AddFloatRow(body, "Width End (m)", &b.WidthEnd, 0.01f, 0.005f, 5.0f, dirty);
            AddFloatRow(body, "Noise Amplitude", &b.NoiseAmplitude, 0.02f, 0.0f, 5.0f, dirty);
            AddFloatRow(body, "Noise Frequency", &b.NoiseFrequency, 0.05f, 0.1f, 20.0f, dirty);
            AddFloatRow(body, "Noise Speed", &b.NoiseSpeed, 0.2f, 0.0f, 100.0f, dirty);
            AddFloatRow(body, "HDR Intensity", &b.Intensity, 0.2f, 0.0f, 50.0f, dirty);
            AddColor4Row(body, "Color Start", &b.ColorStart, dirty);
            AddColor4Row(body, "Color End", &b.ColorEnd, dirty);
            break;
        }
        case VfxLayerType::Decal:
        {
            auto& d = layer.Decal;
            AddVec3Row(body, "Size (m)", &d.Size, 0.1f, dirty);
            AddColor4Row(body, "Color", &d.Color, dirty);
            AddFloatRow(body, "Emissive Intensity", &d.EmissiveIntensity, 0.1f, 0.0f, 50.0f, dirty);
            AddFloatRow(body, "Normal Fade", &d.NormalFade, 0.02f, 0.0f, 1.0f, dirty);
            AddFloatRow(body, "Edge Fade", &d.EdgeFade, 0.02f, 0.0f, 0.5f, dirty);
            break;
        }
        case VfxLayerType::Distortion:
        {
            auto& s = layer.Distortion;
            AddFloatRow(body, "Radius (m)", &s.Radius, 0.05f, 0.05f, 50.0f, dirty);
            AddFloatRow(body, "Strength", &s.Strength, 0.005f, 0.0f, 0.5f, dirty);
            AddFloatRow(body, "Ring Width", &s.RingWidth, 0.02f, 0.04f, 1.0f, dirty);
            AddFloatRow(body, "Speed", &s.Speed, 0.05f, 0.0f, 20.0f, dirty);
            AddFloatRow(body, "Chromatic Aberration", &s.ChromaticAberration, 0.02f, 0.0f, 1.0f, dirty);
            AddBoolRow(body, "Camera Facing", &s.CameraFacing, dirty);
            AddColor4Row(body, "Rim Tint", &s.RimTint, dirty);
            break;
        }
        case VfxLayerType::Volume:
        {
            auto& v = layer.Volume;
            AddVec3Row(body, "Bounds Scale (m)", &v.BoundsScale, 0.1f, dirty);
            AddFloatRow(body, "Density Scale", &v.DensityScale, 0.1f, 0.0f, 50.0f, dirty);
            AddFloatRow(body, "Emission Scale", &v.EmissionScale, 0.1f, 0.0f, 50.0f, dirty);
            AddFloatRow(body, "Blackbody Temp (K)", &v.BlackbodyTemperature, 25.0f, 800.0f, 10000.0f, dirty);
            AddFloatRow(body, "Anisotropy (g)", &v.Anisotropy, 0.02f, -0.9f, 0.9f, dirty);
            AddFloatRow(body, "Ambient Strength", &v.AmbientStrength, 0.05f, 0.0f, 10.0f, dirty);
            AddColor3Row(body, "Albedo", &v.Albedo, dirty);
            break;
        }
        case VfxLayerType::LocalFog:
        {
            auto& f = layer.LocalFog;
            AddVec3Row(body, "Extents (m)", &f.Extents, 0.1f, dirty);
            AddFloatRow(body, "Density", &f.Density, 0.02f, 0.0f, 10.0f, dirty);
            AddColor3Row(body, "Albedo", &f.Albedo, dirty);
            AddColor3Row(body, "Emissive Color", &f.EmissiveColor, dirty);
            AddFloatRow(body, "Emissive Intensity", &f.EmissiveIntensity, 0.05f, 0.0f, 50.0f, dirty);
            AddFloatRow(body, "Edge Falloff", &f.EdgeFalloff, 0.02f, 0.01f, 1.0f, dirty);
            AddFloatRow(body, "Noise Strength", &f.NoiseStrength, 0.02f, 0.0f, 1.0f, dirty);
            AddFloatRow(body, "Noise Scale", &f.NoiseScale, 0.05f, 0.01f, 10.0f, dirty);
            AddFloatRow(body, "Noise Speed", &f.NoiseSpeed, 0.05f, 0.0f, 10.0f, dirty);
            break;
        }
        case VfxLayerType::PointLight:
        {
            auto& l = layer.Light;
            AddColor3Row(body, "Color", &l.Color, dirty);
            AddFloatRow(body, "Intensity", &l.Intensity, 0.5f, 0.0f, 500.0f, dirty);
            AddFloatRow(body, "Radius (m)", &l.Radius, 0.2f, 0.1f, 100.0f, dirty);
            AddFloatRow(body, "Pulse Speed", &l.PulseSpeed, 0.2f, 0.0f, 40.0f, dirty);
            break;
        }
        }
    }

    void VfxEditor::Update()
    {
        m_Layout.Update();
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::clamp(std::chrono::duration<float>(now - m_LastTick).count(), 0.0f, 0.1f);
        m_LastTick = now;
        if (m_SaveButton)
            RefreshSaveButton(*m_SaveButton, m_Dirty, m_Handle);

        VfxAsset* asset = GetAsset();
        if (!asset)
            return;

        if (m_Playing)
        {
            m_Playhead += dt;
            const float dur = std::max(asset->Duration, 0.5f);
            if (m_Playhead >= dur)
                m_Playhead = asset->Looping ? std::fmod(m_Playhead, dur) : dur;
        }
        if (m_Timeline)
            m_Timeline->SetCurrentTime(m_Playhead, false);
        if (m_TimeLabel)
        {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.2fs", m_Playhead);
            m_TimeLabel->Text = buf;
        }
    }
}

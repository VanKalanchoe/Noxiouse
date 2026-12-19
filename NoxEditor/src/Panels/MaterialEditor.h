#pragma once

#include <array>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "Panels/AssetEditor.h"
#include "Panels/AssetPreviewRenderer.h"

namespace NoxUI
{
    class UIButton;
    class UIStackBox;
}

namespace Nox
{

    // A material (.nmat) in its own window (U10 part 5, sheet docs/ui-concepts/u10-5-material-editor.png): a toolbar (Save,
    // Revert, Find in Content Drawer, Open Surface Graph), a large live preview on the left (drag to turn, wheel to zoom; sphere,
    // box or plane; reset view) and the properties on the right in flat sections with a filter field. Edits change the loaded
    // material at once and mark it unsaved (MaterialEdits); Save writes the file; closing with unsaved edits asks (Save / Don't
    // Save / Cancel).
    class MaterialEditor final : public AssetEditor
    {
    public:
        explicit MaterialEditor(AssetHandle material);

        AssetHandle GetHandle() const override { return m_Handle; }
        const std::string& GetName() const override { return m_Name; }
        const char* GetKind() const override { return "material"; }
        std::string GetWindowTitle() const override { return "Material: " + m_Name; }
        NoxUI::UIVec2 GetDefaultSize() const override { return { 1100.0f, 700.0f }; }

        Ref<NoxUI::UIElement> BuildUI() override;
        void Update() override;
        bool IsDirty() const override;
        void Save() override;
        bool RevertToDisk() override;

    private:
        AssetHandle m_Handle = 0;
        std::string m_Name;
        void RebuildSections();
        void SetShape(PrimitiveShape shape);
        void RefreshLightsButton(); // "on" while the preview has its own lights
        void RebuildTabs();         // Details / Preview Scene Settings over the filter

        Ref<NoxUI::UIStackBox> m_Body; // the sections (InspectorSections)
        Ref<NoxUI::UIElement> m_SaveButton;
        Ref<NoxUI::UIElement> m_RevertButton;
        Ref<NoxUI::UIElement> m_GraphButton;
        Ref<NoxUI::UIElement> m_Preview;
        std::array<Ref<NoxUI::UIButton>, 3> m_ShapeButtons; // Sphere, Box (the Cube shape), Plane
        Ref<NoxUI::UIButton> m_LightsButton;               // Preview Lights
        LivePreviewOptions m_View;
        AssetHandle m_SurfaceGraph = 0; // the material's graph (or Slang shader), for Open Surface Graph
        std::string m_Filter;           // lower case
        std::unordered_map<std::string, bool> m_ExpandedSections;
        std::string m_LastRenderingStyle;
        bool m_Rebuild = true;
        bool m_ShowPreviewScene = false;     // the Preview Scene Settings tab is shown (else Details)
        Ref<NoxUI::UIStackBox> m_TabRow;
        bool m_RebuildTabs = false;
        uint64_t m_SeenPreviewSceneVersion = 0; // PreviewSceneProfiles::ListVersion the tab was built at
    };
}

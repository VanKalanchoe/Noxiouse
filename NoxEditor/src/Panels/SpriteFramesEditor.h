#pragma once

#include <chrono>
#include <vector>

#include "NoxCore/Scene/Components2D.h"
#include "NoxCore/Sprite2D/SpriteFramesAsset.h"
#include "Panels/Asset2DEditor.h"

namespace Nox
{
    // The window of a Sprite Frames asset (Godot's SpriteFrames editor): the animations, the sheet to pick frames from, the frames of
    // the selected animation in order, a preview that plays it, and the details of the sheet, the animation and the selected frame.
    class SpriteFramesEditor final : public Asset2DEditor
    {
    public:
        explicit SpriteFramesEditor(AssetHandle handle);

        const char* GetKind() const override { return "sprite frames"; }
        std::string GetWindowTitle() const override { return "Sprite Frames: " + m_Name; }
        NoxUI::UIVec2 GetDefaultSize() const override { return { 1180.0f, 760.0f }; }

    protected:
        std::string Serialized() const override { return SerializeSpriteFrames(m_Data); }
        bool Deserialize(const std::string& text, std::string* error) override;
        void ApplyToAsset() override;
        bool WriteFile(const std::filesystem::path& path) const override { return SpriteFramesAsset::Save(path, m_Data); }
        void BuildPanels(NoxUI::UIStackBox& toolbar) override;
        void RebuildDetails() override;
        void UpdateEditor() override;
        bool OnKey(const NoxUI::UIKeyEvent& e) override;
        void DataReplaced() override;

    private:
        class FrameStrip;
        class Preview;
        friend class FrameStrip;
        friend class Preview;

        SpriteAnimation* Animation() { return m_Animation >= 0 && m_Animation < static_cast<int>(m_Data.Animations.size()) ? &m_Data.Animations[static_cast<size_t>(m_Animation)] : nullptr; }
        SpriteFrame* Frame();
        SheetGrid Grid() const { return { m_Data.CellSize, m_Data.Margin, m_Data.Separation, 0 }; }
        // A frame's picture and its part, for drawing.
        SheetTexture FramePicture(const SpriteFrame& frame, glm::vec4& region) const;
        std::string UniqueName(const std::string& wanted, int except = -1) const;

        void SelectAnimation(int index);
        void AddAnimation(bool copy);
        void RemoveAnimation();
        void MoveAnimation(int by);
        void AddCells(const std::vector<int32_t>& cells);
        void RemoveFrame();
        void MoveFrame(int by);
        void DuplicateFrame();
        void ReverseFrames();
        std::vector<int32_t> SelectedCells() const;
        void Play(bool on);
        void Restart();

        Ref<NoxUI::UIElement> BuildSheetPanel();
        Ref<NoxUI::UIElement> BuildFramesPanel();
        Ref<NoxUI::UIElement> BuildPreviewPanel();

        SpriteFramesData m_Data;
        int m_Animation = 0;
        int m_Frame = -1;
        // Cells picked in the sheet, in the order they were picked.
        std::vector<int32_t> m_Cells;
        std::vector<int32_t> m_CellsBefore; // of a drag that adds
        glm::ivec2 m_DragFrom{ -1 }, m_HoverCell{ -1 };

        AnimatedSpriteComponent m_Player; // the preview: advanced by the function that plays sprites in the game
        std::chrono::steady_clock::time_point m_LastTick{};

        Ref<SheetCanvas> m_Sheet;
        Ref<NoxUI::UIStackBox> m_AnimationList;
        Ref<NoxUI::UIStackBox> m_Details;
    };
}

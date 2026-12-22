#pragma once
// What the 2D asset windows (Sprite Frames, Tile Set) and the Tile Palette share: a picture to pan and zoom with its grid of cells,
// and a window's working copy with undo, Save and Revert.

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "EditorUIState.h"
#include "Panels/AssetEditor.h"
#include "Panels/AssetWindowLayout.h"
#include <NoxUI/Core/UIElement.h>
#include <NoxUI/Widgets/UIPanZoom.h>
#include <NoxUI/Widgets/UITextInput.h>

namespace NoxUI
{
    class UIStackBox;
}

namespace Nox
{
    // A texture ready to be drawn by the UI: its descriptor slot (~0: not loaded yet), its size in pixels and how it is read.
    struct SheetTexture
    {
        uint32_t Slot = ~0u;
        glm::ivec2 Size{ 0 };
        bool Nearest = false;
        bool Flipped = false; // imported upside down (its Flip setting): the bottom row is stored first

        static SheetTexture Find(AssetHandle handle); // asks for it to be loaded; nothing waits
        bool Ready() const { return Slot != ~0u && Size.x > 0 && Size.y > 0; }
        // A part of it (x, y from the top left, width, height in pixels) into a box, flipped / transposed as a tile cell is.
        void Draw(NoxUI::UIDrawList& drawList, const glm::vec2& min, const glm::vec2& max, const glm::vec4& region, const glm::vec4& tint = glm::vec4(1.0f),
                  uint8_t tileFlags = 0) const;
    };

    // The cells a sheet is cut into (as SpriteFramesData and TileSource say it).
    struct SheetGrid
    {
        glm::ivec2 Cell{ 16, 16 };
        glm::ivec2 Margin{ 0 };
        glm::ivec2 Separation{ 0 };
        int32_t Columns = 0; // 0: as many as fit

        glm::ivec2 Count(glm::ivec2 texture) const;                       // columns, rows (whole cells only)
        glm::vec4 Region(int32_t column, int32_t row) const;              // x, y, width, height in pixels
        glm::ivec2 CellAt(glm::vec2 pixel, glm::ivec2 texture) const;     // -1, -1: none
    };

    // A texture with its grid: the wheel zooms to the pointer, the middle or right button (or Space held) pans. The left button is
    // the owner's: it gets positions in pixels of the texture.
    class SheetCanvas final : public NoxUI::UIElement
    {
    public:
        enum class Pointer : uint8_t { Down, Move, Up, Hover, Leave };

        SheetCanvas();

        std::function<AssetHandle()> Texture;
        std::function<SheetGrid()> Grid;
        std::function<bool(Pointer what, glm::vec2 pixel, const NoxUI::UIPointerEvent& e)> OnPointer;
        std::function<void(NoxUI::UIDrawList& drawList, const SheetCanvas& canvas)> PaintOver;
        std::function<std::string()> EmptyText; // while there is no picture
        // Only this part of the texture is shown and framed (width 0: all of it).
        std::function<glm::vec4()> Window;
        bool ShowGrid = true;

        void FitView() { m_FitPending = true; }
        const NoxUI::UIPanZoom& View() const { return m_View; }
        glm::vec2 ToScreen(glm::vec2 pixel) const { return m_View.ToScreen(GetBounds(), pixel); }
        glm::vec2 ToPixel(glm::vec2 screen) const { return m_View.ToGraph(GetBounds(), screen); }
        const SheetTexture& Shown() const { return m_Shown; }

        bool OnPointerDown(const NoxUI::UIPointerEvent& e) override;
        bool OnPointerMove(const NoxUI::UIPointerEvent& e) override;
        bool OnPointerUp(const NoxUI::UIPointerEvent& e) override;
        bool OnPointerLeave(const NoxUI::UIPointerEvent& e) override;
        bool OnMouseWheel(const NoxUI::UIPointerEvent& e) override;

        // A box over cells / a marker, as every sheet draws them.
        void Mark(NoxUI::UIDrawList& drawList, const glm::vec4& region, const glm::vec4& border, const glm::vec4& fill, float thickness = 2.0f) const;

    protected:
        void OnPaint(NoxUI::UIDrawList& drawList, const NoxUI::UITheme& theme) override;

    private:
        NoxUI::UIPanZoom m_View;
        SheetTexture m_Shown;
        AssetHandle m_Texture = 0;
        glm::vec4 m_LastWindow{ 0.0f };
        glm::ivec2 m_LastSize{ 0 };
        bool m_FitPending = true;
        bool m_Panning = false;
        bool m_Pressed = false;
        glm::vec2 m_PanFrom{ 0.0f };
    };

    // A text field that hands over what was typed with Enter and when the keyboard leaves it (a name another thing refers to must not
    // change with every letter).
    class CommitTextInput final : public NoxUI::UITextInput
    {
    public:
        CommitTextInput(std::string text, std::string placeholder, std::function<void(const std::string&)> commit);
        void OnFocusChanged(bool focused) override;

    private:
        void Commit();
        std::function<void(const std::string&)> m_Commit;
        std::string m_Committed;
    };

    // An asset's own window over a working copy. Edits show in the loaded asset at once (the scene follows), every change is an undo
    // step of the window (Ctrl+Z / Ctrl+Y; a drag is one), Save writes the file. A file that cannot be read opens no window, so it is
    // never written over.
    class Asset2DEditor : public AssetEditor
    {
    public:
        Asset2DEditor(AssetHandle handle, const char* layoutId);

        AssetHandle GetHandle() const override { return m_Handle; }
        const std::string& GetName() const override { return m_Name; }
        bool IsValid() const override { return m_Loaded; }
        Ref<NoxUI::UIElement> BuildUI() override;
        void Update() override;
        bool IsDirty() const override { return m_Dirty; }
        void Save() override;
        bool RevertToDisk() override;

        bool CanUndo() const { return m_StepPending || m_Step > 0; }
        bool CanRedo() const { return !m_StepPending && m_Step + 1 < m_Steps.size(); }
        void Undo();
        void Redo();

        // A scrolling column in a panel, and one whose first part stays (a list's buttons).
        static std::pair<Ref<NoxUI::UIElement>, Ref<NoxUI::UIStackBox>> MakeColumn(const Ref<NoxUI::UIElement>& fixedTop = nullptr);
        // A panel of a canvas with a row of tools over it.
        static Ref<NoxUI::UIElement> MakeCanvasPanel(const Ref<NoxUI::UIElement>& tools, const Ref<NoxUI::UIElement>& canvas);

    protected:
        virtual std::string Serialized() const = 0;
        virtual bool Deserialize(const std::string& text, std::string* error) = 0;
        virtual void ApplyToAsset() = 0;
        virtual bool WriteFile(const std::filesystem::path& path) const = 0;
        // Docks the window's panels (m_Layout) and fills the toolbar after Save, Undo and Redo.
        virtual void BuildPanels(NoxUI::UIStackBox& toolbar) = 0;
        virtual void RebuildDetails() = 0; // after a change of what is shown (m_Rebuild)
        virtual void UpdateEditor() {}
        virtual bool OnKey(const NoxUI::UIKeyEvent&) { return false; }
        virtual void DataReplaced() {}     // undo, redo or revert put other data there: selections may be gone

        void Load(); // by the subclass' constructor
        void Changed(bool rebuild = false);

        AssetHandle m_Handle = 0;
        std::string m_Name;
        AssetWindowLayout m_Layout;
        EditorSectionState m_Expanded;
        bool m_Rebuild = true;

    private:
        bool ReadFile();
        void TakeStep();
        void Restore(size_t step);

        std::string m_SavedText;
        std::vector<std::string> m_Steps;
        size_t m_Step = 0;
        bool m_StepPending = false;
        std::chrono::steady_clock::time_point m_ChangedAt{};
        bool m_Loaded = false;
        bool m_Dirty = false;
        Ref<NoxUI::UIElement> m_SaveButton, m_UndoButton, m_RedoButton;
    };
}

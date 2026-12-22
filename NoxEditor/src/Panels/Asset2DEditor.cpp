#include "Asset2DEditor.h"

#include <algorithm>
#include <fstream>
#include <sstream>

#include "Assets2D.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Renderer/Texture2D.h"
#include "NoxCore/Tilemap/TilemapData.h"
#include "Panels/InspectorWidgets.h"
#include "Panels/PanelChrome.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIScrollView.h>

namespace Nox
{
    // ---- SheetTexture / SheetGrid

    SheetTexture SheetTexture::Find(AssetHandle handle)
    {
        SheetTexture out;
        if (handle == 0 || !AssetManager::IsAssetHandleValid(handle) || AssetManager::RequestAsset(handle) != AssetState::Ready)
            return out;
        if (const auto* texture = AssetManager::FindLoadedAsset<Texture2D>(handle))
        {
            out.Slot = texture->GetDescriptorIndexSlot();
            out.Size = Assets2D::TextureSize(handle);
            const TextureSpecification spec = AssetManager::GetMetadata(handle).TextureSpec;
            const Ref<Project> project = Project::GetActive();
            out.Nearest = spec.pixelArt || spec.filter == TextureFilter::Nearest || (project && project->GetConfig().SpriteFilter == "Nearest");
            out.Flipped = Assets2D::TextureFlipped(handle);
        }
        return out;
    }

    void SheetTexture::Draw(NoxUI::UIDrawList& d, const glm::vec2& min, const glm::vec2& max, const glm::vec4& region, const glm::vec4& tint, uint8_t flags) const
    {
        if (!Ready())
            return;
        const glm::vec2 size(Size);
        glm::vec2 a = glm::vec2(region.x, region.y) / size, b = glm::vec2(region.x + region.z, region.y + region.w) / size;
        if (Flipped)
        {
            a.y = 1.0f - a.y;
            b.y = 1.0f - b.y;
        }
        const bool transpose = (flags & TileCell::kTranspose) != 0;
        bool flipH = (flags & TileCell::kFlipH) != 0, flipV = (flags & TileCell::kFlipV) != 0;
        if (!transpose)
        {
            if (flipH)
                std::swap(a.x, b.x);
            if (flipV)
                std::swap(a.y, b.y);
            d.AddTexturedQuad(min, max, Slot, a, b, tint, glm::vec4(0.0f), 0.0f, Nearest);
            return;
        }
        // Mirrored at the diagonal from its top left, then flipped: a quarter turn clockwise of the picture mirrored top to bottom.
        const size_t prim = d.GetPrimitives().size(), clip = d.GetClipRects().size();
        d.AddTexturedQuad(min, max, Slot, { a.x, b.y }, { b.x, a.y }, tint, glm::vec4(0.0f), 0.0f, Nearest);
        d.TransformRange(prim, clip, (min + max) * 0.5f, glm::vec2(0.0f), { flipV ? -1.0f : 1.0f, flipH ? -1.0f : 1.0f }, 1.0f, 90.0f);
    }

    glm::ivec2 SheetGrid::Count(glm::ivec2 texture) const
    {
        const glm::ivec2 step = glm::max(Cell + Separation, glm::ivec2(1));
        glm::ivec2 count = glm::max((texture - Margin + Separation) / step, glm::ivec2(0));
        if (Columns > 0)
            count.x = std::min(count.x, Columns);
        return count;
    }

    glm::vec4 SheetGrid::Region(int32_t column, int32_t row) const
    {
        return { glm::vec2(Margin + glm::ivec2(column, row) * (Cell + Separation)), glm::vec2(Cell) };
    }

    glm::ivec2 SheetGrid::CellAt(glm::vec2 pixel, glm::ivec2 texture) const
    {
        const glm::ivec2 step = glm::max(Cell + Separation, glm::ivec2(1));
        const glm::vec2 from = pixel - glm::vec2(Margin);
        if (from.x < 0.0f || from.y < 0.0f)
            return { -1, -1 };
        const glm::ivec2 cell = glm::ivec2(from) / step, count = Count(texture);
        return cell.x < count.x && cell.y < count.y ? cell : glm::ivec2(-1);
    }

    // ---- SheetCanvas

    SheetCanvas::SheetCanvas()
    {
        WidthMode = NoxUI::UISizeMode::Fill;
        HeightMode = NoxUI::UISizeMode::Fill;
        HitTestMode = NoxUI::UIHitTestMode::Self;
        Focusable = true;
        MinSize = { 120.0f, 100.0f };
        m_View.MinZoom = 0.1f;
        m_View.MaxZoom = 64.0f;
    }

    bool SheetCanvas::OnPointerDown(const NoxUI::UIPointerEvent& e)
    {
        if (e.Button != 1)
        {
            m_Panning = true;
            m_PanFrom = e.Position - m_View.Pan;
            return true;
        }
        m_Pressed = true;
        if (OnPointer)
            OnPointer(Pointer::Down, ToPixel(e.Position), e);
        return true;
    }

    bool SheetCanvas::OnPointerMove(const NoxUI::UIPointerEvent& e)
    {
        if (m_Panning)
        {
            m_View.Pan = e.Position - m_PanFrom;
            return true;
        }
        return OnPointer && OnPointer(m_Pressed ? Pointer::Move : Pointer::Hover, ToPixel(e.Position), e);
    }

    bool SheetCanvas::OnPointerUp(const NoxUI::UIPointerEvent& e)
    {
        if (e.Button != 1)
        {
            m_Panning = false;
            return true;
        }
        if (m_Pressed && OnPointer)
            OnPointer(Pointer::Up, ToPixel(e.Position), e);
        m_Pressed = false;
        return true;
    }

    bool SheetCanvas::OnPointerLeave(const NoxUI::UIPointerEvent& e)
    {
        if (!m_Pressed && OnPointer)
            OnPointer(Pointer::Leave, ToPixel(e.Position), e);
        return UIElement::OnPointerLeave(e);
    }

    bool SheetCanvas::OnMouseWheel(const NoxUI::UIPointerEvent& e)
    {
        m_View.ZoomAt(GetBounds(), e.Position, e.ScrollDelta.y, 1.25f);
        return true;
    }

    void SheetCanvas::Mark(NoxUI::UIDrawList& d, const glm::vec4& region, const glm::vec4& border, const glm::vec4& fill, float thickness) const
    {
        d.AddRoundedRect(ToScreen({ region.x, region.y }), ToScreen({ region.x + region.z, region.y + region.w }), fill, glm::vec4(0.0f), thickness, border);
    }

    void SheetCanvas::OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme)
    {
        const NoxUI::UIRect b = GetBounds();
        if (b.Width() <= 1.0f || b.Height() <= 1.0f)
            return;
        d.PushClipRect(b.Min, b.Max);
        d.AddRoundedRect(b.Min, b.Max, NoxUI::ThemeColor("SheetCanvas", { 0.075f, 0.075f, 0.080f, 1.0f }));
        const AssetHandle texture = Texture ? Texture() : AssetHandle(0);
        m_Shown = SheetTexture::Find(texture);
        if (!m_Shown.Ready())
        {
            const std::string text = texture != 0 ? "Loading the texture" : EmptyText ? EmptyText() : "No texture";
            const NoxUI::UIVec2 size = NoxUI::UILabel::MeasureText(text, nullptr, 15.0f);
            d.AddText(text, nullptr, b.Center() - size * 0.5f, 15.0f, NoxUI::ThemeColor("TextMuted", { 0.6f, 0.6f, 0.6f, 1.0f }));
            d.PopClipRect();
            return;
        }
        glm::vec4 window = Window ? Window() : glm::vec4(0.0f);
        if (window.z <= 0.0f || window.w <= 0.0f)
            window = { 0.0f, 0.0f, glm::vec2(m_Shown.Size) };
        if (m_FitPending || texture != m_Texture || m_LastSize != m_Shown.Size || window != m_LastWindow)
        {
            m_FitPending = false;
            m_Texture = texture;
            m_LastSize = m_Shown.Size;
            m_LastWindow = window;
            m_View.Fit(b, { window.x, window.y }, { window.x + window.z, window.y + window.w }, m_View.MinZoom, 48.0f, 24.0f);
            if (m_View.Zoom > 1.0f) // (whole screen pixels per texel: even ones)
            {
                m_View.Zoom = std::floor(m_View.Zoom);
                m_View.CenterOn(b, { window.x + window.z * 0.5f, window.y + window.w * 0.5f });
            }
        }

        const glm::vec2 min = ToScreen({ window.x, window.y }), max = ToScreen({ window.x + window.z, window.y + window.w });
        // Transparent parts over two greys (16 px squares of the screen, only where the picture is).
        const glm::vec4 light = NoxUI::ThemeColor("CheckerLight", { 0.21f, 0.21f, 0.22f, 1.0f });
        d.AddRoundedRect(min, max, NoxUI::ThemeColor("CheckerDark", { 0.16f, 0.16f, 0.17f, 1.0f }));
        const glm::vec2 from = glm::max(min, b.Min), to = glm::min(max, b.Max);
        constexpr float kSquare = 16.0f;
        if (from.x < to.x && from.y < to.y)
            for (int y = static_cast<int>((from.y - min.y) / kSquare); min.y + static_cast<float>(y) * kSquare < to.y; ++y)
                for (int x = static_cast<int>((from.x - min.x) / kSquare); min.x + static_cast<float>(x) * kSquare < to.x; ++x)
                    if ((x + y) % 2 == 0)
                    {
                        const glm::vec2 at = min + glm::vec2(x, y) * kSquare;
                        d.AddRoundedRect(at, glm::min(at + kSquare, max), light);
                    }
        m_Shown.Draw(d, min, max, window);

        if (ShowGrid && Grid)
        {
            const SheetGrid grid = Grid();
            const glm::ivec2 count = grid.Count(m_Shown.Size);
            const glm::vec4 line = NoxUI::ThemeColor("SheetGrid", { 1.0f, 1.0f, 1.0f, 0.28f });
            const glm::vec2 cell = glm::vec2(grid.Cell) * m_View.Zoom;
            if (cell.x >= 5.0f && cell.y >= 5.0f)
            {
                if (grid.Separation == glm::ivec2(0))
                {
                    // Lines: as many as there are columns and rows, not a box per cell.
                    const glm::vec2 low = ToScreen(glm::vec2(grid.Margin)), high = ToScreen(glm::vec2(grid.Margin + count * grid.Cell));
                    for (int x = 0; x <= count.x; ++x)
                    {
                        const float at = std::round(low.x + static_cast<float>(x) * cell.x);
                        d.AddRoundedRect({ at, low.y }, { at + 1.0f, high.y }, line);
                    }
                    for (int y = 0; y <= count.y; ++y)
                    {
                        const float at = std::round(low.y + static_cast<float>(y) * cell.y);
                        d.AddRoundedRect({ low.x, at }, { high.x, at + 1.0f }, line);
                    }
                }
                else
                    for (int y = 0; y < count.y; ++y)
                        for (int x = 0; x < count.x; ++x)
                        {
                            const glm::vec4 region = grid.Region(x, y);
                            const glm::vec2 at = ToScreen({ region.x, region.y });
                            if (at.x <= b.Max.x && at.y <= b.Max.y && at.x + cell.x >= b.Min.x && at.y + cell.y >= b.Min.y)
                                d.AddRoundedRect(at, at + cell, glm::vec4(0.0f), glm::vec4(0.0f), 1.0f, line);
                        }
            }
        }
        if (PaintOver)
            PaintOver(d, *this);
        m_View.PaintZoomLabel(d, b, theme);
        d.PopClipRect();
    }

    // ---- CommitTextInput

    CommitTextInput::CommitTextInput(std::string text, std::string placeholder, std::function<void(const std::string&)> commit)
        : UITextInput(text, std::move(placeholder)), m_Commit(std::move(commit)), m_Committed(std::move(text))
    {
        WidthMode = NoxUI::UISizeMode::Fill;
        OnSubmit = [this](const std::string&) { Commit(); };
    }

    void CommitTextInput::OnFocusChanged(bool focused)
    {
        UITextInput::OnFocusChanged(focused);
        if (!focused)
            Commit();
    }

    void CommitTextInput::Commit()
    {
        if (Text == m_Committed)
            return;
        m_Committed = Text;
        if (m_Commit)
            m_Commit(m_Committed);
    }

    // ---- Asset2DEditor

    namespace
    {
        std::filesystem::path FileOf(AssetHandle handle)
        {
            return Project::GetActive() ? Project::GetActiveAssetDirectory() / AssetManager::GetMetadata(handle).FilePath : std::filesystem::path();
        }

        constexpr size_t kMaxSteps = 200;
        // Changes closer together than this are one undo step: a drag of a number or a colour.
        constexpr auto kStepPause = std::chrono::milliseconds(400);
    }

    Asset2DEditor::Asset2DEditor(AssetHandle handle, const char* layoutId)
        : m_Handle(handle), m_Name(AssetDisplayName(handle)), m_Layout(layoutId), m_Expanded(layoutId)
    {
    }

    bool Asset2DEditor::ReadFile()
    {
        std::ifstream in(FileOf(m_Handle), std::ios::binary);
        if (!in)
            return false;
        std::stringstream buffer;
        buffer << in.rdbuf();
        std::string error;
        if (Deserialize(buffer.str(), &error))
            return true;
        NOX_CORE_ERROR("{} could not be read ({}). The file is left as it is.", FileOf(m_Handle).generic_string(), error);
        return false;
    }

    void Asset2DEditor::Load()
    {
        m_Loaded = ReadFile();
        m_SavedText = m_Loaded ? Serialized() : std::string();
        m_Steps = { m_SavedText };
        m_Step = 0;
    }

    void Asset2DEditor::Changed(bool rebuild)
    {
        ApplyToAsset();
        m_Dirty = Serialized() != m_SavedText;
        m_StepPending = true;
        m_ChangedAt = std::chrono::steady_clock::now();
        m_Rebuild |= rebuild;
    }

    void Asset2DEditor::TakeStep()
    {
        m_StepPending = false;
        std::string text = Serialized();
        if (text == m_Steps[m_Step])
            return;
        m_Steps.resize(m_Step + 1);
        m_Steps.push_back(std::move(text));
        if (m_Steps.size() > kMaxSteps)
            m_Steps.erase(m_Steps.begin());
        m_Step = m_Steps.size() - 1;
    }

    void Asset2DEditor::Restore(size_t step)
    {
        if (!Deserialize(m_Steps[step], nullptr))
            return;
        m_Step = step;
        DataReplaced();
        ApplyToAsset();
        m_Dirty = Serialized() != m_SavedText;
        m_Rebuild = true;
    }

    void Asset2DEditor::Undo()
    {
        if (m_StepPending)
            TakeStep();
        if (m_Step > 0)
            Restore(m_Step - 1);
    }

    void Asset2DEditor::Redo()
    {
        if (CanRedo())
            Restore(m_Step + 1);
    }

    void Asset2DEditor::Save()
    {
        if (!m_Dirty)
            return;
        if (WriteFile(FileOf(m_Handle)))
        {
            m_SavedText = Serialized();
            m_Dirty = false;
            if (Notify)
                Notify({ NoxUI::UINotificationSeverity::Success, std::string("Saved ") + GetKind(), m_Name });
        }
        else if (Notify)
            Notify({ NoxUI::UINotificationSeverity::Error, std::string("Not saved: ") + GetKind(), m_Name + " could not be written -- see the Output Log." });
    }

    bool Asset2DEditor::RevertToDisk()
    {
        if (!ReadFile())
        {
            if (Notify)
                Notify({ NoxUI::UINotificationSeverity::Error, "Changes not discarded", m_Name + ": the file could not be read back. The edits stay." });
            return false;
        }
        m_SavedText = Serialized();
        DataReplaced();
        ApplyToAsset();
        TakeStep();
        m_Dirty = false;
        m_Rebuild = true;
        return true;
    }

    std::pair<Ref<NoxUI::UIElement>, Ref<NoxUI::UIStackBox>> Asset2DEditor::MakeColumn(const Ref<NoxUI::UIElement>& fixedTop)
    {
        auto scroll = NoxUI::MakeUI<NoxUI::UIScrollView>();
        scroll->WidthMode = NoxUI::UISizeMode::Fill;
        scroll->HeightMode = NoxUI::UISizeMode::Fill;
        auto column = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        column->StyleClass = "PanelColumn";
        column->PaddingFromStyle = true;
        column->WidthMode = NoxUI::UISizeMode::Fill;
        scroll->AddChild(column);
        if (!fixedTop)
            return { scroll, column };
        return { MakeCanvasPanel(fixedTop, scroll), column };
    }

    Ref<NoxUI::UIElement> Asset2DEditor::MakeCanvasPanel(const Ref<NoxUI::UIElement>& tools, const Ref<NoxUI::UIElement>& canvas)
    {
        auto panel = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        panel->WidthMode = NoxUI::UISizeMode::Fill;
        panel->HeightMode = NoxUI::UISizeMode::Fill;
        panel->AddChild(tools);
        panel->AddChild(canvas);
        return panel;
    }

    Ref<NoxUI::UIElement> Asset2DEditor::BuildUI()
    {
        auto root = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        root->WidthMode = NoxUI::UISizeMode::Fill;
        root->HeightMode = NoxUI::UISizeMode::Fill;
        root->StyleClass = "EditorRoot"; // (theme: the page colour, padding and gap; panel-height controls)
        root->DrawBackground = true;
        root->PaddingFromStyle = true;
        root->ChildStyleVariant = "panel";
        root->Focusable = true;
        root->OnKey = [this](const NoxUI::UIKeyEvent& e)
        {
            using NoxUI::UIKey;
            const UIKey key = static_cast<UIKey>(e.KeyCode);
            const bool ctrl = (e.Modifiers & NoxUI::UIMod::Ctrl) != 0, shift = (e.Modifiers & NoxUI::UIMod::Shift) != 0;
            if (ctrl && key == UIKey::Z && !shift)
                Undo();
            else if (ctrl && (key == UIKey::Y || (key == UIKey::Z && shift)))
                Redo();
            else if (ctrl && key == UIKey::S && !shift)
                Save();
            else
                return OnKey(e);
            return true;
        };

        auto bar = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
        bar->StyleClass = "FieldRow";
        bar->VAlign = NoxUI::UIAlignment::Center;
        bar->WidthMode = NoxUI::UISizeMode::Fill;
        Ref<NoxUI::UIButton> save(new NoxUI::UIButton("Save", [this]() { Save(); }));
        m_SaveButton = save;
        bar->AddChild(save);
        const Ref<NoxUI::UIButton> undo = PanelChrome::ToolButton("Undo", "lucide:undo-2", "Undo (Ctrl+Z)", true, [this]() { Undo(); });
        const Ref<NoxUI::UIButton> redo = PanelChrome::ToolButton("Redo", "lucide:redo-2", "Redo (Ctrl+Y)", true, [this]() { Redo(); });
        m_UndoButton = undo;
        m_RedoButton = redo;
        bar->AddChild(undo);
        bar->AddChild(redo);
        BuildPanels(*bar);
        bar->AddChild(PanelChrome::Filler());
        bar->AddChild(m_Layout.MakeWindowButton());
        root->AddChild(bar);
        root->AddChild(m_Layout.Build());
        m_Rebuild = true;
        Update();
        return root;
    }

    void Asset2DEditor::Update()
    {
        if (auto* save = static_cast<NoxUI::UIButton*>(m_SaveButton.get()))
            RefreshSaveButton(*save, m_Dirty, m_Handle, m_Dirty ? "The scene already shows the edits." : std::string());
        if (m_StepPending && std::chrono::steady_clock::now() - m_ChangedAt > kStepPause)
            TakeStep();
        if (m_UndoButton)
            m_UndoButton->SetEnabled(CanUndo());
        if (m_RedoButton)
            m_RedoButton->SetEnabled(CanRedo());
        m_Layout.Update();
        UpdateEditor();
        if (m_Rebuild)
        {
            m_Rebuild = false;
            RebuildDetails();
        }
    }
}

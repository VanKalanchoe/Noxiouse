#include "SpriteFramesEditor.h"

#include <algorithm>
#include <cmath>
#include <format>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Sprite2D/SpriteAnimator.h"
#include "Panels/InspectorWidgets.h"
#include "Panels/PanelChrome.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UIDragScalar.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIPropertyRows.h>

namespace Nox
{
    namespace
    {
        glm::vec4 Accent() { return NoxUI::ThemeColor("ViewportBoxSelectBorder", { 1.0f, 0.63f, 0.16f, 0.95f }); }
        glm::vec4 AccentFill() { return NoxUI::ThemeColor("ViewportBoxSelect", { 0.90f, 0.55f, 0.12f, 0.20f }); }

        // The largest box of the region's shape in the middle of a rectangle.
        std::pair<glm::vec2, glm::vec2> FitBox(const NoxUI::UIRect& area, const glm::vec2& size, float maxScale)
        {
            const float scale = std::min({ area.Width() / std::max(size.x, 1.0f), area.Height() / std::max(size.y, 1.0f), maxScale });
            const glm::vec2 half = size * (scale >= 1.0f ? std::floor(scale) : scale) * 0.5f, middle = glm::round(area.Center());
            return { middle - half, middle + half };
        }
    }

    // The frames of the animation side by side: click selects, a drag moves one to another place.
    class SpriteFramesEditor::FrameStrip final : public NoxUI::UIElement
    {
    public:
        explicit FrameStrip(SpriteFramesEditor& editor) : m_Editor(editor)
        {
            WidthMode = NoxUI::UISizeMode::Fill;
            HeightMode = NoxUI::UISizeMode::Fill;
            HitTestMode = NoxUI::UIHitTestMode::Self;
            Focusable = true;
            MinSize = { 100.0f, kBox + 34.0f };
        }

        bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
        {
            if (e.Button != 1)
                return false;
            m_Pressed = At(e.Position);
            m_From = e.Position;
            m_Moving = false;
            m_Editor.m_Frame = m_Pressed;
            m_Editor.m_Rebuild = true;
            if (m_Pressed >= 0)
                m_Editor.Play(false); // (the preview shows the frame picked)
            return true;
        }

        bool OnPointerMove(const NoxUI::UIPointerEvent& e) override
        {
            m_Pointer = e.Position;
            if (m_Pressed >= 0 && glm::length(e.Position - m_From) > 6.0f)
                m_Moving = true;
            return m_Pressed >= 0;
        }

        bool OnPointerUp(const NoxUI::UIPointerEvent& e) override
        {
            if (e.Button != 1)
                return false;
            if (SpriteAnimation* animation = m_Editor.Animation(); m_Moving && animation && m_Pressed < static_cast<int>(animation->Frames.size()))
            {
                int to = Gap(e.Position);
                if (to > m_Pressed)
                    --to;
                if (to != m_Pressed)
                {
                    const SpriteFrame frame = animation->Frames[static_cast<size_t>(m_Pressed)];
                    animation->Frames.erase(animation->Frames.begin() + m_Pressed);
                    animation->Frames.insert(animation->Frames.begin() + to, frame);
                    m_Editor.m_Frame = to;
                    m_Editor.Changed(true);
                }
            }
            m_Pressed = -1;
            m_Moving = false;
            return true;
        }

        bool OnMouseWheel(const NoxUI::UIPointerEvent& e) override
        {
            m_Scroll -= e.ScrollDelta.y * 60.0f;
            return true;
        }

    protected:
        void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme&) override
        {
            const NoxUI::UIRect b = GetBounds();
            SpriteAnimation* animation = m_Editor.Animation();
            const int count = animation ? static_cast<int>(animation->Frames.size()) : 0;
            const float total = static_cast<float>(count) * (kBox + kGap) + kGap;
            m_Scroll = std::clamp(m_Scroll, 0.0f, std::max(total - b.Width(), 0.0f));
            const glm::vec4 muted = NoxUI::ThemeColor("TextMuted", { 0.6f, 0.6f, 0.6f, 1.0f }), text = NoxUI::ThemeColor("Text", { 0.9f, 0.9f, 0.9f, 1.0f });
            d.PushClipRect(b.Min, b.Max);
            if (count == 0)
            {
                const std::string note = animation ? "Pick cells in the Sheet, then Add Frames" : "Add an animation first";
                const NoxUI::UIVec2 size = NoxUI::UILabel::MeasureText(note, nullptr, 15.0f);
                d.AddText(note, nullptr, b.Center() - size * 0.5f, 15.0f, muted);
            }
            const int playing = animation && m_Editor.m_Player.Playing ? m_Editor.m_Player.Frame : -1;
            for (int i = 0; i < count; ++i)
            {
                const NoxUI::UIRect box = Box(i);
                if (box.Max.x < b.Min.x || box.Min.x > b.Max.x)
                    continue;
                const SpriteFrame& frame = animation->Frames[static_cast<size_t>(i)];
                const bool selected = i == m_Editor.m_Frame;
                d.AddRoundedRect(box.Min, box.Max, NoxUI::ThemeColor("SheetCanvas", { 0.075f, 0.075f, 0.080f, 1.0f }), glm::vec4(6.0f), selected ? 2.0f : 1.0f,
                                 selected ? Accent() : i == playing ? text : NoxUI::ThemeColor("Border", { 0.25f, 0.25f, 0.26f, 1.0f }));
                glm::vec4 region;
                const SheetTexture picture = m_Editor.FramePicture(frame, region);
                const auto [low, high] = FitBox({ box.Min + 6.0f, box.Max - 6.0f }, { region.z, region.w }, 16.0f);
                picture.Draw(d, low, high, region);
                std::string label = std::to_string(i);
                if (frame.Duration != 1.0f)
                    label += std::format("  x{:.4g}", frame.Duration);
                d.AddText(label, nullptr, { box.Min.x + 2.0f, box.Max.y + 4.0f }, 13.0f, muted);
                if (!frame.Event.empty())
                {
                    // (as much of the event's name as fits beside the number)
                    const float from = box.Min.x + 8.0f + NoxUI::UILabel::MeasureText(label, nullptr, 13.0f).x;
                    std::string event = frame.Event;
                    while (event.size() > 1 && from + NoxUI::UILabel::MeasureText(event + "..", nullptr, 13.0f).x > box.Max.x)
                        event.pop_back();
                    d.AddText(event == frame.Event ? event : event + "..", nullptr, { from, box.Max.y + 4.0f }, 13.0f, Accent());
                }
            }
            if (m_Moving)
            {
                const float x = b.Min.x + kGap * 0.5f - m_Scroll + static_cast<float>(Gap(m_Pointer)) * (kBox + kGap);
                d.AddRoundedRect({ x - 1.5f, b.Min.y + 4.0f }, { x + 1.5f, b.Min.y + 12.0f + kBox }, Accent(), glm::vec4(1.5f));
            }
            d.PopClipRect();
        }

    private:
        static constexpr float kBox = 76.0f, kGap = 8.0f;

        NoxUI::UIRect Box(int index) const
        {
            const glm::vec2 at(GetBounds().Min.x + kGap - m_Scroll + static_cast<float>(index) * (kBox + kGap), GetBounds().Min.y + kGap);
            return { at, at + kBox };
        }
        int At(const glm::vec2& p) const
        {
            const SpriteAnimation* animation = m_Editor.Animation();
            for (int i = 0; animation && i < static_cast<int>(animation->Frames.size()); ++i)
                if (const NoxUI::UIRect box = Box(i); p.x >= box.Min.x && p.x <= box.Max.x && p.y >= box.Min.y && p.y <= box.Max.y + 20.0f)
                    return i;
            return -1;
        }
        int Gap(const glm::vec2& p) const
        {
            const SpriteAnimation* animation = m_Editor.Animation();
            const int count = animation ? static_cast<int>(animation->Frames.size()) : 0;
            return std::clamp(static_cast<int>(std::round((p.x - GetBounds().Min.x - kGap + m_Scroll) / (kBox + kGap))), 0, count);
        }

        SpriteFramesEditor& m_Editor;
        int m_Pressed = -1;
        bool m_Moving = false;
        float m_Scroll = 0.0f;
        glm::vec2 m_From{ 0.0f }, m_Pointer{ 0.0f };
    };

    // The animation as it plays, or the selected frame.
    class SpriteFramesEditor::Preview final : public NoxUI::UIElement
    {
    public:
        explicit Preview(SpriteFramesEditor& editor) : m_Editor(editor)
        {
            WidthMode = NoxUI::UISizeMode::Fill;
            HeightMode = NoxUI::UISizeMode::Fill;
            MinSize = { 100.0f, 80.0f };
        }

    protected:
        void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme&) override
        {
            const NoxUI::UIRect b = GetBounds();
            if (b.Width() <= 1.0f || b.Height() <= 1.0f)
                return;
            d.PushClipRect(b.Min, b.Max);
            d.AddRoundedRect(b.Min, b.Max, NoxUI::ThemeColor("SheetCanvas", { 0.075f, 0.075f, 0.080f, 1.0f }));
            if (SpriteAnimation* animation = m_Editor.Animation(); animation && !animation->Frames.empty())
            {
                const int last = static_cast<int>(animation->Frames.size()) - 1;
                const int shown = std::clamp(m_Editor.m_Player.Playing || m_Editor.m_Frame < 0 ? m_Editor.m_Player.Frame : m_Editor.m_Frame, 0, last);
                glm::vec4 region;
                const SheetTexture picture = m_Editor.FramePicture(animation->Frames[static_cast<size_t>(shown)], region);
                // One scale for the whole animation: a smaller frame must look smaller.
                glm::vec2 largest(1.0f);
                for (const SpriteFrame& frame : animation->Frames)
                {
                    glm::vec4 other;
                    m_Editor.FramePicture(frame, other);
                    largest = glm::max(largest, glm::vec2(other.z, other.w));
                }
                const auto [low, high] = FitBox({ b.Min + 16.0f, b.Max - 16.0f }, largest, 24.0f);
                const float scale = (high.x - low.x) / largest.x;
                const glm::vec2 half = glm::vec2(region.z, region.w) * scale * 0.5f, middle = glm::round(b.Center());
                picture.Draw(d, middle - half, middle + half, region);
                d.AddText(std::format("{} / {}", shown + 1, last + 1), nullptr, { b.Min.x + 8.0f, b.Max.y - 22.0f }, 13.0f,
                          NoxUI::ThemeColor("TextMuted", { 0.6f, 0.6f, 0.6f, 1.0f }));
            }
            d.PopClipRect();
        }

    private:
        SpriteFramesEditor& m_Editor;
    };

    // ---- Data

    SpriteFramesEditor::SpriteFramesEditor(AssetHandle handle) : Asset2DEditor(handle, "SpriteFramesEditor") { Load(); }

    bool SpriteFramesEditor::Deserialize(const std::string& text, std::string* error)
    {
        SpriteFramesData data;
        if (!DeserializeSpriteFrames(text, data, error))
            return false;
        m_Data = std::move(data);
        return true;
    }

    void SpriteFramesEditor::ApplyToAsset()
    {
        if (auto* asset = AssetManager::FindLoadedAsset<SpriteFramesAsset>(m_Handle))
            asset->Data = m_Data;
    }

    void SpriteFramesEditor::DataReplaced()
    {
        m_Animation = std::clamp(m_Animation, 0, std::max(static_cast<int>(m_Data.Animations.size()) - 1, 0));
        const SpriteAnimation* animation = Animation();
        m_Frame = std::min(m_Frame, animation ? static_cast<int>(animation->Frames.size()) - 1 : -1);
    }

    SpriteFrame* SpriteFramesEditor::Frame()
    {
        SpriteAnimation* animation = Animation();
        return animation && m_Frame >= 0 && m_Frame < static_cast<int>(animation->Frames.size()) ? &animation->Frames[static_cast<size_t>(m_Frame)] : nullptr;
    }

    SheetTexture SpriteFramesEditor::FramePicture(const SpriteFrame& frame, glm::vec4& region) const
    {
        const SheetTexture picture = SheetTexture::Find(m_Data.GetFrameTexture(frame));
        region = m_Data.GetFrameRegion(frame, picture.Size.x);
        return picture;
    }

    std::string SpriteFramesEditor::UniqueName(const std::string& wanted, int except) const
    {
        auto taken = [&](const std::string& name)
        {
            for (int i = 0; i < static_cast<int>(m_Data.Animations.size()); ++i)
                if (i != except && m_Data.Animations[static_cast<size_t>(i)].Name == name)
                    return true;
            return false;
        };
        const std::string base = wanted.empty() ? "animation" : wanted;
        std::string name = base;
        for (int i = 2; taken(name); ++i)
            name = base + std::to_string(i);
        return name;
    }

    // ---- Edits

    void SpriteFramesEditor::SelectAnimation(int index)
    {
        m_Animation = index;
        m_Frame = -1;
        Restart();
        m_Rebuild = true;
    }

    void SpriteFramesEditor::AddAnimation(bool copy)
    {
        SpriteAnimation added;
        if (const SpriteAnimation* from = copy ? Animation() : nullptr)
            added = *from;
        else
            added.Name = m_Data.Animations.empty() ? "default" : "animation";
        added.Name = UniqueName(added.Name);
        const int at = m_Data.Animations.empty() ? 0 : m_Animation + 1;
        m_Data.Animations.insert(m_Data.Animations.begin() + at, std::move(added));
        SelectAnimation(at);
        Changed(true);
    }

    void SpriteFramesEditor::RemoveAnimation()
    {
        if (!Animation())
            return;
        m_Data.Animations.erase(m_Data.Animations.begin() + m_Animation);
        SelectAnimation(std::max(std::min(m_Animation, static_cast<int>(m_Data.Animations.size()) - 1), 0));
        Changed(true);
    }

    void SpriteFramesEditor::MoveAnimation(int by)
    {
        const int to = m_Animation + by;
        if (!Animation() || to < 0 || to >= static_cast<int>(m_Data.Animations.size()))
            return;
        std::swap(m_Data.Animations[static_cast<size_t>(m_Animation)], m_Data.Animations[static_cast<size_t>(to)]);
        m_Animation = to;
        Changed(true);
    }

    void SpriteFramesEditor::AddCells(const std::vector<int32_t>& cells)
    {
        if (cells.empty())
            return;
        if (!Animation())
            AddAnimation(false);
        SpriteAnimation& animation = *Animation();
        // After the selected frame, else at the end.
        int at = Frame() ? m_Frame + 1 : static_cast<int>(animation.Frames.size());
        for (const int32_t cell : cells)
        {
            SpriteFrame frame;
            frame.Cell = cell;
            animation.Frames.insert(animation.Frames.begin() + at++, frame);
        }
        if (m_Frame >= 0)
            m_Frame = at - 1;
        m_Cells.clear();
        Changed(true);
    }

    void SpriteFramesEditor::RemoveFrame()
    {
        if (!Frame())
            return;
        std::vector<SpriteFrame>& frames = Animation()->Frames;
        frames.erase(frames.begin() + m_Frame);
        m_Frame = std::min(m_Frame, static_cast<int>(frames.size()) - 1);
        Changed(true);
    }

    void SpriteFramesEditor::MoveFrame(int by)
    {
        if (!Frame())
            return;
        std::vector<SpriteFrame>& frames = Animation()->Frames;
        const int to = m_Frame + by;
        if (to < 0 || to >= static_cast<int>(frames.size()))
            return;
        std::swap(frames[static_cast<size_t>(m_Frame)], frames[static_cast<size_t>(to)]);
        m_Frame = to;
        Changed(true);
    }

    void SpriteFramesEditor::DuplicateFrame()
    {
        if (const SpriteFrame* frame = Frame())
        {
            const SpriteFrame copy = *frame;
            Animation()->Frames.insert(Animation()->Frames.begin() + ++m_Frame, copy);
            Changed(true);
        }
    }

    void SpriteFramesEditor::ReverseFrames()
    {
        if (SpriteAnimation* animation = Animation(); animation && animation->Frames.size() > 1)
        {
            std::reverse(animation->Frames.begin(), animation->Frames.end());
            if (m_Frame >= 0)
                m_Frame = static_cast<int>(animation->Frames.size()) - 1 - m_Frame;
            Changed(true);
        }
    }

    void SpriteFramesEditor::Restart()
    {
        m_Player = {};
        m_Player.Animation = Animation() ? Animation()->Name : std::string();
    }

    void SpriteFramesEditor::Play(bool on)
    {
        if (on && m_Player.Finished) // (a finished animation that does not loop starts again)
            Restart();
        m_Player.Started = true; // (from now on Playing is this button's)
        m_Player.Playing = on;
    }

    void SpriteFramesEditor::UpdateEditor()
    {
        const auto now = std::chrono::steady_clock::now();
        const float delta = m_LastTick == std::chrono::steady_clock::time_point{} ? 0.0f : std::min(std::chrono::duration<float>(now - m_LastTick).count(), 0.25f);
        m_LastTick = now;
        // (a renamed animation goes on where it was)
        if (const SpriteAnimation* animation = Animation(); animation && m_Player.Animation != animation->Name)
            m_Player.Animation = m_Player.AppliedAnimation = animation->Name;
        AdvanceAnimatedSprite(m_Player, m_Data, delta);
    }

    bool SpriteFramesEditor::OnKey(const NoxUI::UIKeyEvent& e)
    {
        using NoxUI::UIKey;
        const bool ctrl = (e.Modifiers & NoxUI::UIMod::Ctrl) != 0;
        switch (static_cast<UIKey>(e.KeyCode))
        {
        case UIKey::Delete: RemoveFrame(); return true;
        case UIKey::Space: Play(!m_Player.Playing); return true;
        case UIKey::Return:
        case UIKey::KeypadEnter: AddCells(SelectedCells()); return true;
        case UIKey::Left: ctrl ? MoveFrame(-1) : void(m_Frame = std::max(m_Frame - 1, 0)); break;
        case UIKey::Right:
            if (ctrl)
                MoveFrame(1);
            else if (const SpriteAnimation* animation = Animation())
                m_Frame = std::min(m_Frame + 1, static_cast<int>(animation->Frames.size()) - 1);
            break;
        case UIKey::D:
            if (!ctrl)
                return false;
            DuplicateFrame();
            return true;
        default: return false;
        }
        Play(false);
        m_Rebuild = true;
        return true;
    }

    // ---- Panels

    std::vector<int32_t> SpriteFramesEditor::SelectedCells() const { return m_Cells; }

    Ref<NoxUI::UIElement> SpriteFramesEditor::BuildSheetPanel()
    {
        using namespace PanelChrome;
        m_Sheet = NoxUI::MakeUI<SheetCanvas>();
        m_Sheet->Texture = [this]() { return m_Data.Texture; };
        m_Sheet->Grid = [this]() { return Grid(); };
        m_Sheet->EmptyText = []() { return std::string("Pick a texture in Details, or drop one here"); };
        m_Sheet->CanDrop = [](const NoxUI::UIDragPayload& payload)
        {
            return payload.Type == "CONTENT_BROWSER_ITEM" && AssetManager::GetAssetType(AssetHandle(payload.UserId)) == AssetType::Texture2D;
        };
        m_Sheet->OnDrop = [this](const NoxUI::UIDragPayload& payload)
        {
            m_Data.Texture = AssetHandle(payload.UserId);
            m_Cells.clear();
            Changed(true);
            return true;
        };
        m_Sheet->OnPointer = [this](SheetCanvas::Pointer what, glm::vec2 pixel, const NoxUI::UIPointerEvent& e)
        {
            const SheetGrid grid = Grid();
            const glm::ivec2 texture = m_Sheet->Shown().Size, cell = grid.CellAt(pixel, texture), count = grid.Count(texture);
            m_HoverCell = what == SheetCanvas::Pointer::Leave ? glm::ivec2(-1) : cell;
            const bool adds = (e.Modifiers & (NoxUI::UIMod::Ctrl | NoxUI::UIMod::Shift)) != 0;
            if (what == SheetCanvas::Pointer::Down)
            {
                m_DragFrom = cell;
                m_CellsBefore = adds ? m_Cells : std::vector<int32_t>();
                if (cell.x < 0)
                    m_Cells = m_CellsBefore;
            }
            if (what == SheetCanvas::Pointer::Up)
            {
                m_DragFrom = glm::ivec2(-1);
                return true;
            }
            if ((what == SheetCanvas::Pointer::Down || what == SheetCanvas::Pointer::Move) && m_DragFrom.x >= 0 && cell.x >= 0)
            {
                // Every cell of the box, row by row; with Ctrl or Shift added to what was picked (a click on a picked one drops it).
                m_Cells = m_CellsBefore;
                const glm::ivec2 low = glm::min(m_DragFrom, cell), high = glm::max(m_DragFrom, cell);
                for (int y = low.y; y <= high.y; ++y)
                    for (int x = low.x; x <= high.x; ++x)
                    {
                        const int32_t index = y * count.x + x;
                        const auto found = std::find(m_Cells.begin(), m_Cells.end(), index);
                        if (found == m_Cells.end())
                            m_Cells.push_back(index);
                        else if (low == high)
                            m_Cells.erase(found);
                    }
            }
            return true;
        };
        m_Sheet->PaintOver = [this](NoxUI::UIDrawList& d, const SheetCanvas& canvas)
        {
            const SheetGrid grid = Grid();
            const glm::ivec2 count = grid.Count(canvas.Shown().Size);
            if (count.x <= 0 || count.y <= 0)
                return;
            auto region = [&](int32_t cell) { return grid.Region(cell % count.x, cell / count.x); };
            // Cells the animation uses: a thin frame; the selected frame's: a strong one.
            if (const SpriteAnimation* animation = Animation())
                for (int i = 0; i < static_cast<int>(animation->Frames.size()); ++i)
                    if (const SpriteFrame& frame = animation->Frames[static_cast<size_t>(i)]; frame.Texture == 0 && frame.Cell >= 0)
                        canvas.Mark(d, region(frame.Cell), i == m_Frame ? glm::vec4(1.0f) : glm::vec4(1.0f, 1.0f, 1.0f, 0.45f), glm::vec4(0.0f), i == m_Frame ? 2.0f : 1.0f);
            for (size_t i = 0; i < m_Cells.size(); ++i)
            {
                const glm::vec4 box = region(m_Cells[i]);
                canvas.Mark(d, box, Accent(), AccentFill());
                if (box.z * canvas.View().Zoom >= 26.0f) // (their order)
                    d.AddText(std::to_string(i + 1), nullptr, canvas.ToScreen({ box.x, box.y }) + 4.0f, 13.0f, glm::vec4(1.0f), { 0.0f, 0.0f, 0.0f, 0.9f }, 2.0f);
            }
            if (m_HoverCell.x >= 0)
                canvas.Mark(d, grid.Region(m_HoverCell.x, m_HoverCell.y), { 1.0f, 1.0f, 1.0f, 0.7f }, glm::vec4(0.0f), 1.0f);
        };

        auto tools = Row("PanelToolbar");
        const Ref<NoxUI::UIButton> add = ToolButton("Add Frames", "lucide:plus", "The picked cells become frames, in the order they were picked (Enter).", false,
                                                    [this]() { AddCells(SelectedCells()); });
        NoxUI::AppendSync(*add, [this, raw = add.get()]()
        {
            const size_t count = SelectedCells().size();
            raw->SetEnabled(count > 0);
            if (const std::string text = count == 0 ? "Add Frames" : count == 1 ? "Add 1 Frame" : std::format("Add {} Frames", count); raw->GetText() != text)
                raw->SetText(text);
        });
        tools->AddChild(add);
        tools->AddChild(ToolButton("Select All", "lucide:check-check", "Every cell of the sheet, row by row.", false, [this]()
        {
            const glm::ivec2 count = Grid().Count(m_Sheet->Shown().Size);
            m_Cells.clear();
            for (int32_t i = 0; i < count.x * count.y && i < 4096; ++i)
                m_Cells.push_back(i);
        }));
        tools->AddChild(ToolButton("Clear", "lucide:x", "Nothing picked.", false, [this]() { m_Cells.clear(); }));
        tools->AddChild(Filler());
        tools->AddChild(ToolButton("Fit", "lucide:maximize", "The whole sheet in view.", true, [this]() { m_Sheet->FitView(); }));
        return MakeCanvasPanel(tools, m_Sheet);
    }

    Ref<NoxUI::UIElement> SpriteFramesEditor::BuildFramesPanel()
    {
        using namespace PanelChrome;
        auto tools = Row("PanelToolbar");
        auto frameButton = [&](const char* text, const char* icon, const char* tooltip, std::function<void()> run)
        {
            const Ref<NoxUI::UIButton> button = ToolButton(text, icon, tooltip, true, std::move(run));
            NoxUI::AppendSync(*button, [this, raw = button.get()]() { raw->SetEnabled(Frame() != nullptr); });
            tools->AddChild(button);
        };
        frameButton("Move Left", "lucide:arrow-left", "Move the frame to the left (Ctrl+Left).", [this]() { MoveFrame(-1); });
        frameButton("Move Right", "lucide:arrow-right", "Move the frame to the right (Ctrl+Right).", [this]() { MoveFrame(1); });
        frameButton("Duplicate", "lucide:copy", "A copy of the frame after it (Ctrl+D).", [this]() { DuplicateFrame(); });
        frameButton("Delete", "lucide:trash-2", "Remove the frame (Delete).", [this]() { RemoveFrame(); });
        tools->AddChild(ToolButton("Reverse", "lucide:arrow-left-right", "The frames in the opposite order.", true, [this]() { ReverseFrames(); }));
        return MakeCanvasPanel(tools, Ref<NoxUI::UIElement>(new FrameStrip(*this)));
    }

    Ref<NoxUI::UIElement> SpriteFramesEditor::BuildPreviewPanel()
    {
        using namespace PanelChrome;
        auto tools = Row("PanelToolbar");
        const Ref<NoxUI::UIButton> play = ToolButton("Play", "lucide:play", "Play or pause (Space).", true, [this]() { Play(!m_Player.Playing); });
        NoxUI::AppendSync(*play, [this, raw = play.get()]() { raw->Icon = m_Player.Playing ? "lucide:pause" : "lucide:play"; });
        tools->AddChild(play);
        tools->AddChild(ToolButton("Restart", "lucide:skip-back", "From the first frame.", true, [this]() { Restart(); }));
        return MakeCanvasPanel(tools, Ref<NoxUI::UIElement>(new Preview(*this)));
    }

    void SpriteFramesEditor::BuildPanels(NoxUI::UIStackBox&)
    {
        using namespace PanelChrome;
        auto listTools = Row("PanelToolbar");
        listTools->AddChild(ToolButton("Add", "lucide:plus", "A new animation.", true, [this]() { AddAnimation(false); }));
        listTools->AddChild(ToolButton("Duplicate", "lucide:copy", "A copy of the selected animation.", true, [this]() { AddAnimation(true); }));
        listTools->AddChild(ToolButton("Delete", "lucide:trash-2", "Remove the selected animation.", true, [this]() { RemoveAnimation(); }));
        listTools->AddChild(ToolButton("Up", "lucide:arrow-up", "Move it up.", true, [this]() { MoveAnimation(-1); }));
        listTools->AddChild(ToolButton("Down", "lucide:arrow-down", "Move it down.", true, [this]() { MoveAnimation(1); }));
        const auto [listPanel, list] = MakeColumn(listTools);
        m_AnimationList = list;
        const auto [detailsPanel, details] = MakeColumn();
        m_Details = details;

        using NoxUI::UIDockDropZone;
        m_Layout.AddPanel("Sheet", BuildSheetPanel(), UIDockDropZone::Center, {}, 0.5f, "The texture: pick the cells that become frames");
        m_Layout.AddPanel("Animations", listPanel, UIDockDropZone::Left, "Sheet", 0.20f, "The animations of this asset");
        m_Layout.AddPanel("Preview", BuildPreviewPanel(), UIDockDropZone::Right, "Sheet", 0.34f, "The animation as it plays");
        m_Layout.AddPanel("Details", detailsPanel, UIDockDropZone::Bottom, "Preview", 0.62f, "The sheet, the animation and the selected frame");
        m_Layout.AddPanel("Frames", BuildFramesPanel(), UIDockDropZone::Bottom, "Sheet", 0.27f, "The frames of the animation, in order");
    }

    void SpriteFramesEditor::RebuildDetails()
    {
        m_AnimationList->ClearChildren();
        for (int i = 0; i < static_cast<int>(m_Data.Animations.size()); ++i)
        {
            const SpriteAnimation& animation = m_Data.Animations[static_cast<size_t>(i)];
            auto row = NoxUI::Button(animation.Name.empty() ? "(no name)" : animation.Name, [this, i]() { SelectAnimation(i); });
            row->StyleClass = "PopoverRow";
            row->StyleVariant = i == m_Animation ? "on" : "";
            row->AutoIcon = false;
            row->AlignStart = true;
            row->WidthMode = NoxUI::UISizeMode::Fill;
            row->Tooltip = std::format("{} frame{}, {:.4g} a second", animation.Frames.size(), animation.Frames.size() == 1 ? "" : "s", animation.FramesPerSecond);
            m_AnimationList->AddChild(row);
        }

        m_Details->ClearChildren();
        NoxUI::UIPropertyRows rows(m_Details, NoxUI::UIContext::GetCurrent());
        auto changed = [this]() { Changed(); };

        NoxUI::UIPropertyRows sheet = rows.Section("Sheet", true, m_Expanded.Get());
        AssetFieldDesc texture;
        texture.Current = m_Data.Texture;
        texture.Types = { AssetType::Texture2D };
        texture.OnAssign = [this](AssetHandle handle) { m_Data.Texture = handle; m_Cells.clear(); Changed(true); };
        sheet.Row("Texture", CreateAssetField(std::move(texture)), "The picture the frames are cut from.");
        auto pair = [&](NoxUI::UIPropertyRows& section, const char* label, glm::ivec2* value, int min, const char* tooltip)
        {
            section.Row(label, { NoxUI::UIPropertyRows::IntField([value]() { return value->x; }, [value, changed](int v) { value->x = v; changed(); }, min, 8192),
                                 NoxUI::UIPropertyRows::IntField([value]() { return value->y; }, [value, changed](int v) { value->y = v; changed(); }, min, 8192) }, tooltip);
        };
        pair(sheet, "Cell Size", &m_Data.CellSize, 1, "The width and height of one frame, in pixels.");
        pair(sheet, "Margin", &m_Data.Margin, 0, "Pixels before the first cell.");
        pair(sheet, "Separation", &m_Data.Separation, 0, "Pixels between two cells.");
        // The same said as columns and rows: the cell size follows from the picture.
        auto counted = [this](int axis) { return std::max(Grid().Count(SheetTexture::Find(m_Data.Texture).Size)[axis], 1); };
        auto cut = [this](int axis, int count)
        {
            const glm::ivec2 size = SheetTexture::Find(m_Data.Texture).Size;
            if (size.x <= 0 || count <= 0)
                return;
            m_Data.CellSize[axis] = std::max((size[axis] - m_Data.Margin[axis] - m_Data.Separation[axis] * (count - 1)) / count, 1);
            Changed();
        };
        sheet.Row("Columns, Rows", { NoxUI::UIPropertyRows::IntField([counted]() { return counted(0); }, [cut](int v) { cut(0, v); }, 1, 512, true),
                                     NoxUI::UIPropertyRows::IntField([counted]() { return counted(1); }, [cut](int v) { cut(1, v); }, 1, 512, true) },
                  "How many frames the sheet has side by side and below each other: sets the cell size.");

        if (Animation())
        {
            NoxUI::UIPropertyRows section = rows.Section("Animation", true, m_Expanded.Get());
            const int index = m_Animation;
            auto name = NoxUI::MakeUI<CommitTextInput>(Animation()->Name, "", [this, index](const std::string& text)
            {
                // (a name twice could never be played: a number is added)
                if (index < static_cast<int>(m_Data.Animations.size()) && m_Data.Animations[static_cast<size_t>(index)].Name != text)
                {
                    m_Data.Animations[static_cast<size_t>(index)].Name = UniqueName(text, index);
                    Changed(true);
                }
            });
            section.Row("Name", name, "The name scripts play it by: Play(\"" + Animation()->Name + "\").");
            section.Drag("Speed", [this]() { return Animation() ? Animation()->FramesPerSecond : 0.0f; },
                         [this](float v) { if (Animation()) { Animation()->FramesPerSecond = v; Changed(); } }, 0.1f, 0.0f, 240.0f, "{:.1f} fps", "Frames per second.");
            section.Choice("Loop", { "Once", "Loop", "Ping-Pong" }, [this]() { return Animation() ? static_cast<int>(Animation()->Loop) : 0; },
                           [this](int v) { if (Animation()) { Animation()->Loop = static_cast<SpriteLoop>(v); Changed(); } },
                           "Once: stops on the last frame. Loop: starts again. Ping-Pong: plays back to the first frame, then forward again.");
        }
        if (Frame())
        {
            NoxUI::UIPropertyRows section = rows.Section("Frame", true, m_Expanded.Get());
            section.Text([this]() { return std::format("Frame {} of {}", m_Frame, Animation() ? Animation()->Name : ""); });
            section.Drag("Duration", [this]() { return Frame() ? Frame()->Duration : 1.0f; }, [this](float v) { if (Frame()) { Frame()->Duration = v; Changed(); } },
                         0.05f, 0.05f, 100.0f, "x {:.2f}", "How long it shows: 2 is twice as long as the others.");
            auto event = NoxUI::MakeUI<CommitTextInput>(Frame()->Event, "None", [this, animation = m_Animation, frame = m_Frame](const std::string& text)
            {
                if (animation < static_cast<int>(m_Data.Animations.size()) && frame < static_cast<int>(m_Data.Animations[static_cast<size_t>(animation)].Frames.size()))
                    if (std::string& value = m_Data.Animations[static_cast<size_t>(animation)].Frames[static_cast<size_t>(frame)].Event; value != text)
                    {
                        value = text;
                        Changed();
                    }
            });
            section.Row("Event", event, "Sent to the entity's scripts (OnAnimationEvent) when this frame comes up: \"step\", \"hit\".");
            section.Choice("Picture", { "Cell", "Region" }, [this]() { return Frame() && Frame()->Cell < 0 ? 1 : 0; },
                [this](int v)
                {
                    SpriteFrame* frame = Frame();
                    if (!frame || (frame->Cell < 0) == (v == 1))
                        return;
                    if (v == 1)
                    {
                        // (what it shows now, to go on from)
                        glm::vec4 region;
                        FramePicture(*frame, region);
                        frame->Region = region;
                        frame->Cell = -1;
                    }
                    else
                        frame->Cell = 0;
                    Changed(true);
                }, "Cell: one of the sheet's grid. Region: any rectangle.");
            if (Frame()->Cell >= 0)
                section.Int("Cell", [this]() { return Frame() ? Frame()->Cell : 0; }, [this](int v) { if (Frame() && Frame()->Cell >= 0) { Frame()->Cell = v; Changed(); } }, 0, 65535,
                            "Counted from the top left, row by row, from 0.");
            else
                for (const int first : { 0, 2 })
                {
                    auto part = [this, first](int i)
                    {
                        return NoxUI::UIPropertyRows::IntField([this, first, i]() { return Frame() ? static_cast<int>(Frame()->Region[first + i]) : 0; },
                            [this, first, i](int v) { if (Frame()) { Frame()->Region[first + i] = static_cast<float>(v); Changed(); } }, first == 0 ? 0 : 1, 16384);
                    };
                    section.Row(first == 0 ? "Region Position" : "Region Size", { part(0), part(1) }, "Pixels from the top left of the texture.");
                }
            AssetFieldDesc own;
            own.Current = Frame()->Texture;
            own.Types = { AssetType::Texture2D };
            own.Placeholder = "The sheet";
            own.EmptyText = "The sheet";
            own.OnAssign = [this](AssetHandle handle) { if (Frame()) { Frame()->Texture = handle; Changed(true); } };
            section.Row("Texture", CreateAssetField(std::move(own)), "Another texture for this frame alone.");
        }
    }
}

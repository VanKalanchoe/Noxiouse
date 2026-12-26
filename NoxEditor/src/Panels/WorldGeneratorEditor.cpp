#include "WorldGeneratorEditor.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <thread>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/VirtualFileSystem.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Utils/Utils.h"
#include "NoxCore/Voxel/VoxReader.h"
#include "NoxCore/Voxel/VoxelBiomeTerrain.h"
#include "NoxCore/Voxel/VoxelMaterialTable.h"
#include "NoxCore/Voxel/VoxelWorldGenAsset.h"
#include "NoxCore/Voxel/VoxelWorldGenMap.h"
#include "Panels/PanelChrome.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Rendering/UISvgIcons.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UIColorPicker.h>
#include <NoxUI/Widgets/UIDragScalar.h>
#include <NoxUI/Widgets/UIDropdown.h>
#include <NoxUI/Widgets/UIImage.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIPropertyRows.h>

namespace Nox
{
    using namespace Voxel;

    namespace
    {
        glm::vec4 HexColor(const std::string& hex)
        {
            NoxUI::UIColor color(0.5f, 0.5f, 0.5f, 1.0f);
            NoxUI::UIColorPicker::ParseHex(hex, color);
            color.a = 1.0f;
            return color;
        }

        std::string UniqueName(const std::string& wanted, const std::vector<std::string>& taken)
        {
            std::string name = wanted;
            for (int i = 2; std::find(taken.begin(), taken.end(), name) != taken.end(); ++i)
                name = std::format("{} {}", wanted, i);
            return name;
        }

        template <class T>
        std::vector<std::string> NamesOf(const std::vector<T>& list, size_t except = ~size_t(0))
        {
            std::vector<std::string> names;
            for (size_t i = 0; i < list.size(); ++i)
                if (i != except)
                    names.push_back(list[i].Name);
            return names;
        }

        bool Same(const VoxelWorldGenMap& a, const VoxelWorldGenMap& b) { return a.Width == b.Width && a.Height == b.Height; }
    }

    // ---- The map's maker ---------------------------------------------------------------------------------------------------------------

    // Makes the newest map asked for on a thread of its own; a newer wish ends the one being made. A border being dragged is part of the
    // wish: the shares that put it there are worked out here too, so the window never waits.
    class WorldGeneratorEditor::MapMaker
    {
    public:
        struct Drag
        {
            size_t From = 0, To = 0;
            double Cells = 0.0;
        };
        struct Wish
        {
            VoxelWorldGen Settings;
            int32_t Seed = 0;
            float VoxelSize = 0.1f;
            glm::dvec2 Center{ 0.0 };
            double MetersPerPixel = 1.0;
            int32_t Width = 0, Height = 0;
            VoxelWorldGenMap::Look Look = VoxelWorldGenMap::Look::Biomes;
            std::optional<Drag> Border;
            bool operator==(const Wish& o) const
            {
                return Seed == o.Seed && VoxelSize == o.VoxelSize && Center == o.Center && MetersPerPixel == o.MetersPerPixel && Width == o.Width && Height == o.Height &&
                       Look == o.Look && Border.has_value() == o.Border.has_value() &&
                       (!Border || (Border->From == o.Border->From && Border->To == o.Border->To && Border->Cells == o.Border->Cells)) && Settings == o.Settings;
            }
        };
        struct Made
        {
            VoxelWorldGenMap Map;
            std::vector<VoxelBiomeTerrain::LandmarkPlace> Landmarks;
            std::string Error;
            std::vector<float> Shares; // with a border being dragged: what it gives
            double Cells = 0.0;        // and where it was
        };

        MapMaker() : m_Thread([this]() { Run(); }) {}
        ~MapMaker()
        {
            {
                const std::scoped_lock lock(m_Mutex);
                m_Stop = true;
                m_Cancel = true;
            }
            m_Signal.notify_all();
            m_Thread.join();
        }

        void Ask(Wish wish)
        {
            {
                const std::scoped_lock lock(m_Mutex);
                // (While a border is dragged every map is finished: the picture follows the mouse instead of waiting for it to rest.)
                if (!wish.Border)
                    m_Cancel = true;
                m_Wish = std::move(wish);
            }
            m_Signal.notify_all();
        }

        std::unique_ptr<Made> Take()
        {
            const std::scoped_lock lock(m_Mutex);
            return std::move(m_Made);
        }

    private:
        void Run()
        {
            for (;;)
            {
                Wish wish;
                {
                    std::unique_lock lock(m_Mutex);
                    m_Signal.wait(lock, [this]() { return m_Stop || m_Wish.has_value(); });
                    if (m_Stop)
                        return;
                    wish = std::move(*m_Wish);
                    m_Wish.reset();
                    m_Cancel = false;
                }
                auto made = std::make_unique<Made>();
                if (wish.Border)
                {
                    made->Cells = wish.Border->Cells;
                    std::vector<float> shares;
                    for (const VoxelBiome& biome : wish.Settings.Biomes)
                        shares.push_back(biome.Share);
                    made->Shares = VoxelBiomeTerrain::MoveBorder(std::move(shares), wish.Border->From, wish.Border->To, wish.Border->Cells);
                    for (size_t b = 0; b < made->Shares.size(); ++b)
                        wish.Settings.Biomes[b].Share = made->Shares[b];
                }
                // The plants are no part of the map; houses are (the ground is levelled for them).
                for (VoxelBiome& biome : wish.Settings.Biomes)
                    biome.Scatter.clear();
                if (!m_Terrain || m_Seed != wish.Seed || m_VoxelSize != wish.VoxelSize || m_Terrain->Settings() != wish.Settings)
                {
                    VoxelMaterialTable table;
                    m_Terrain = std::make_unique<VoxelBiomeTerrain>(wish.Settings, wish.VoxelSize, wish.Seed, table,
                        [this](const std::string& file, Vox::Scene& scene, std::string& error) { return ReadModel(file, scene, error); });
                    m_Seed = wish.Seed;
                    m_VoxelSize = wish.VoxelSize;
                }
                made->Error = m_Terrain->Error();
                if (made->Error.empty())
                {
                    if (!VoxelWorldGenMap::Make(*m_Terrain, wish.VoxelSize, wish.Center, wish.MetersPerPixel, wish.Width, wish.Height, wish.Look, made->Map, &m_Cancel))
                        continue;
                    const glm::dvec2 low = made->Map.Corner / static_cast<double>(wish.VoxelSize);
                    const glm::dvec2 high = low + glm::dvec2(wish.Width, wish.Height) * wish.MetersPerPixel / static_cast<double>(wish.VoxelSize);
                    made->Landmarks = m_Terrain->LandmarksIn(glm::ivec2(glm::floor(low)), glm::ivec2(glm::floor(high)));
                }
                const std::scoped_lock lock(m_Mutex);
                m_Made = std::move(made);
            }
        }

        // The models read so far, by file and its time: a changed setting makes the terrain again, not the models.
        bool ReadModel(const std::string& file, Vox::Scene& out, std::string& error)
        {
            const std::filesystem::path path = Project::GetActiveAssetDirectory() / file;
            std::error_code code;
            const auto time = std::filesystem::last_write_time(path, code);
            if (const auto found = m_Models.find(file); found != m_Models.end() && !code && found->second.first == time)
            {
                out = found->second.second;
                return true;
            }
            std::vector<char> bytes;
            if (!VFS::ReadBytes(path, bytes))
            {
                error = "the file could not be read";
                return false;
            }
            if (!Vox::ReadVox(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), out, error))
                return false;
            m_Models[file] = { time, out };
            return true;
        }

        std::mutex m_Mutex;
        std::condition_variable m_Signal;
        std::optional<Wish> m_Wish;
        std::unique_ptr<Made> m_Made;
        std::atomic<bool> m_Cancel{ false };
        bool m_Stop = false;
        std::unique_ptr<VoxelBiomeTerrain> m_Terrain; // (from here on: the thread's own)
        int32_t m_Seed = 0;
        float m_VoxelSize = 0.0f;
        std::map<std::string, std::pair<std::filesystem::file_time_type, Vox::Scene>> m_Models;
        std::thread m_Thread; // last: it uses all of the above
    };

    // A biome's colour as a small square.
    class WorldGeneratorEditor::ColorChip final : public NoxUI::UIElement
    {
    public:
        explicit ColorChip(std::function<glm::vec4()> color) : m_Color(std::move(color))
        {
            WidthMode = HeightMode = NoxUI::UISizeMode::Fixed;
            FixedSize = { 12.0f, 12.0f };
            VAlign = NoxUI::UIAlignment::Center;
            HitTestMode = NoxUI::UIHitTestMode::None;
        }

    protected:
        void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme&) override { d.AddRoundedRect(GetBounds().Min, GetBounds().Max, m_Color(), glm::vec4(3.0f)); }

    private:
        std::function<glm::vec4()> m_Color;
    };

    // ---- The map -------------------------------------------------------------------------------------------------------------------------

    // Metres on the screen: x to the right, z down. The wheel zooms, any drag that does not start on a border pans, a click picks the biome.
    class WorldGeneratorEditor::MapCanvas final : public NoxUI::UIElement
    {
    public:
        explicit MapCanvas(WorldGeneratorEditor& editor) : m_Editor(editor)
        {
            WidthMode = NoxUI::UISizeMode::Fill;
            HeightMode = NoxUI::UISizeMode::Fill;
            HitTestMode = NoxUI::UIHitTestMode::Self;
            Focusable = true;
            MinSize = { 200.0f, 160.0f };
            m_View.MinZoom = 0.1f;
            m_View.MaxZoom = 20.0f;
        }
        ~MapCanvas() override { NoxUI::UIImage::DestroyTexture(m_Texture); }

        void FitView() { m_FitPending = true; }
        bool Dragging() const { return m_Drag.has_value(); }
        double MetersPerPixel() const { return 1.0 / m_View.Zoom; }
        // What is under the mouse: its biome and height; false: the mouse is elsewhere.
        bool Under(size_t& biome, float& height) const
        {
            const std::optional<size_t> pixel = m_Inside ? PixelAt(m_Pointer) : std::nullopt;
            if (!pixel)
                return false;
            biome = m_Shown.Biomes[*pixel];
            height = m_Shown.Heights[*pixel];
            return biome < m_Editor.m_Data.Biomes.size();
        }

        // Once a frame: takes a finished map, asks for the next one when something changed.
        void Follow()
        {
            const NoxUI::UIRect b = GetBounds();
            if (b.Width() < 8.0f || b.Height() < 8.0f)
                return;
            if (m_FitPending)
            {
                m_FitPending = false;
                m_View.Fit(b, glm::vec2(-450.0f), glm::vec2(450.0f), m_View.MinZoom, m_View.MaxZoom);
            }
            if (std::unique_ptr<MapMaker::Made> made = m_Editor.m_Maker->Take())
            {
                m_Error = made->Error;
                if (m_Error.empty())
                {
                    const bool update = m_Texture != NoxUI::kInvalidTextureID && Same(m_Shown, made->Map);
                    m_Shown = std::move(made->Map);
                    m_Landmarks = std::move(made->Landmarks);
                    const uint32_t width = static_cast<uint32_t>(m_Shown.Width), height = static_cast<uint32_t>(m_Shown.Height);
                    if (!update || !NoxUI::UIImage::UpdateTextureRGBA8(m_Texture, width, height, m_Shown.Pixels.data()))
                    {
                        NoxUI::UIImage::DestroyTexture(m_Texture);
                        m_Texture = NoxUI::UIImage::UploadTextureRGBA8(width, height, m_Shown.Pixels.data(), true);
                    }
                }
                // The dragged border's shares, as they come: the sliders follow.
                if (m_Drag && made->Shares.size() == m_Editor.m_Data.Biomes.size())
                    Give(made->Shares);
                else if (m_Let && made->Shares.size() == m_Editor.m_Data.Biomes.size() && made->Cells == m_Let->Cells)
                {
                    Give(made->Shares);
                    m_Let.reset();
                }
            }

            MapMaker::Wish wish;
            wish.Settings = m_Editor.m_Data;
            wish.Seed = m_Editor.m_Seed;
            wish.VoxelSize = m_Editor.m_VoxelSize;
            wish.Center = glm::dvec2(m_View.ToGraph(b, b.Center()));
            // (A very large window: a pixel of the map is more than one of the screen.)
            const float shrink = std::max(1.0f, std::max(b.Width(), b.Height()) / 1600.0f);
            wish.MetersPerPixel = MetersPerPixel() * shrink;
            wish.Width = static_cast<int32_t>(std::ceil(b.Width() / shrink));
            wish.Height = static_cast<int32_t>(std::ceil(b.Height() / shrink));
            wish.Look = m_Editor.m_HeightLook ? VoxelWorldGenMap::Look::Height : VoxelWorldGenMap::Look::Biomes;
            if (const std::optional<Border>& border = m_Drag ? m_Drag : m_Let)
            {
                for (size_t i = 0; i < border->Shares.size() && i < wish.Settings.Biomes.size(); ++i)
                    wish.Settings.Biomes[i].Share = border->Shares[i];
                wish.Border = MapMaker::Drag{ border->From, border->To, border->Cells };
            }
            if (m_Asked && *m_Asked == wish)
                return;
            m_Asked = wish;
            m_Editor.m_Maker->Ask(std::move(wish));
        }

        NoxUI::UICursorShape GetCursorShape(const NoxUI::UIVec2&) const override
        {
            const std::optional<Border>& border = m_Drag ? m_Drag : m_Hover;
            if (!border)
                return NoxUI::UICursorShape::Default;
            const glm::vec2 n = border->Normal, a = glm::abs(n);
            if (a.x > 2.4f * a.y)
                return NoxUI::UICursorShape::ResizeEW;
            if (a.y > 2.4f * a.x)
                return NoxUI::UICursorShape::ResizeNS;
            return n.x * n.y > 0.0f ? NoxUI::UICursorShape::ResizeNWSE : NoxUI::UICursorShape::ResizeNESW;
        }

        bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
        {
            m_Pointer = e.Position;
            m_From = e.Position;
            m_Moved = false;
            m_Drag.reset();
            if (e.Button == 1)
                if (std::optional<Border> border = BorderAt(e.Position); border && !m_Let)
                {
                    for (const VoxelBiome& biome : m_Editor.m_Data.Biomes)
                        border->Shares.push_back(biome.Share);
                    m_Drag = std::move(border);
                    return true;
                }
            m_Panning = true;
            m_PanFrom = e.Position - m_View.Pan;
            return true;
        }

        bool OnPointerMove(const NoxUI::UIPointerEvent& e) override
        {
            m_Pointer = e.Position;
            m_Inside = true;
            if (glm::length(e.Position - m_From) > 3.0f)
                m_Moved = true;
            if (m_Drag)
            {
                // Along the way across the border: from the biome that loses, towards the one that gains.
                const double metres = glm::dot(e.Position - m_From, -m_Drag->Normal) * MetersPerPixel();
                m_Drag->Cells = metres / std::max(m_Editor.m_Data.BiomeSize, 1.0f);
                return true;
            }
            if (m_Panning)
            {
                if (m_Moved)
                    m_View.Pan = e.Position - m_PanFrom;
                return true;
            }
            m_Hover = m_Let ? std::nullopt : BorderAt(e.Position);
            return true;
        }

        bool OnPointerUp(const NoxUI::UIPointerEvent& e) override
        {
            m_Pointer = e.Position;
            if (m_Drag)
            {
                if (m_Moved)
                    m_Let = m_Drag; // (its last place may still be on the way)
                m_Drag.reset();
                m_Hover.reset();
                m_Asked.reset();
                return true;
            }
            size_t biome;
            float height;
            m_Inside = true;
            if (m_Panning && !m_Moved && e.Button == 1 && Under(biome, height))
                m_Editor.SelectBiome(biome);
            m_Panning = false;
            return true;
        }

        bool OnPointerLeave(const NoxUI::UIPointerEvent& e) override
        {
            m_Inside = false;
            m_Hover.reset();
            return UIElement::OnPointerLeave(e);
        }

        bool OnMouseWheel(const NoxUI::UIPointerEvent& e) override
        {
            if (!m_Drag)
                m_View.ZoomAt(GetBounds(), e.Position, e.ScrollDelta.y, 1.2f);
            m_Hover.reset();
            return true;
        }

    protected:
        void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme&) override
        {
            const NoxUI::UIRect b = GetBounds();
            if (b.Width() <= 1.0f || b.Height() <= 1.0f)
                return;
            d.PushClipRect(b.Min, b.Max);
            d.AddRoundedRect(b.Min, b.Max, NoxUI::ThemeColor("SheetCanvas", { 0.075f, 0.075f, 0.080f, 1.0f }));
            const glm::vec4 text = NoxUI::ThemeColor("Text", { 0.96f, 0.96f, 0.97f, 1.0f }), bar = NoxUI::ThemeColor("WorkArea", { 0.16f, 0.18f, 0.22f, 1.0f });
            if (m_Texture != NoxUI::kInvalidTextureID && m_Error.empty())
            {
                const glm::vec2 low = m_View.ToScreen(b, glm::vec2(m_Shown.Corner));
                const glm::vec2 high = m_View.ToScreen(b, glm::vec2(m_Shown.Corner + glm::dvec2(m_Shown.Width, m_Shown.Height) * m_Shown.MetersPerPixel));
                d.AddTexturedQuad(low, high, m_Texture);
                for (const VoxelBiomeTerrain::LandmarkPlace& place : m_Landmarks)
                {
                    const glm::vec2 at = glm::round(m_View.ToScreen(b, (glm::vec2(place.Voxel) + 0.5f) * m_Editor.m_VoxelSize));
                    d.AddRoundedRect(at - 14.0f, at + 14.0f, bar, glm::vec4(14.0f));
                    NoxUI::UISvgIcons::Get().Draw(d, "lucide:house", at - 8.0f, at + 8.0f, text);
                }
            }
            else if (!m_Error.empty())
            {
                const std::string words = "No map: " + m_Error;
                const NoxUI::UIVec2 size = NoxUI::UILabel::MeasureText(words, nullptr, 15.0f);
                d.AddText(words, nullptr, glm::round(b.Center() - size * 0.5f), 15.0f, NoxUI::ThemeColor("Warning", { 1.0f, 0.8f, 0.4f, 1.0f }));
            }
            if (const std::optional<Border>& border = m_Drag ? m_Drag : m_Hover)
                PaintGrip(d, *border, text, bar);
            d.PopClipRect();
        }

    private:
        // A place where two biomes meet: what lies on either side (Normal: from From's side to To's, on the screen).
        struct Border
        {
            size_t From = 0, To = 0;
            glm::vec2 Normal{ 1.0f, 0.0f };
            double Cells = 0.0;
            std::vector<float> Shares; // when the drag began
        };

        std::optional<size_t> PixelAt(const glm::vec2& screen) const
        {
            if (m_Shown.Width <= 0 || !m_Error.empty())
                return std::nullopt;
            const glm::dvec2 at = (glm::dvec2(m_View.ToGraph(GetBounds(), screen)) - m_Shown.Corner) / m_Shown.MetersPerPixel;
            if (at.x < 0.0 || at.y < 0.0 || at.x >= m_Shown.Width || at.y >= m_Shown.Height)
                return std::nullopt;
            return static_cast<size_t>(at.x) + static_cast<size_t>(at.y) * static_cast<size_t>(m_Shown.Width);
        }

        std::optional<Border> BorderAt(const glm::vec2& screen) const
        {
            const std::optional<size_t> here = PixelAt(screen);
            if (!here)
                return std::nullopt;
            constexpr int Near = 7, Around = 16;
            const int cx = static_cast<int>(*here % static_cast<size_t>(m_Shown.Width)), cy = static_cast<int>(*here / static_cast<size_t>(m_Shown.Width));
            auto biome = [&](int x, int y) -> int
            {
                return x < 0 || y < 0 || x >= m_Shown.Width || y >= m_Shown.Height ? -1 : m_Shown.Biomes[x + static_cast<size_t>(y) * m_Shown.Width];
            };
            Border border;
            border.From = m_Shown.Biomes[*here];
            int nearest = Near * Near + 1;
            for (int y = -Near; y <= Near; ++y)
                for (int x = -Near; x <= Near; ++x)
                    if (const int other = biome(cx + x, cy + y); other >= 0 && other != static_cast<int>(border.From) && x * x + y * y < nearest)
                    {
                        nearest = x * x + y * y;
                        border.To = static_cast<size_t>(other);
                    }
            if (nearest > Near * Near || border.From >= m_Editor.m_Data.Biomes.size() || border.To >= m_Editor.m_Data.Biomes.size())
                return std::nullopt;
            // The way across: from the middle of one side to the middle of the other.
            glm::vec2 from(0.0f), to(0.0f);
            int fromCount = 0, toCount = 0;
            for (int y = -Around; y <= Around; ++y)
                for (int x = -Around; x <= Around; ++x)
                {
                    if (x * x + y * y > Around * Around)
                        continue;
                    const int other = biome(cx + x, cy + y);
                    if (other == static_cast<int>(border.From))
                        from += glm::vec2(x, y), ++fromCount;
                    else if (other == static_cast<int>(border.To))
                        to += glm::vec2(x, y), ++toCount;
                }
            const glm::vec2 across = to / static_cast<float>(std::max(toCount, 1)) - from / static_cast<float>(std::max(fromCount, 1));
            if (glm::length(across) < 0.5f)
                return std::nullopt;
            border.Normal = glm::normalize(across);
            return border;
        }

        void Give(const std::vector<float>& shares)
        {
            for (size_t b = 0; b < shares.size(); ++b)
                m_Editor.m_Data.Biomes[b].Share = std::round(shares[b] * 100.0f) / 100.0f;
            m_Editor.Changed();
        }

        // A round grip on the border with an arrow each way, and beside it what each side has.
        void PaintGrip(NoxUI::UIDrawList& d, const Border& border, const glm::vec4& text, const glm::vec4& bar) const
        {
            const glm::vec2 at = glm::round(m_Pointer), n = border.Normal, along(-n.y, n.x);
            d.AddRoundedRect(at - 9.0f, at + 9.0f, text, glm::vec4(9.0f), 3.0f, bar);
            for (const float way : { -1.0f, 1.0f })
            {
                const glm::vec2 tip = at + n * (way * 21.0f), back = at + n * (way * 15.0f);
                for (const float side : { -1.0f, 1.0f })
                    for (const auto& [width, color] : { std::pair{ 5.0f, bar }, std::pair{ 2.0f, text } })
                    {
                        const glm::vec2 a = tip, c = back + along * (side * 6.0f), third = (c - a) / 3.0f;
                        d.AddBezier(a, a + third, a + third * 2.0f, c, width, color);
                    }
            }
            const NoxUI::UIRect b = GetBounds();
            struct Part { glm::vec4 Color; std::string Words; float Width; };
            std::vector<Part> parts;
            float width = 10.0f;
            for (const size_t biome : { border.From, border.To })
            {
                Part part{ HexColor(m_Editor.m_Data.Biomes[biome].Color), std::format("{} {:.0f} %", m_Editor.m_Data.Biomes[biome].Name, m_Editor.Percent(biome)), 0.0f };
                part.Width = NoxUI::UILabel::MeasureText(part.Words, nullptr, 14.0f).x;
                width += 18.0f + part.Width + 12.0f;
                parts.push_back(std::move(part));
            }
            glm::vec2 corner = glm::round(at + glm::vec2(-width * 0.5f, 32.0f));
            corner.x = std::clamp(corner.x, b.Min.x + 6.0f, std::max(b.Max.x - width - 6.0f, b.Min.x + 6.0f));
            if (corner.y + 30.0f > b.Max.y - 6.0f)
                corner.y = at.y - 62.0f;
            d.AddRoundedRect(corner, corner + glm::vec2(width, 30.0f), bar, glm::vec4(6.0f));
            float x = corner.x + 10.0f;
            for (const Part& part : parts)
            {
                d.AddRoundedRect({ x, corner.y + 9.0f }, { x + 12.0f, corner.y + 21.0f }, part.Color, glm::vec4(3.0f));
                d.AddText(part.Words, nullptr, { x + 18.0f, corner.y + 6.0f }, 14.0f, text);
                x += 18.0f + part.Width + 12.0f;
            }
        }

        WorldGeneratorEditor& m_Editor;
        NoxUI::UIPanZoom m_View;
        bool m_FitPending = true, m_Panning = false, m_Moved = false, m_Inside = false;
        glm::vec2 m_Pointer{ 0.0f }, m_From{ 0.0f }, m_PanFrom{ 0.0f };
        std::optional<Border> m_Hover, m_Drag;
        std::optional<Border> m_Let; // let go: until the map of its last place is there
        std::optional<MapMaker::Wish> m_Asked;
        VoxelWorldGenMap m_Shown;
        std::vector<VoxelBiomeTerrain::LandmarkPlace> m_Landmarks;
        std::string m_Error;
        NoxUI::UITextureID m_Texture = NoxUI::kInvalidTextureID;
    };

    namespace
    {
        // A line as long as a round number of metres.
        class ScaleBar final : public NoxUI::UIElement
        {
        public:
            explicit ScaleBar(std::function<double()> metresPerPixel) : m_MetersPerPixel(std::move(metresPerPixel))
            {
                WidthMode = HeightMode = NoxUI::UISizeMode::Fixed;
                FixedSize = { 190.0f, 28.0f };
                HitTestMode = NoxUI::UIHitTestMode::None;
            }

        protected:
            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme&) override
            {
                const NoxUI::UIRect b = GetBounds();
                const double metres = m_MetersPerPixel(), most = 110.0 * metres;
                double length = std::pow(10.0, std::floor(std::log10(most)));
                for (const double step : { 5.0, 2.0 })
                    if (length * step <= most)
                    {
                        length *= step;
                        break;
                    }
                const glm::vec4 color = NoxUI::ThemeColor("Text", { 0.96f, 0.96f, 0.97f, 1.0f });
                const float width = static_cast<float>(length / metres), y = std::round(b.Center().y);
                d.AddRoundedRect({ b.Min.x + 8.0f, y - 1.5f }, { b.Min.x + 8.0f + width, y + 1.5f }, color, glm::vec4(1.5f));
                const std::string words = length >= 1000.0 ? std::format("{:.0f} km", length / 1000.0) : std::format("{:.0f} m", length);
                d.AddText(words, nullptr, { b.Min.x + 18.0f + width, b.Min.y + 5.0f }, 14.0f, color);
            }

        private:
            std::function<double()> m_MetersPerPixel;
        };

        Ref<NoxUI::UIButton> RowIcon(const char* icon, const std::string& tooltip, std::function<void()> onClick)
        {
            Ref<NoxUI::UIButton> button(new NoxUI::UIButton("", std::move(onClick)));
            button->Icon = icon;
            button->AutoIcon = false;
            button->IconReplacesText = true;
            button->StyleClasses = { "RowIcon" };
            button->Tooltip = tooltip;
            return button;
        }
    }

    // ---- Data ------------------------------------------------------------------------------------------------------------------------------

    WorldGeneratorEditor::WorldGeneratorEditor(AssetHandle handle, SceneWorld sceneWorld)
        : Asset2DEditor(handle, "WorldGeneratorEditor"), m_SceneWorld(std::move(sceneWorld)), m_Maker(std::make_unique<MapMaker>())
    {
        Load();
        if (m_SceneWorld)
            m_SceneWorld(m_Seed, m_VoxelSize);
    }

    WorldGeneratorEditor::~WorldGeneratorEditor() = default;

    bool WorldGeneratorEditor::Deserialize(const std::string& text, std::string* error)
    {
        VoxelWorldGen data;
        std::string why;
        if (!VoxelWorldGen::Deserialize(text, data, why))
        {
            if (error)
                *error = why;
            return false;
        }
        m_Data = std::move(data);
        return true;
    }

    // A change makes every world of the asset again: once it rests, not with each step of a slider.
    void WorldGeneratorEditor::ApplyToAsset()
    {
        m_PublishPending = true;
        m_PublishAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(600);
    }

    void WorldGeneratorEditor::PublishToWorlds()
    {
        m_PublishPending = false;
        if (auto* asset = AssetManager::FindLoadedAsset<VoxelWorldGenAsset>(m_Handle); asset && *asset->Data != m_Data)
            asset->Data = std::make_shared<const VoxelWorldGen>(m_Data);
    }

    bool WorldGeneratorEditor::WriteFile(const std::filesystem::path& path) const { return VoxelWorldGenAsset::Save(path, m_Data); }

    void WorldGeneratorEditor::Save()
    {
        Asset2DEditor::Save();
        PublishToWorlds();
    }

    bool WorldGeneratorEditor::RevertToDisk()
    {
        const bool reverted = Asset2DEditor::RevertToDisk();
        PublishToWorlds(); // (the window may close now)
        return reverted;
    }

    void WorldGeneratorEditor::DataReplaced()
    {
        auto keep = [](size_t& index, size_t count) { index = std::min(index, count > 0 ? count - 1 : 0); };
        keep(m_Biome, m_Data.Biomes.size());
        keep(m_Layer, Biome() ? Biome()->Scatter.size() : 0);
        keep(m_Material, m_Data.Materials.size());
        keep(m_Landmark, m_Data.Landmarks.size());
        keep(m_Ore, m_Data.Ores.size());
    }

    void WorldGeneratorEditor::UpdateEditor()
    {
        m_Map->Follow();
        if (m_PublishPending && !m_Map->Dragging() && std::chrono::steady_clock::now() >= m_PublishAt)
            PublishToWorlds();
    }

    // ---- Edits -----------------------------------------------------------------------------------------------------------------------------

    float WorldGeneratorEditor::Percent(size_t biome) const
    {
        float total = 0.0f;
        for (const VoxelBiome& each : m_Data.Biomes)
            total += std::max(each.Share, 0.0f);
        return biome < m_Data.Biomes.size() && total > 0.0f ? 100.0f * std::max(m_Data.Biomes[biome].Share, 0.0f) / total : 0.0f;
    }

    void WorldGeneratorEditor::SetPercent(size_t biome, float percent)
    {
        const size_t count = m_Data.Biomes.size();
        if (biome >= count)
            return;
        std::vector<float> parts;
        float others = 0.0f;
        for (size_t b = 0; b < count; ++b)
        {
            parts.push_back(Percent(b));
            others += b == biome ? 0.0f : parts[b];
        }
        // (The others all at 0: they share what is left evenly.)
        percent = count == 1 ? 100.0f : std::clamp(percent, 0.0f, 100.0f);
        for (size_t b = 0; b < count; ++b)
        {
            const float value = b == biome ? percent : (100.0f - percent) * (others > 0.0f ? parts[b] / others : 1.0f / static_cast<float>(count - 1));
            m_Data.Biomes[b].Share = std::round(value * 100.0f) / 100.0f;
        }
        Changed();
    }

    void WorldGeneratorEditor::SelectBiome(size_t biome)
    {
        if (biome == m_Biome)
            return;
        m_Biome = biome;
        m_Layer = 0;
        m_Rebuild = true;
    }

    void WorldGeneratorEditor::AddBiome()
    {
        // Like the picked one, in a colour of its own (none of them blue: that is the map's water); both share what it had.
        static constexpr const char* Colors[] = { "#8a6fc0", "#b0563c", "#5fb3a1", "#d98fb0", "#9aa34a", "#c98a4a", "#6f7f95" };
        VoxelBiome added;
        if (const VoxelBiome* from = Biome())
        {
            added = *from;
            m_Data.Biomes[m_Biome].Share = added.Share = from->Share * 0.5f;
        }
        else
            added.Name = "Biome";
        added.Name = UniqueName(added.Name, NamesOf(m_Data.Biomes));
        for (const char* color : Colors)
            if (std::none_of(m_Data.Biomes.begin(), m_Data.Biomes.end(), [&](const VoxelBiome& biome) { return biome.Color == color; }))
            {
                added.Color = color;
                break;
            }
        const size_t at = m_Data.Biomes.empty() ? 0 : m_Biome + 1;
        m_Data.Biomes.insert(m_Data.Biomes.begin() + static_cast<ptrdiff_t>(at), std::move(added));
        m_Biome = at;
        m_Layer = 0;
        Changed(true);
    }

    void WorldGeneratorEditor::RemoveBiome()
    {
        if (!Biome() || m_Data.Biomes.size() < 2)
            return;
        const std::string name = Biome()->Name;
        const float share = Biome()->Share;
        m_Data.Biomes.erase(m_Data.Biomes.begin() + static_cast<ptrdiff_t>(m_Biome));
        if (std::all_of(m_Data.Biomes.begin(), m_Data.Biomes.end(), [](const VoxelBiome& biome) { return biome.Share <= 0.0f; }))
            m_Data.Biomes[0].Share = std::max(share, 1.0f); // (a world needs one)
        if (m_Data.StartBiome == name)
            m_Data.StartBiome.clear();
        for (VoxelLandmark& landmark : m_Data.Landmarks)
            if (landmark.Biome == name)
                landmark.Biome.clear();
        DataReplaced();
        m_Layer = 0;
        Changed(true);
    }

    std::vector<std::string> WorldGeneratorEditor::MaterialNames() const { return NamesOf(m_Data.Materials); }

    // ---- Panels ----------------------------------------------------------------------------------------------------------------------------

    Ref<NoxUI::UIElement> WorldGeneratorEditor::BuildMapPanel()
    {
        using namespace PanelChrome;
        auto stage = NoxUI::MakeUI<NoxUI::UIOverlayBox>();
        stage->WidthMode = NoxUI::UISizeMode::Fill;
        stage->HeightMode = NoxUI::UISizeMode::Fill;
        m_Map = Ref<MapCanvas>(new MapCanvas(*this));
        stage->AddChild(m_Map);

        auto top = Row("ViewportBarRow", 6.0f, false);
        top->VAlign = NoxUI::UIAlignment::Start;
        top->AddChild(Group("ViewportBar", {
            ToggleButton("ViewportBarButton", "Biomes", nullptr, "Which biome lies where. Drag a border between two of them to give one more of the world.", false,
                         [this]() { return !m_HeightLook; }, [this](bool) { m_HeightLook = false; }),
            ToggleButton("ViewportBarButton", "Height", nullptr, "How high the land is: dark is low, light is high.", false,
                         [this]() { return m_HeightLook; }, [this](bool) { m_HeightLook = true; }) }));
        top->AddChild(Filler());
        const Ref<NoxUI::UIDragScalar> seed = NoxUI::UIPropertyRows::IntField([this]() { return m_Seed; }, [this](int v) { m_Seed = v; }, 0, 999999);
        seed->ShowFill = false;
        seed->WidthMode = NoxUI::UISizeMode::Fixed;
        seed->FixedSize = { 84.0f, 28.0f };
        seed->Tooltip = "The seed the map is made from: another number is another world of the same kind. The game's own is Seed on its Voxel World.";
        top->AddChild(Group("ViewportBar", { Text("Seed", "ViewportBarText"), seed,
            Button("ViewportBarButton", "Another Seed", "lucide:dices", "Another Seed: the map of another world.", true, [this]()
            {
                static std::mt19937 random{ std::random_device{}() };
                m_Seed = static_cast<int32_t>(random() % 100000u);
            }),
            Button("ViewportBarButton", "Scene's Seed", "lucide:locate-fixed", "Scene's Seed: the map of the open scene's Voxel World.", true, [this]()
            {
                if (m_SceneWorld)
                    m_SceneWorld(m_Seed, m_VoxelSize);
            }),
            Button("ViewportBarButton", "Fit", "lucide:maximize", "Fit: 900 metres around the start.", true, [this]() { m_Map->FitView(); }) }));
        stage->AddChild(top);

        auto bottom = Row("ViewportBarRow", 6.0f, false);
        bottom->VAlign = NoxUI::UIAlignment::End;
        bottom->AddChild(Group("ViewportBar", { Ref<NoxUI::UIElement>(new ScaleBar([this]() { return m_Map->MetersPerPixel(); })) }));
        bottom->AddChild(Filler());
        auto words = Text("", "ViewportBarText");
        const Ref<NoxUI::UIStackBox> readout = Group("ViewportBar", { Ref<NoxUI::UIElement>(new ColorChip([this]()
        {
            size_t biome;
            float height;
            return m_Map->Under(biome, height) ? HexColor(m_Data.Biomes[biome].Color) : glm::vec4(0.0f);
        })), words });
        NoxUI::AppendSync(*m_Map, [this, raw = words.get(), box = readout.get()]()
        {
            size_t biome;
            float height;
            const bool shown = m_Map->Under(biome, height);
            box->Visibility = shown ? NoxUI::UIVisibility::Visible : NoxUI::UIVisibility::Hidden;
            if (shown)
                raw->Text = std::format("{}   {:.1f} m {}", m_Data.Biomes[biome].Name, std::abs(height - m_Data.WaterLevel), m_Data.Water && height < m_Data.WaterLevel ? "deep" : height < m_Data.WaterLevel ? "low" : "high");
        });
        bottom->AddChild(readout);
        stage->AddChild(bottom);
        return stage;
    }

    void WorldGeneratorEditor::BuildPanels(NoxUI::UIStackBox&)
    {
        using namespace PanelChrome;
        auto tools = Row("PanelToolbar");
        tools->AddChild(ToolButton("Add Biome", "lucide:plus", "A new biome like the picked one; the two share what it had.", false, [this]() { AddBiome(); }));
        const Ref<NoxUI::UIButton> remove = ToolButton("Delete", "lucide:trash-2", "Remove the picked biome; the others take its place.", false, [this]() { RemoveBiome(); });
        NoxUI::AppendSync(*remove, [this, raw = remove.get()]() { raw->SetEnabled(m_Data.Biomes.size() > 1); });
        tools->AddChild(remove);
        const auto [worldPanel, world] = MakeColumn(tools);
        m_World = world;
        const auto [biomePanel, details] = MakeColumn();
        m_Details = details;

        using NoxUI::UIDockDropZone;
        m_Layout.AddPanel("Map", BuildMapPanel(), UIDockDropZone::Center, {}, 0.5f, "The land seen from above; drag the borders between the biomes");
        m_Layout.AddPanel("World", worldPanel, UIDockDropZone::Left, "Map", 0.27f, "The biomes' shares, rivers, colours and buildings");
        m_Layout.AddPanel("Biome", biomePanel, UIDockDropZone::Right, "Map", 0.36f, "The picked biome's land, ground and plants");
    }

    void WorldGeneratorEditor::RebuildDetails()
    {
        BuildWorld();
        BuildBiome();
    }

    void WorldGeneratorEditor::PickRow(NoxUI::UIPropertyRows& rows, const std::string& label, std::vector<std::string> names, size_t* picked,
                                       std::function<void()> add, std::function<void()> remove, const std::string& tooltip)
    {
        const bool any = !names.empty();
        if (!any)
            names.push_back("None");
        Ref<NoxUI::UIDropdown> list(new NoxUI::UIDropdown(rows.GetContext(), std::move(names), static_cast<int>(*picked), [this, picked, any](int index)
        {
            if (any && index >= 0)
                *picked = static_cast<size_t>(index);
            m_Rebuild = true;
        }));
        list->WidthMode = NoxUI::UISizeMode::Fill;
        const Ref<NoxUI::UIButton> trash = RowIcon("lucide:trash-2", "Remove it", std::move(remove));
        trash->SetEnabled(any);
        rows.Row(label, { list, RowIcon("lucide:plus", "Add another", std::move(add)), trash }, tooltip);
    }

    void WorldGeneratorEditor::NameRow(NoxUI::UIPropertyRows& rows, std::string value, std::function<void(const std::string&)> set, const std::string& tooltip)
    {
        rows.Row("Name", NoxUI::MakeUI<CommitTextInput>(std::move(value), "", [this, set = std::move(set)](const std::string& text)
        {
            if (!text.empty())
                set(text);
            Changed(true);
        }), tooltip);
    }

    void WorldGeneratorEditor::ColorList(NoxUI::UIPropertyRows& rows, const std::string& label, std::function<std::vector<std::string>*()> list,
                                         const std::string& tooltip)
    {
        const std::vector<std::string>* entries = list();
        for (size_t i = 0; entries && i < entries->size(); ++i)
        {
            std::vector<std::string> names = MaterialNames();
            const auto found = std::find(names.begin(), names.end(), (*entries)[i]);
            const int index = static_cast<int>(found - names.begin());
            if (found == names.end())
                names.push_back((*entries)[i] + " (missing)");
            Ref<NoxUI::UIDropdown> pick(new NoxUI::UIDropdown(rows.GetContext(), std::move(names), index, [this, list, i](int picked)
            {
                std::vector<std::string>* values = list();
                if (values && i < values->size() && picked >= 0 && picked < static_cast<int>(m_Data.Materials.size()))
                    (*values)[i] = m_Data.Materials[static_cast<size_t>(picked)].Name;
                Changed(true);
            }));
            pick->WidthMode = NoxUI::UISizeMode::Fill;
            Ref<NoxUI::UIElement> chip(new ColorChip([this, list, i]()
            {
                if (const std::vector<std::string>* values = list(); values && i < values->size())
                    for (const VoxelGenMaterial& material : m_Data.Materials)
                        if (material.Name == (*values)[i])
                            return HexColor(material.Color);
                return glm::vec4(0.0f);
            }));
            rows.Row(i == 0 ? label : "", { chip, pick, RowIcon("lucide:trash-2", "Leave this colour out", [this, list, i]()
            {
                if (std::vector<std::string>* values = list(); values && i < values->size())
                    values->erase(values->begin() + static_cast<ptrdiff_t>(i));
                Changed(true);
            }) }, tooltip);
        }
        Ref<NoxUI::UIButton> add(new NoxUI::UIButton("Add Color", [this, list]()
        {
            if (std::vector<std::string>* values = list(); values && !m_Data.Materials.empty())
                values->push_back(values->empty() ? m_Data.Materials[0].Name : values->back());
            Changed(true);
        }));
        add->Icon = "lucide:plus";
        add->AutoIcon = false;
        add->WidthMode = NoxUI::UISizeMode::Fill;
        rows.Row(!entries || entries->empty() ? label : "", add, tooltip);
    }

    void WorldGeneratorEditor::ModelList(NoxUI::UIPropertyRows& rows, std::function<std::vector<std::string>*()> list)
    {
        const char* tooltip = "MagicaVoxel files from the project's Assets folder; the seed picks one for each place. One listed twice comes up twice as often.";
        const std::vector<std::string>* entries = list();
        for (size_t i = 0; entries && i < entries->size(); ++i)
        {
            auto name = PanelChrome::Text(std::filesystem::path((*entries)[i]).stem().string(), "PopoverValue");
            name->WidthMode = NoxUI::UISizeMode::Fill;
            name->Tooltip = (*entries)[i];
            rows.Row(i == 0 ? "Models" : "", { name, RowIcon("lucide:trash-2", "Leave this model out", [this, list, i]()
            {
                if (std::vector<std::string>* values = list(); values && i < values->size())
                    values->erase(values->begin() + static_cast<ptrdiff_t>(i));
                Changed(true);
            }) }, tooltip);
        }
        Ref<NoxUI::UIButton> add(new NoxUI::UIButton("Add Models", [this, list]()
        {
            const std::filesystem::path assets = Project::GetActiveAssetDirectory();
            Utility::OpenFilesAsync("MagicaVoxel Model\0vox\0", assets.string(), [this, list, assets, alive = std::weak_ptr<int>(m_Alive)](std::vector<std::string> files)
            {
                std::vector<std::string>* values = alive.expired() ? nullptr : list();
                if (!values || files.empty())
                    return;
                size_t outside = 0;
                for (const std::string& file : files)
                {
                    std::error_code error;
                    const std::string relative = std::filesystem::relative(file, assets, error).generic_string();
                    if (error || relative.empty() || relative.starts_with(".."))
                        ++outside;
                    else
                        values->push_back(relative);
                }
                if (outside > 0 && Notify)
                    Notify({ NoxUI::UINotificationSeverity::Warning, "Not every model was added", "Models must be in the project's Assets folder." });
                Changed(true);
            });
        }));
        add->Icon = "lucide:plus";
        add->AutoIcon = false;
        add->WidthMode = NoxUI::UISizeMode::Fill;
        rows.Row(!entries || entries->empty() ? "Models" : "", add, tooltip);
    }

    void WorldGeneratorEditor::BuildWorld()
    {
        m_World->ClearChildren();
        NoxUI::UIPropertyRows all(m_World, NoxUI::UIContext::GetCurrent());
        // A row's value in the data, looked up anew each time (undo puts other data there).
        auto slider = [this](NoxUI::UIPropertyRows& rows, const char* label, float VoxelWorldGen::*field, float min, float max, const char* format, const char* tooltip, float scale = 1.0f)
        {
            return rows.Slider(label, [this, field, scale]() { return m_Data.*field * scale; }, [this, field, scale](float v) { m_Data.*field = v / scale; Changed(); }, min, max, format, tooltip);
        };

        NoxUI::UIPropertyRows biomes = all.Section("Biomes", true, m_Expanded.Get(), "How much of the world each biome covers.");
        for (size_t i = 0; i < m_Data.Biomes.size(); ++i)
        {
            auto row = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 8.0f);
            row->WidthMode = NoxUI::UISizeMode::Fill;
            row->AddChild(Ref<NoxUI::UIElement>(new ColorChip([this, i]() { return i < m_Data.Biomes.size() ? HexColor(m_Data.Biomes[i].Color) : glm::vec4(0.0f); })));
            Ref<NoxUI::UIButton> name = PanelChrome::ToolButton(m_Data.Biomes[i].Name, nullptr, "Show it in the Biome panel.", false, [this, i]() { SelectBiome(i); });
            name->AlignStart = true;
            name->WidthMode = NoxUI::UISizeMode::Fill;
            PanelChrome::SyncOn(name, [this, i]() { return i == m_Biome; });
            row->AddChild(name);
            const Ref<NoxUI::UIDragScalar> share = NoxUI::UIPropertyRows::SliderField(Percent(i), 0.0f, 100.0f, [this, i](float v) { SetPercent(i, v); });
            share->Format = "{:.0f} %";
            share->Tooltip = "Its share of the world: the others grow or shrink with it. Or drag its borders on the map.";
            share->WidthMode = NoxUI::UISizeMode::Fill;
            NoxUI::AppendSync(*share, [this, i, raw = share.get()]() { if (!raw->IsInteracting()) raw->Value = Percent(i); });
            row->AddChild(share);
            biomes.GetBody()->AddChild(row);
        }

        NoxUI::UIPropertyRows land = all.Section("Land", true, m_Expanded.Get());
        slider(land, "Biome Size", &VoxelWorldGen::BiomeSize, 40.0f, 1000.0f, "{:.0f} m", "About how wide one area of a biome is.");
        slider(land, "Blend", &VoxelWorldGen::BiomeBlend, 0.0f, 200.0f, "{:.0f} m", "How wide the land changes from one biome to the next.");
        slider(land, "Winding", &VoxelWorldGen::BorderWarp, 0.0f, 200.0f, "{:.0f} m", "How far the borders wind from a straight line.");
        std::vector<std::string> starts = NamesOf(m_Data.Biomes);
        starts.insert(starts.begin(), "Any");
        land.Choice("Start Biome", std::move(starts), [this]()
        {
            for (size_t b = 0; b < m_Data.Biomes.size(); ++b)
                if (m_Data.Biomes[b].Name == m_Data.StartBiome)
                    return static_cast<int>(b) + 1;
            return 0;
        }, [this](int v) { m_Data.StartBiome = v > 0 && v <= static_cast<int>(m_Data.Biomes.size()) ? m_Data.Biomes[static_cast<size_t>(v) - 1].Name : std::string(); Changed(); },
            "The biome in the middle of the world, whatever the seed.");

        NoxUI::UIPropertyRows water = all.Section("Water", true, m_Expanded.Get());
        water.Check("Water", [this]() { return m_Data.Water; }, [this](bool v) { m_Data.Water = v; Changed(); }, "Low land lies under water. The water itself is the scene's Water plane, at this height.");
        slider(water, "Water Level", &VoxelWorldGen::WaterLevel, -20.0f, 40.0f, "{:.1f} m", "How high the water stands.");
        slider(water, "River Distance", &VoxelWorldGen::RiverSpacing, 0.0f, 1000.0f, "{:.0f} m", "From one river to the next. 0: no rivers.");
        slider(water, "River Width", &VoxelWorldGen::RiverWidth, 1.0f, 60.0f, "{:.1f} m", "How wide the rivers are.");
        slider(water, "River Depth", &VoxelWorldGen::RiverDepth, 0.2f, 15.0f, "{:.1f} m", "How deep the rivers are.");
        slider(water, "River Bank", &VoxelWorldGen::RiverBank, 0.0f, 80.0f, "{:.0f} m", "How far from the water the land slopes down to it.");

        NoxUI::UIPropertyRows caves = all.Section("Caves", false, m_Expanded.Get());
        slider(caves, "Caves", &VoxelWorldGen::CaveAmount, 0.0f, 100.0f, "{:.0f} %", "How much of the ground is hollow. 0: none.", 100.0f);
        slider(caves, "Below Ground", &VoxelWorldGen::CaveTopDepth, 0.0f, 40.0f, "{:.1f} m", "Caves stay at least this far under the surface.");

        NoxUI::UIPropertyRows colors = all.Section("Colors", false, m_Expanded.Get(), "The colours the ground is made of.");
        PickRow(colors, "Color", MaterialNames(), &m_Material, [this]()
        {
            VoxelGenMaterial added;
            if (const VoxelGenMaterial* from = Material())
                added = *from;
            else
                added.Name = "Color";
            added.Name = UniqueName(added.Name, MaterialNames());
            m_Data.Materials.push_back(added);
            m_Material = m_Data.Materials.size() - 1;
            Changed(true);
        }, [this]()
        {
            if (!Material())
                return;
            // (Out of every list too: a name that is no colour makes the generator unusable.)
            const std::string name = Material()->Name;
            for (VoxelBiome& biome : m_Data.Biomes)
                for (std::vector<std::string>* list : { &biome.Surface, &biome.Soil, &biome.Rock, &biome.Shore })
                    std::erase(*list, name);
            std::erase_if(m_Data.Ores, [&](const VoxelGenOre& ore) { return ore.Material == name; });
            m_Data.Materials.erase(m_Data.Materials.begin() + static_cast<ptrdiff_t>(m_Material));
            DataReplaced();
            Changed(true);
        }, "The colour shown below.");
        if (Material())
        {
            NameRow(colors, Material()->Name, [this, at = m_Material](const std::string& text)
            {
                if (at >= m_Data.Materials.size())
                    return;
                const std::string old = m_Data.Materials[at].Name, name = UniqueName(text, NamesOf(m_Data.Materials, at));
                m_Data.Materials[at].Name = name;
                for (VoxelBiome& biome : m_Data.Biomes)
                    for (std::vector<std::string>* list : { &biome.Surface, &biome.Soil, &biome.Rock, &biome.Shore })
                        std::replace(list->begin(), list->end(), old, name);
                for (VoxelGenOre& ore : m_Data.Ores)
                    if (ore.Material == old)
                        ore.Material = name;
            }, "What the biomes call it.");
            Ref<NoxUI::UIColorEdit> edit(new NoxUI::UIColorEdit(colors.GetContext(), HexColor(Material()->Color), [this](const NoxUI::UIColor& color)
            {
                if (Material())
                    Material()->Color = NoxUI::UIColorPicker::FormatHex(color, false);
                Changed();
            }));
            edit->ShowAlpha = false;
            edit->WidthMode = NoxUI::UISizeMode::Fill;
            colors.Row("Look", edit, "The voxels' colour.");
            auto part = [&](const char* label, float VoxelGenMaterial::*field, float max, const char* format, const char* tooltip)
            {
                colors.Slider(label, [this, field]() { return Material() ? Material()->*field : 0.0f; }, [this, field](float v) { if (Material()) Material()->*field = v; Changed(); }, 0.0f, max, format, tooltip);
            };
            part("Roughness", &VoxelGenMaterial::Roughness, 1.0f, "{:.2f}", "0: a mirror. 1: dull.");
            part("Metallic", &VoxelGenMaterial::Metallic, 1.0f, "{:.2f}", "1: metal.");
            part("Glow", &VoxelGenMaterial::Emission, 20.0f, "{:.1f}", "Its own light. 0: none.");
            part("Hardness", &VoxelGenMaterial::Hardness, 20.0f, "{:.1f}", "How long digging takes.");
            colors.Row("Footsteps", NoxUI::MakeUI<CommitTextInput>(Material()->FootstepSurface, "None", [this, at = m_Material](const std::string& text)
            {
                if (at < m_Data.Materials.size())
                    m_Data.Materials[at].FootstepSurface = text;
                Changed();
            }), "The surface name footstep sounds go by: Grass, Stone.");
        }

        NoxUI::UIPropertyRows houses = all.Section("Buildings", false, m_Expanded.Get(), "Single models on ground levelled for them.");
        PickRow(houses, "Building", NamesOf(m_Data.Landmarks), &m_Landmark, [this]()
        {
            VoxelLandmark added;
            if (const VoxelLandmark* from = Landmark())
                added = *from;
            else
                added.Name = "Building";
            added.Name = UniqueName(added.Name, NamesOf(m_Data.Landmarks));
            m_Data.Landmarks.push_back(added);
            m_Landmark = m_Data.Landmarks.size() - 1;
            Changed(true);
        }, [this]()
        {
            if (Landmark())
                m_Data.Landmarks.erase(m_Data.Landmarks.begin() + static_cast<ptrdiff_t>(m_Landmark));
            DataReplaced();
            Changed(true);
        }, "The building shown below.");
        if (Landmark())
        {
            NameRow(houses, Landmark()->Name, [this, at = m_Landmark](const std::string& text)
            {
                if (at < m_Data.Landmarks.size())
                    m_Data.Landmarks[at].Name = UniqueName(text, NamesOf(m_Data.Landmarks, at));
            }, "For this list only.");
            ModelList(houses, [this]() { return Landmark() ? &Landmark()->Models : nullptr; });
            auto part = [&](const char* label, float VoxelLandmark::*field, float min, float max, const char* format, const char* tooltip, float scale = 1.0f)
            {
                houses.Slider(label, [this, field, scale]() { return Landmark() ? Landmark()->*field * scale : 0.0f; },
                              [this, field, scale](float v) { if (Landmark()) Landmark()->*field = v / scale; Changed(); }, min, max, format, tooltip);
            };
            std::vector<std::string> where = NamesOf(m_Data.Biomes);
            where.insert(where.begin(), "Any");
            houses.Choice("Biome", std::move(where), [this]()
            {
                for (size_t b = 0; Landmark() && b < m_Data.Biomes.size(); ++b)
                    if (m_Data.Biomes[b].Name == Landmark()->Biome)
                        return static_cast<int>(b) + 1;
                return 0;
            }, [this](int v) { if (Landmark()) Landmark()->Biome = v > 0 && v <= static_cast<int>(m_Data.Biomes.size()) ? m_Data.Biomes[static_cast<size_t>(v) - 1].Name : std::string(); Changed(); },
                "Only in this biome.");
            part("Distance", &VoxelLandmark::Spacing, 0.0f, 2000.0f, "{:.0f} m", "At most one in each square of this size. 0: only the one at the start.");
            part("Chance", &VoxelLandmark::Chance, 0.0f, 100.0f, "{:.0f} %", "How many of the squares have one.", 100.0f);
            part("Level Ground", &VoxelLandmark::FlatRadius, 0.0f, 60.0f, "{:.1f} m", "How far around its middle the ground is flat.");
            part("Ground Blend", &VoxelLandmark::BlendRadius, 0.0f, 120.0f, "{:.1f} m", "How far from its middle the land is as it was.");
            part("Above Water", &VoxelLandmark::MinAboveWater, 0.0f, 20.0f, "{:.1f} m", "Its ground is raised to at least this.");
            houses.Int("Sink", [this]() { return Landmark() ? Landmark()->Sink : 0; }, [this](int v) { if (Landmark()) Landmark()->Sink = v; Changed(); }, 0, 64, "Voxels that go into the ground (a cellar, a foundation).");
            houses.Choice("Turn", { "By the seed", "0\u00b0", "90\u00b0", "180\u00b0", "270\u00b0" }, [this]() { return Landmark() ? std::clamp(Landmark()->Turn, -1, 3) + 1 : 0; },
                          [this](int v) { if (Landmark()) Landmark()->Turn = v - 1; Changed(); }, "Which way it stands.");
            houses.Check("One at Start", [this]() { return Landmark() && Landmark()->AtStart; }, [this](bool v) { if (Landmark()) Landmark()->AtStart = v; Changed(); }, "One stands at the place below, whatever the seed.");
            part("Start X", &VoxelLandmark::StartX, -300.0f, 300.0f, "{:.1f} m", "Metres from the world's middle.");
            part("Start Z", &VoxelLandmark::StartZ, -300.0f, 300.0f, "{:.1f} m", "Metres from the world's middle.");
        }

        NoxUI::UIPropertyRows ores = all.Section("Ores", false, m_Expanded.Get(), "Hidden in the rock: in multiplayer only the server knows where until they are dug free.");
        PickRow(ores, "Ore", NamesOf(m_Data.Ores), &m_Ore, [this]()
        {
            VoxelGenOre added;
            if (const VoxelGenOre* from = Ore())
                added = *from;
            else if (!m_Data.Materials.empty())
                added.Name = "Ore", added.Material = m_Data.Materials.back().Name;
            else
                return;
            added.Name = UniqueName(added.Name, NamesOf(m_Data.Ores));
            m_Data.Ores.push_back(added);
            m_Ore = m_Data.Ores.size() - 1;
            Changed(true);
        }, [this]()
        {
            if (Ore())
                m_Data.Ores.erase(m_Data.Ores.begin() + static_cast<ptrdiff_t>(m_Ore));
            DataReplaced();
            Changed(true);
        }, "The ore shown below.");
        if (Ore())
        {
            NameRow(ores, Ore()->Name, [this, at = m_Ore](const std::string& text)
            {
                if (at < m_Data.Ores.size())
                    m_Data.Ores[at].Name = UniqueName(text, NamesOf(m_Data.Ores, at));
            }, "For this list only.");
            ores.Choice("Color", MaterialNames(), [this]()
            {
                for (size_t m = 0; Ore() && m < m_Data.Materials.size(); ++m)
                    if (m_Data.Materials[m].Name == Ore()->Material)
                        return static_cast<int>(m);
                return 0;
            }, [this](int v) { if (Ore() && v >= 0 && v < static_cast<int>(m_Data.Materials.size())) Ore()->Material = m_Data.Materials[static_cast<size_t>(v)].Name; Changed(); }, "What it is made of.");
            auto part = [&](const char* label, float VoxelGenOre::*field, float min, float max, const char* format, const char* tooltip)
            {
                ores.Slider(label, [this, field]() { return Ore() ? Ore()->*field : 0.0f; }, [this, field](float v) { if (Ore()) Ore()->*field = v; Changed(); }, min, max, format, tooltip);
            };
            part("Pocket Size", &VoxelGenOre::Size, 0.5f, 30.0f, "{:.1f} m", "How large one pocket is.");
            part("Rarity", &VoxelGenOre::Threshold, 0.0f, 1.0f, "{:.2f}", "Towards 1: fewer and smaller pockets.");
            part("Lowest", &VoxelGenOre::MinHeight, -512.0f, 200.0f, "{:.0f} m", "None below this height.");
            part("Highest", &VoxelGenOre::MaxHeight, -512.0f, 200.0f, "{:.0f} m", "None above this height.");
        }
    }

    void WorldGeneratorEditor::BuildBiome()
    {
        m_Details->ClearChildren();
        if (!Biome())
            return;
        NoxUI::UIPropertyRows all(m_Details, NoxUI::UIContext::GetCurrent());
        auto slider = [this](NoxUI::UIPropertyRows& rows, const char* label, float VoxelBiome::*field, float min, float max, const char* format, const char* tooltip, float scale = 1.0f)
        {
            rows.Slider(label, [this, field, scale]() { return Biome() ? Biome()->*field * scale : 0.0f; },
                        [this, field, scale](float v) { if (Biome()) Biome()->*field = v / scale; Changed(); }, min, max, format, tooltip);
        };

        NoxUI::UIPropertyRows biome = all.Section("Biome", true, m_Expanded.Get());
        NameRow(biome, Biome()->Name, [this, at = m_Biome](const std::string& text)
        {
            if (at >= m_Data.Biomes.size())
                return;
            const std::string old = m_Data.Biomes[at].Name, name = UniqueName(text, NamesOf(m_Data.Biomes, at));
            m_Data.Biomes[at].Name = name;
            if (m_Data.StartBiome == old)
                m_Data.StartBiome = name;
            for (VoxelLandmark& landmark : m_Data.Landmarks)
                if (landmark.Biome == old)
                    landmark.Biome = name;
        }, "The biome's name.");
        Ref<NoxUI::UIColorEdit> edit(new NoxUI::UIColorEdit(biome.GetContext(), HexColor(Biome()->Color), [this](const NoxUI::UIColor& color)
        {
            if (Biome())
                Biome()->Color = NoxUI::UIColorPicker::FormatHex(color, false);
            Changed();
        }));
        edit->ShowAlpha = false;
        edit->WidthMode = NoxUI::UISizeMode::Fill;
        biome.Row("Map Color", edit, "Its colour on the map. The ground's own colours are below.");

        NoxUI::UIPropertyRows shape = all.Section("Shape", true, m_Expanded.Get());
        slider(shape, "Height", &VoxelBiome::BaseHeight, -20.0f, 120.0f, "{:.1f} m", "How high its land lies.");
        slider(shape, "Hills", &VoxelBiome::Height, 0.0f, 100.0f, "{:.1f} m", "How far the hills rise above and the valleys fall below that.");
        slider(shape, "Hill Size", &VoxelBiome::HillSize, 10.0f, 500.0f, "{:.0f} m", "From one hill to the next: small is steep, large is soft.");
        shape.Int("Detail", [this]() { return Biome() ? Biome()->Detail : 1; }, [this](int v) { if (Biome()) Biome()->Detail = v; Changed(); }, 1, 8, "How many sizes of smaller bumps lie on the hills.");
        slider(shape, "Detail Strength", &VoxelBiome::DetailStrength, 0.0f, 100.0f, "{:.0f} %", "How strong each smaller size is against the one before.", 100.0f);
        shape.Check("Sharp Ridges", [this]() { return Biome() && Biome()->Ridges; }, [this](bool v) { if (Biome()) Biome()->Ridges = v; Changed(); }, "Mountain ridges instead of round hills.");
        slider(shape, "Terraces", &VoxelBiome::TerraceAmount, 0.0f, 100.0f, "{:.0f} %", "How much of the land goes up in steps.", 100.0f);
        slider(shape, "Terrace Height", &VoxelBiome::TerraceHeight, 0.0f, 20.0f, "{:.1f} m", "How high one step is. 0: none.");
        shape.Row("Noise Tree", NoxUI::MakeUI<CommitTextInput>(Biome()->HeightTree, "None", [this, at = m_Biome](const std::string& text)
        {
            if (at < m_Data.Biomes.size())
                m_Data.Biomes[at].HeightTree = text;
            Changed();
        }), "The land from a FastNoise2 node tree instead: paste its Node Editor's encoded text.");

        NoxUI::UIPropertyRows ground = all.Section("Ground", true, m_Expanded.Get());
        ColorList(ground, "Surface", [this]() { return Biome() ? &Biome()->Surface : nullptr; }, "The ground's colours, in soft patches.");
        slider(ground, "Patch Size", &VoxelBiome::PatchSize, 0.5f, 60.0f, "{:.1f} m", "How large one patch of a colour is.");
        ColorList(ground, "Soil", [this]() { return Biome() ? &Biome()->Soil : nullptr; }, "Under the surface, mixed voxel by voxel.");
        slider(ground, "Soil Depth", &VoxelBiome::SoilDepth, 0.0f, 20.0f, "{:.1f} m", "How deep the soil goes before the rock.");
        ColorList(ground, "Rock", [this]() { return Biome() ? &Biome()->Rock : nullptr; }, "The first is everything deeper; the others show with it on cliffs.");
        slider(ground, "Rock Layers", &VoxelBiome::RockLayer, 0.0f, 20.0f, "{:.1f} m", "The rocks as flat bands this thick, like a canyon's. 0: mixed.");
        slider(ground, "Cliffs From", &VoxelBiome::CliffSlope, 0.2f, 5.0f, "{:.2f}", "Ground steeper than this shows its rock. 1 is 45 degrees.");
        ColorList(ground, "Shore", [this]() { return Biome() ? &Biome()->Shore : nullptr; }, "Along the water. None: the surface goes down to it.");
        slider(ground, "Shore Height", &VoxelBiome::ShoreHeight, 0.0f, 10.0f, "{:.2f} m", "How far above the water the shore goes.");

        NoxUI::UIPropertyRows plants = all.Section("Plants and Rocks", true, m_Expanded.Get(), "Models spread over the ground.");
        PickRow(plants, "Group", NamesOf(Biome()->Scatter), &m_Layer, [this]()
        {
            if (!Biome())
                return;
            VoxelScatterLayer added;
            if (const VoxelScatterLayer* from = Layer())
                added = *from;
            else
                added.Name = "Plants";
            added.Name = UniqueName(added.Name, NamesOf(Biome()->Scatter));
            Biome()->Scatter.push_back(added);
            m_Layer = Biome()->Scatter.size() - 1;
            Changed(true);
        }, [this]()
        {
            if (Layer())
                Biome()->Scatter.erase(Biome()->Scatter.begin() + static_cast<ptrdiff_t>(m_Layer));
            DataReplaced();
            Changed(true);
        }, "The plants or stones shown below.");
        if (Layer())
        {
            NameRow(plants, Layer()->Name, [this, at = m_Layer](const std::string& text)
            {
                if (Biome() && at < Biome()->Scatter.size())
                    Biome()->Scatter[at].Name = UniqueName(text, NamesOf(Biome()->Scatter, at));
            }, "For this list only.");
            auto part = [&](const char* label, float VoxelScatterLayer::*field, float min, float max, const char* format, const char* tooltip, float scale = 1.0f)
            {
                plants.Slider(label, [this, field, scale]() { return Layer() ? Layer()->*field * scale : 0.0f; },
                              [this, field, scale](float v) { if (Layer()) Layer()->*field = v / scale; Changed(); }, min, max, format, tooltip);
            };
            // The field's range suits what it holds: 2 trees or 170 tufts on 100 square metres.
            float most = 10.0f;
            while (most < Layer()->Density * 1.5f)
                most *= 5.0f;
            part("Amount", &VoxelScatterLayer::Density, 0.0f, most, most <= 10.0f ? "{:.2f}" : "{:.0f}", "How many on 100 square metres (10 x 10 m).");
            ModelList(plants, [this]() { return Layer() ? &Layer()->Models : nullptr; });
            part("Clumps", &VoxelScatterLayer::Clumping, 0.0f, 100.0f, "{:.0f} %", "0: spread evenly. 100: close together with bare ground between.", 100.0f);
            part("Clump Distance", &VoxelScatterLayer::ClumpSize, 1.0f, 200.0f, "{:.0f} m", "From one clump to the next.");
            part("Max Slope", &VoxelScatterLayer::MaxSlope, 0.0f, 5.0f, "{:.2f}", "None on steeper ground. 1 is 45 degrees.");
            part("Lowest", &VoxelScatterLayer::MinHeight, -20.0f, 100.0f, "{:.1f} m", "None on ground lower than this above the water.");
            part("Highest", &VoxelScatterLayer::MaxHeight, 0.0f, 1000.0f, "{:.0f} m", "None on ground higher than this above the water.");
            part("Clearance", &VoxelScatterLayer::LandmarkClearance, 0.0f, 40.0f, "{:.1f} m", "Kept free around a building.");
            plants.Int("Sink", [this]() { return Layer() ? Layer()->Sink : 0; }, [this](int v) { if (Layer()) Layer()->Sink = v; Changed(); }, 0, 32, "Voxels that go into the ground.");
            plants.Check("Follow Ground", [this]() { return Layer() && Layer()->FollowGround; }, [this](bool v) { if (Layer()) Layer()->FollowGround = v; Changed(); }, "Every column of the model stands on the ground below it: grass on a slope.");
            plants.Check("On Water", [this]() { return Layer() && Layer()->OnWater; }, [this](bool v) { if (Layer()) Layer()->OnWater = v; Changed(); }, "Lies on the water: water lilies.");
            plants.Check("Solid", [this]() { return Layer() && Layer()->Solid; }, [this](bool v) { if (Layer()) Layer()->Solid = v; Changed(); }, "Off: characters walk through it.");
            plants.Row("Leaf Colors", NoxUI::MakeUI<CommitTextInput>(Layer()->LeafColors, "None", [this, at = m_Layer](const std::string& text)
            {
                if (Biome() && at < Biome()->Scatter.size())
                    Biome()->Scatter[at].LeafColors = text;
                Changed();
            }), "The models' palette colours that are leaves, by MagicaVoxel's numbers: 1-4, 9. Leaves hold nothing up: a tree cut through falls although its crown touches the next one, and it falls through other leaves.");
        }
    }
}

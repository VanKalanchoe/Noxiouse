// Game UI documents driven from scripts: SetProperty, bindings applied once a frame, list rows, element lookup; the nine-slice and region
// maths of NoxUI's pictures; Game.Quit / QuitOnEscape's state. Included by ToolsTest.cpp.
#include "NoxCore/Core/GameControl.h"
#include "NoxCore/UI/UIScreenCoverage.h"
#include "NoxCore/Asset/UIDocumentAsset.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/UI/GameUIManager.h"

#include <filesystem>
#include <fstream>

#include <NoxUI/Core/UIMarkup.h>
#include <NoxUI/Widgets/UICheckBox.h>
#include <NoxUI/Widgets/UIImage.h>
#include <NoxUI/Widgets/UIItemsRepeater.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UISlider.h>

// (<windows.h> comes in with the user interface and takes these words)
#undef near
#undef far
#undef small

namespace GameUITest
{
    using namespace Nox;

#define UI_CHECK(...) CHECK((__VA_ARGS__), "{}", "GameUI: " #__VA_ARGS__)
    void ImagePatches()
    {
        NoxUI::UIDrawList::ImagePatch patches[9];
        // The whole picture, and a region of an atlas: one quad, its UVs the region's texels.
        UI_CHECK(NoxUI::UIDrawList::BuildImagePatches({ 0, 0 }, { 32, 16 }, { 64, 64 }, glm::vec4(0.0f), {}, patches) == 1);
        UI_CHECK(patches[0].UV == glm::vec4(0.0f, 0.0f, 1.0f, 1.0f));
        UI_CHECK(NoxUI::UIDrawList::BuildImagePatches({ 0, 0 }, { 32, 32 }, { 64, 64 }, { 16, 32, 16, 16 }, {}, patches) == 1);
        UI_CHECK(patches[0].UV == glm::vec4(0.25f, 0.5f, 0.5f, 0.75f));

        // A nine-slice of a 24 x 24 region at (8, 0) with 8-texel corners on a 100 x 40 box.
        const uint32_t count = NoxUI::UIDrawList::BuildImagePatches({ 10, 20 }, { 110, 60 }, { 64, 32 }, { 8, 0, 24, 24 }, NoxUI::UIThickness::All(8.0f), patches);
        UI_CHECK(count == 9);
        UI_CHECK(patches[0].Bounds == glm::vec4(10, 20, 18, 28) && patches[0].UV == glm::vec4(8 / 64.0f, 0.0f, 16 / 64.0f, 8 / 32.0f));
        UI_CHECK(patches[4].Bounds == glm::vec4(18, 28, 102, 52) && patches[4].UV == glm::vec4(16 / 64.0f, 8 / 32.0f, 24 / 64.0f, 16 / 32.0f));
        UI_CHECK(patches[8].Bounds == glm::vec4(102, 52, 110, 60) && patches[8].UV == glm::vec4(24 / 64.0f, 16 / 32.0f, 32 / 64.0f, 24 / 32.0f));
        float area = 0.0f;
        for (uint32_t i = 0; i < count; ++i)
            area += (patches[i].Bounds.z - patches[i].Bounds.x) * (patches[i].Bounds.w - patches[i].Bounds.y);
        UI_CHECK(std::abs(area - 100.0f * 40.0f) < 0.01f); // (they cover the box, no overlap)

        // A box smaller than its corners: they shrink, nothing leaves the box, the empty middle is not drawn.
        const uint32_t tight = NoxUI::UIDrawList::BuildImagePatches({ 0, 0 }, { 8, 8 }, { 24, 24 }, glm::vec4(0.0f), NoxUI::UIThickness::All(8.0f), patches);
        UI_CHECK(tight == 4);
        for (uint32_t i = 0; i < tight; ++i)
            UI_CHECK(patches[i].Bounds.x >= 0.0f && patches[i].Bounds.z <= 8.0f && patches[i].Bounds.w <= 8.0f);
        // No size, no picture; an unknown texture size draws the whole picture.
        UI_CHECK(NoxUI::UIDrawList::BuildImagePatches({ 0, 0 }, { 0, 8 }, { 24, 24 }, glm::vec4(0.0f), {}, patches) == 0);
        UI_CHECK(NoxUI::UIDrawList::BuildImagePatches({ 0, 0 }, { 8, 8 }, { 0, 0 }, { 4, 4, 4, 4 }, NoxUI::UIThickness::All(2.0f), patches) == 1);
    }

    NoxUI::UIDocument Document(const char* xml)
    {
        NoxUI::UIDocument document;
        document.Root = NoxUI::UIMarkup::LoadXmlString(xml);
        UI_CHECK(document.Root != nullptr);
        return document;
    }

    void Documents()
    {
        const char* xml = R"(<Overlay Name="Root" Width="Fill" Height="Fill">
  <Label Name="Coins" Text="{Binding Coins}" />
  <Image Name="Icon" Src="" />
  <ItemsRepeater Name="List" ItemsSource="Items" ItemTemplate="&lt;Label Text=&quot;{Binding Name}&quot; /&gt;" />
</Overlay>)";
        GameUIManager ui;
        const Nox::UUID entity(42);

        // Set before the document is there: kept, and applied with it.
        UI_CHECK(ui.SetElementProperty(entity, "Icon", "Region", "16, 0, 16, 16"));
        ui.SetBinding(entity, "Coins", "5");
        ui.InstallDocument(entity, Document(xml));
        UI_CHECK(ui.GetBinding(entity, "Coins") == "5");
        UI_CHECK(ui.ApplyPendingBindings() == 0); // (installing wrote them)

        // Many values, one write; the same value again is none.
        for (int i = 0; i < 100; ++i)
            ui.SetBinding(entity, "Coins", std::to_string(i));
        UI_CHECK(ui.ApplyPendingBindings() == 1);
        UI_CHECK(ui.ApplyPendingBindings() == 0);
        ui.SetBinding(entity, "Coins", "99");
        UI_CHECK(ui.ApplyPendingBindings() == 0);
        ui.SetItems(entity, "Items", { { { "Name", "Hoe" } }, { { "Name", "Axe" } } });
        UI_CHECK(ui.ApplyPendingBindings() == 1);

        // Unknown names and values that do not parse.
        UI_CHECK(ui.SetElementProperty(entity, "Icon", "Filter", "Nearest"));
        UI_CHECK(!ui.SetElementProperty(entity, "Icon", "Filter", "Sharpest"));
        UI_CHECK(!ui.SetElementProperty(entity, "Icon", "Nonsense", "1"));
        UI_CHECK(!ui.SetElementProperty(entity, "Nobody", "Region", "0, 0, 8, 8"));
        UI_CHECK(!ui.SetElementProperty(entity, "Icon", "Region", "1, 2, 3"));

        // The other setters are kept as well, set before a document or on the one before.
        {
            const Nox::UUID late(4243);
            UI_CHECK(ui.SetElementText(late, "Coins", "none") && ui.SetElementVisible(late, "Icon", false) && ui.SetElementOpacity(late, "Coins", 0.5f) && ui.SetElementVisible(late, "Menu", true));
            for (int load = 0; load < 2; ++load)
            {
                NoxUI::UIDocument page = Document(R"(<VStack><Image Name="Icon" /><Label Name="Coins" Text="7" /><ProgressBar Name="Bar" /><Label Name="Menu" Visibility="Hidden" /></VStack>)");
                NoxUI::Ref<NoxUI::UIElement> tree = page.Root;
                ui.InstallDocument(late, std::move(page));
                auto* text = NoxUI::UIMarkup::FindByName<NoxUI::UILabel>(*tree, "Coins");
                auto* picture = NoxUI::UIMarkup::FindByName<NoxUI::UIImage>(*tree, "Icon");
                auto* bar = NoxUI::UIMarkup::FindByName<NoxUI::UIProgressBar>(*tree, "Bar");
                UI_CHECK(text && text->Text == "none" && text->Opacity == 0.5f && picture && !picture->Visible);
                UI_CHECK(NoxUI::UIMarkup::FindByName<NoxUI::UILabel>(*tree, "Menu")->IsPaintVisible());
                UI_CHECK(bar && (load == 0 || bar->GetFraction() == 0.25f));
                UI_CHECK(ui.SetElementProgress(late, "Bar", 0.25f) && !ui.SetElementVisible(late, "Nobody", true));
            }
        }

        // The document again (a hot reload): what scripts set is on the new elements.
        NoxUI::UIDocument again = Document(xml);
        NoxUI::Ref<NoxUI::UIElement> root = again.Root;
        ui.InstallDocument(entity, std::move(again));
        auto* icon = NoxUI::UIMarkup::FindByName<NoxUI::UIImage>(*root, "Icon");
        UI_CHECK(icon && icon->Region == glm::vec4(16, 0, 16, 16) && icon->Nearest);
        auto* coins = NoxUI::UIMarkup::FindByName<NoxUI::UILabel>(*root, "Coins");
        UI_CHECK(coins && coins->Text == "99");
        auto* list = NoxUI::UIMarkup::FindByName<NoxUI::UIItemsRepeater>(*root, "List");
        UI_CHECK(list && list->GetChildren().size() == 2);
    }

    void ValueCommands()
    {
        // A widget with a value and a Command tells the script its new value.
        GameUIManager ui;
        const Nox::UUID entity(43);
        std::string last;
        ui.BindCommand(entity, "Volume", [&last](const std::string& value) { last = value; });
        NoxUI::UIDocument document = Document(R"(<VStack><Slider Name="Music" Command="Volume" CommandParameter="Music" /><CheckBox Name="On" Command="Volume" /></VStack>)");
        NoxUI::Ref<NoxUI::UIElement> root = document.Root;
        ui.InstallDocument(entity, std::move(document));
        auto* slider = NoxUI::UIMarkup::FindByName<NoxUI::UISlider>(*root, "Music");
        UI_CHECK(slider && slider->OnChanged);
        slider->OnChanged(0.25f);
        UI_CHECK(last == "Music=0.25");
        auto* check = NoxUI::UIMarkup::FindByName<NoxUI::UICheckBox>(*root, "On");
        UI_CHECK(check && check->OnChanged);
        check->OnChanged(true);
        UI_CHECK(last == "true");
    }

    void WholeNumberScale()
    {
        // A 426 x 240 document: 3 at 1280 x 720, 4 at 1080p instead of 4.5; without whole numbers 1366 x 768 gives 3.2.
        NoxUI::UIContext context;
        context.SetTheme(NoxUI::UITheme::CreateDefault());
        context.SetRoot(NoxUI::UIMarkup::LoadXmlString("<Overlay Width=\"Fill\" Height=\"Fill\" />"));
        context.SetReferenceResolution({ 426.0f, 240.0f });
        context.SetWholeNumberScale(true);
        NoxUI::UIDrawList list;
        const auto scaleAt = [&](float w, float h) { context.UpdateAndRender(list, { w, h }, 0.016f); return context.GetEffectiveUIScale(); };
        UI_CHECK(scaleAt(1280, 720) == 3.0f);
        UI_CHECK(scaleAt(1920, 1080) == 4.0f);
        UI_CHECK(scaleAt(2560, 1440) == 6.0f);
        UI_CHECK(scaleAt(3840, 2160) == 9.0f);
        UI_CHECK(scaleAt(300, 200) == 1.0f);
        UI_CHECK(scaleAt(1366, 768) == 3.0f);
        context.SetWholeNumberScale(false);
        UI_CHECK(std::abs(scaleAt(1366, 768) - 3.2f) < 0.001f);
    }

    // A radial gradient is one in the finished picture too, faded and moved as a script does it.
    void RadialGradient()
    {
        NoxUI::UIContext context;
        context.SetTheme(NoxUI::UITheme::CreateDefault());
        auto root = NoxUI::UIMarkup::LoadXmlString(R"(<Overlay Width="Fill" Height="Fill"><Box Name="Glow" Width="100" Height="100" HAlign="Center" VAlign="Center" Bg="#FF2A1470" BgBottom="#FF2A1400" RadialGradient="true" Opacity="0" /></Overlay>)");
        context.SetRoot(root);
        NoxUI::UIDrawList list;
        context.UpdateAndRender(list, { 640.0f, 480.0f }, 0.016f);
        auto* glow = NoxUI::UIMarkup::FindByName(*root, "Glow");
        UI_CHECK(glow != nullptr);
        glow->Opacity = 0.5f;
        NoxUI::UIRegistry::Get().SetProperty(*glow, "TranslateX", "40");
        context.UpdateAndRender(list, { 640.0f, 480.0f }, 0.016f);
        const auto& drawn = list.GetPrimitives();
        const auto it = std::ranges::find_if(drawn, [](const NoxUI::UIPrimitive& p) { return p.bounds.z - p.bounds.x == 100.0f; });
        UI_CHECK(it != drawn.end());
        if (it != drawn.end())
        {
            UI_CHECK((it->flags & NoxUI::UIPrimitiveFlags::RadialGradient) != 0u);
            UI_CHECK(std::abs(it->color0.a - 0.5f * 112.0f / 255.0f) < 0.001f && it->color1.a == 0.0f);
        }
    }

    void ScreenEffect()
    {
        // The bent glass: the middle stays, edges come towards the viewer above 0 and go away below 0, and the way back fits.
        const glm::vec2 view{ 1920.0f, 1080.0f };
        const Nox::UIScreenEffect none, visor{ .Curvature = 0.6f }, tube{ .Curvature = -0.6f };
        UI_CHECK(!none.Active() && visor.Active() && Nox::UIScreenEffect{ .Shade = 0.1f }.Active());
        UI_CHECK(glm::distance(none.SourceAt({ 12.0f, 34.0f }, view), glm::vec2(12.0f, 34.0f)) < 0.01f);
        UI_CHECK(glm::distance(visor.SourceAt(view * 0.5f, view), view * 0.5f) < 0.001f);
        const glm::vec2 corner{ 100.0f, 80.0f };
        UI_CHECK(visor.SourceAt(corner, view).x > corner.x && visor.ScreenAt(corner, view).x < corner.x && tube.ScreenAt(corner, view).x > corner.x);
        for (const float bend : { -1.0f, -0.4f, 0.5f, 1.0f })
            for (const glm::vec2 at : { glm::vec2(960.0f, 540.0f), glm::vec2(100.0f, 80.0f), glm::vec2(1900.0f, 1060.0f), glm::vec2(960.0f, 5.0f), glm::vec2(5.0f, 540.0f) })
            {
                const Nox::UIScreenEffect effect{ .Curvature = bend };
                UI_CHECK(glm::distance(effect.ScreenAt(effect.SourceAt(at, view), view), at) < 0.5f);
            }

        // A document with an effect: the mouse finds the button where it is seen, not where the document has it.
        std::error_code error;
        const std::filesystem::path root = std::filesystem::temp_directory_path(error) / "NoxGameUITest";
        std::filesystem::remove_all(root, error);
        std::filesystem::create_directories(root / "Assets", error);
        std::ofstream(root / "GameUITest.nproj") << "Project:\n  Name: GameUITest\n  FormatVersion: 1\n  AssetDirectory: Assets\n  AssetRegistryPath: AssetRegistry.nxr\n"
                                                    "  ScriptsDirectory: Scripts\n  ScriptModulePath: Binaries/Scripts/GameUITest.dll\n  StartScene: 0\n  WorldUnitsPerMeter: 100\n";
        std::ofstream(root / "Assets/Glass.nui") << R"(<Overlay Width="Fill" Height="Fill"><Box Name="Corner" HitTest="Self" Width="60" Height="30" HAlign="Start" VAlign="Start" Bg="#FFFFFF" /></Overlay>)";
        const float unitsBefore = static_cast<float>(Nox::WorldUnits::PerMeter());
        UI_CHECK(Nox::Project::Load(root / "GameUITest.nproj") != nullptr);
        auto page = Nox::CreateRef<Nox::UIDocumentAsset>();
        UI_CHECK(page->Load(root / "Assets/Glass.nui"));
        Nox::Project::GetActive()->GetEditorAssetManager()->AddMemoryAsset(77, page);

        const NoxTasks::JobSystem jobs; // (a scene builds its systems' graphs on it, as in the application)
        Nox::Scene scene;
        Nox::Entity entity = scene.CreateEntity("Glass");
        auto& component = entity.AddComponent<Nox::UIDocumentComponent>();
        component.Document = 77;
        component.Curvature = 1.0f;
        GameUIManager ui;
        ui.SyncAndUpdate(scene, nullptr, nullptr, 0.016f, true, 1920, 1080);
        glm::vec4 seen{};
        UI_CHECK(ui.GetElementRect(entity.GetUUID(), "Corner", seen));
        UI_CHECK(seen.x < 0.0f && seen.y < 0.0f); // (off the glass's corner)
        UI_CHECK(ui.GetElementAt(entity.GetUUID(), 1.0f, 1.0f) != "Corner");
        entity.GetComponent<Nox::UIDocumentComponent>().Curvature = 0.0f;
        ui.SyncAndUpdate(scene, nullptr, nullptr, 0.016f, true, 1920, 1080);
        UI_CHECK(ui.GetElementAt(entity.GetUUID(), 1.0f, 1.0f) == "Corner");
        ui.Clear(nullptr);
        Nox::Project::CloseActive();
        Nox::WorldUnits::SetPerMeter(unitsBefore);
    }

    // The glow and the effect are drawn only over the cells a document reaches: none of its pixels may be left out.
    void ScreenCoverage()
    {
        const glm::uvec2 size(2560, 1392);
        const glm::vec2 view(size);
        Nox::UIScreenCoverage drawn(size);
        const glm::vec4 boxes[] = { { 100, 90, 520, 170 }, { 2200, 1250, 2559.5f, 1391.5f }, { -50, 600, 40, 640 }, { 900, 40, 901, 41 } };
        for (const glm::vec4& box : boxes)
            drawn.Add({ box.x, box.y }, { box.z, box.w });
        drawn.Add({ 5000, 5000 }, { 6000, 6000 }); // off the screen
        const auto overlaps = [](const std::vector<Nox::UIScreenCoverage::Rect>& rects)
        {
            for (size_t a = 0; a < rects.size(); ++a)
                for (size_t b = a + 1; b < rects.size(); ++b)
                    if (rects[a].X0 < rects[b].X1 && rects[b].X0 < rects[a].X1 && rects[a].Y0 < rects[b].Y1 && rects[b].Y0 < rects[a].Y1)
                        return true;
            return false;
        };
        for (const float bend : { 0.0f, 0.4f, -0.6f })
        {
            const Nox::UIScreenEffect effect{ .Curvature = bend };
            const Nox::UIScreenCoverage screen = drawn.Through(effect, 24.0f);
            const std::vector<Nox::UIScreenCoverage::Rect> rects = screen.Rects();
            bool all = true;
            for (uint32_t y = 0; y < size.y; y += 3)
                for (uint32_t x = 0; x < size.x; x += 3)
                {
                    const glm::vec2 source = effect.SourceAt(glm::vec2(x, y) + 0.5f, view);
                    const bool shows = std::ranges::any_of(boxes, [&](const glm::vec4& box) { return source.x >= box.x - 24 && source.y >= box.y - 24 && source.x <= box.z + 24 && source.y <= box.w + 24; });
                    all = all && (!shows || screen.Covers({ x, y }));
                }
            double area = 0.0;
            for (const Nox::UIScreenCoverage::Rect& rect : rects)
                area += double(rect.X1 - rect.X0) * (rect.Y1 - rect.Y0);
            UI_CHECK(all && !overlaps(rects) && area < 0.15 * view.x * view.y);
        }
        UI_CHECK(Nox::UIScreenCoverage(size).Rects().empty());
    }

    void Quit()
    {
        UI_CHECK(GameControl::QuitsOnEscape() && !GameControl::TakeQuitRequest());
        GameControl::RequestQuit();
        GameControl::SetQuitOnEscape(false);
        UI_CHECK(!GameControl::QuitsOnEscape() && GameControl::TakeQuitRequest() && !GameControl::TakeQuitRequest());
        GameControl::RequestQuit();
        GameControl::Reset();
        UI_CHECK(GameControl::QuitsOnEscape() && !GameControl::TakeQuitRequest());
    }

    void Run()
    {
        SECTION("Game UI documents");
        ImagePatches();
        Documents();
        ValueCommands();
        WholeNumberScale();
        RadialGradient();
        ScreenEffect();
        ScreenCoverage();
        Quit();
    }
#undef UI_CHECK
}

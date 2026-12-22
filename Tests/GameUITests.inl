// Game UI documents driven from scripts: SetProperty, bindings applied once a frame, list rows, element lookup; the nine-slice and region
// maths of NoxUI's pictures; Game.Quit / QuitOnEscape's state. Included by ToolsTest.cpp.
#include "NoxCore/Core/GameControl.h"
#include "NoxCore/UI/GameUIManager.h"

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
        Quit();
    }
#undef UI_CHECK
}

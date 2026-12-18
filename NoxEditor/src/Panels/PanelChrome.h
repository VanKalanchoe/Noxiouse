#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UILabel.h>

#include "NoxCore/Core/Ref.h"

// The pieces the tool windows share (Render Graph, World Partition, Levels, Mixer ...): a tool strip of icon buttons in groups, the
// viewport-style bars over a map or a preview, a filler, a muted label, a colour swatch for a legend. Every size and colour is the
// theme's: ToolStrip / ToolGroup / ToolButton (".on" variant: a switch that is on), ViewportBarRow / ViewportBar / ViewportBarButton /
// ViewportBarText, InspectorNote, PanelFooter.
namespace Nox::PanelChrome
{
    // A button with an icon and its text, or the icon alone (the text then in the tooltip's first words).
    inline Ref<NoxUI::UIButton> Button(const char* styleClass, const std::string& text, const char* icon, const std::string& tooltip, bool iconOnly,
                                       std::function<void()> onClick)
    {
        Ref<NoxUI::UIButton> button(new NoxUI::UIButton(text, std::move(onClick)));
        button->StyleClass = styleClass;
        button->Icon = icon ? icon : "";
        button->AutoIcon = false;
        button->IconReplacesText = iconOnly;
        button->Tooltip = tooltip;
        button->WidthMode = NoxUI::UISizeMode::Auto;
        button->HeightMode = NoxUI::UISizeMode::Auto;
        button->VAlign = NoxUI::UIAlignment::Center;
        return button;
    }

    inline Ref<NoxUI::UIButton> ToolButton(const std::string& text, const char* icon, const std::string& tooltip, bool iconOnly, std::function<void()> onClick)
    {
        return Button("ToolButton", text, icon, tooltip, iconOnly, std::move(onClick));
    }

    // Keeps a button's "on" look in step with `get` (once a frame).
    inline void SyncOn(const Ref<NoxUI::UIButton>& button, std::function<bool()> get)
    {
        NoxUI::UIButton* raw = button.get();
        NoxUI::AppendSync(*button, [raw, get = std::move(get)]()
        {
            const char* variant = get() ? "on" : "";
            if (raw->StyleVariant != variant)
                raw->StyleVariant = variant;
        });
    }

    // An on / off switch: "on" while `get` says so.
    inline Ref<NoxUI::UIButton> ToggleButton(const char* styleClass, const std::string& text, const char* icon, const std::string& tooltip, bool iconOnly,
                                             std::function<bool()> get, std::function<void(bool)> set)
    {
        Ref<NoxUI::UIButton> button = Button(styleClass, text, icon, tooltip, iconOnly, [get, set]() { set(!get()); });
        SyncOn(button, get);
        return button;
    }
    inline Ref<NoxUI::UIButton> ToggleButton(const std::string& text, const char* icon, const std::string& tooltip, bool iconOnly,
                                             std::function<bool()> get, std::function<void(bool)> set)
    {
        return ToggleButton("ToolButton", text, icon, tooltip, iconOnly, std::move(get), std::move(set));
    }

    // A group of controls in a row (ToolGroup in a tool strip, ViewportBar over a viewport or a map).
    inline Ref<NoxUI::UIStackBox> Group(const char* styleClass, std::vector<Ref<NoxUI::UIElement>> children)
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
    inline Ref<NoxUI::UIStackBox> ToolGroup(std::vector<Ref<NoxUI::UIElement>> children) { return Group("ToolGroup", std::move(children)); }

    // A horizontal row of a theme class (ToolStrip, ViewportBarRow, PanelToolbar, PanelFooter) the whole width.
    inline Ref<NoxUI::UIStackBox> Row(const char* styleClass, float gap = 0.0f, bool background = true)
    {
        auto row = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, gap);
        row->StyleClass = styleClass;
        row->DrawBackground = background;
        row->PaddingFromStyle = true;
        row->WidthMode = NoxUI::UISizeMode::Fill;
        row->HeightMode = NoxUI::UISizeMode::Auto;
        row->VAlign = NoxUI::UIAlignment::Center;
        return row;
    }

    inline Ref<NoxUI::UIElement> Filler()
    {
        auto filler = NoxUI::MakeUI<NoxUI::UIElement>();
        filler->WidthMode = NoxUI::UISizeMode::Fill;
        filler->HitTestMode = NoxUI::UIHitTestMode::None;
        return filler;
    }

    // A label of a theme class (InspectorNote: muted; ViewportBarText: on a bar).
    inline Ref<NoxUI::UILabel> Text(const std::string& text, const char* styleClass = "InspectorNote")
    {
        Ref<NoxUI::UILabel> label = NoxUI::Label(text).Get();
        label->StyleClass = styleClass;
        label->VAlign = NoxUI::UIAlignment::Center;
        return label;
    }
    inline Ref<NoxUI::UILabel> MutedLabel(const std::string& text) { return Text(text, "InspectorNote"); }

    // A small square in a theme colour (a legend's key); `outline` draws only its edge (a state shown as an outline).
    class Swatch final : public NoxUI::UIElement
    {
    public:
        Swatch(NoxUI::UIThemeToken token, bool outline = false) : m_Token(std::move(token)), m_Outline(outline)
        {
            FixedSize = { 12.0f, 12.0f };
            VAlign = NoxUI::UIAlignment::Center;
            HitTestMode = NoxUI::UIHitTestMode::None;
        }
    protected:
        void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme&) override
        {
            const NoxUI::UIRect b = GetBounds();
            if (m_Outline)
                d.AddRoundedRect(b.Min, b.Max, glm::vec4(0.0f), glm::vec4(3.0f), 1.0f, m_Token.Get());
            else
                d.AddRoundedRect(b.Min, b.Max, m_Token.Get(), glm::vec4(3.0f));
        }
    private:
        NoxUI::UIThemeToken m_Token;
        bool m_Outline;
    };

    // A legend: swatches with their words, side by side.
    inline Ref<NoxUI::UIStackBox> Legend(const std::vector<std::pair<NoxUI::UIThemeToken, std::string>>& entries, const char* textClass = "InspectorNote")
    {
        auto legend = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 6.0f);
        legend->WidthMode = NoxUI::UISizeMode::Auto;
        legend->HeightMode = NoxUI::UISizeMode::Auto;
        legend->VAlign = NoxUI::UIAlignment::Center;
        for (const auto& [token, words] : entries)
        {
            legend->AddChild(Ref<NoxUI::UIElement>(new Swatch(token)));
            auto label = Text(words, textClass);
            label->Margin.Right = 8.0f;
            legend->AddChild(label);
        }
        return legend;
    }
}

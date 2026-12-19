#pragma once

#include <algorithm>
#include <functional>
#include <string>

#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Widgets/UIButton.h>

namespace Nox
{
    // A tab over a panel (the Mesh window's outline and Details tabs, the Material window's Details / Preview Scene Settings): icon
    // and name, the theme's underline under the shown one (theme classes PanelTab / PanelTab.active, as the Input Settings' context
    // tabs).
    class PanelTabButton final : public NoxUI::UIButton
    {
    public:
        PanelTabButton(const std::string& text, const char* icon, bool active, std::function<void()> onClick)
            : NoxUI::UIButton(text, std::move(onClick))
        {
            StyleClass = active ? "PanelTab.active" : "PanelTab";
            Icon = icon;
            AutoIcon = false;
            WidthMode = NoxUI::UISizeMode::Auto;
            VAlign = NoxUI::UIAlignment::Center;
        }

        void OnPaint(NoxUI::UIDrawList& drawList, const NoxUI::UITheme& theme) override
        {
            NoxUI::UIButton::OnPaint(drawList, theme);
            if (StyleClass != "PanelTab.active")
                return;
            const NoxUI::UIRect& b = GetBounds();
            const float inset = std::min(GetStyle().Metric("underline_inset", 10.0f), b.Width() * 0.2f);
            const float height = GetStyle().Metric("underline_height", 2.0f);
            drawList.AddRoundedRect({ b.Min.x + inset, b.Max.y - height }, { b.Max.x - inset, b.Max.y },
                                    theme.GetToken("Accent", { 1.0f, 1.0f, 1.0f, 1.0f }), glm::vec4(1.0f));
        }
    };
}

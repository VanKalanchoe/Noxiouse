#include "PanelSplit.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <vector>

#include "NoxCore/Core/Log.h"
#include "NoxCore/Project/Project.h"
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Core/UITheme.h>

namespace Nox
{
    namespace
    {
        std::filesystem::path PanelWidthsPath()
        {
            if (!Project::GetActive())
                return {};
            return Project::GetProjectDirectory() / "Saved" / "Layout" / "PanelWidths.txt";
        }

        // key=width lines; a line that does not read is skipped (that panel opens at the theme's width).
        std::map<std::string, float> LoadPanelWidths()
        {
            std::map<std::string, float> widths;
            const std::filesystem::path path = PanelWidthsPath();
            if (path.empty())
                return widths;
            std::ifstream in(path);
            for (std::string line; std::getline(in, line);)
            {
                const size_t eq = line.find('=');
                if (eq == std::string::npos || eq == 0)
                    continue;
                try
                {
                    widths[line.substr(0, eq)] = std::stof(line.substr(eq + 1));
                }
                catch (...)
                {
                }
            }
            return widths;
        }

        void SavePanelWidth(const std::string& key, float width)
        {
            const std::filesystem::path path = PanelWidthsPath();
            if (path.empty())
                return;
            std::map<std::string, float> widths = LoadPanelWidths(); // (the other panels' widths kept)
            widths[key] = width;
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
            std::ofstream out(path, std::ios::trunc);
            if (!out.is_open())
            {
                NOX_CORE_WARN("Could not save the panel width of {} to {}", key, path.string());
                return;
            }
            for (const auto& [k, w] : widths)
                out << k << "=" << w << "\n";
        }
    }

    Ref<NoxUI::UISplitter> MakeSidePanelSplit(const std::string& key, const Ref<NoxUI::UIElement>& first, const Ref<NoxUI::UIElement>& second,
                                              bool sideIsFirst, const char* widthClass, float fallbackWidth, float minWidth)
    {
        float width = fallbackWidth;
        if (NoxUI::UIContext* context = NoxUI::UIContext::GetCurrent(); context && context->GetTheme() && widthClass)
            width = context->GetTheme()->Resolve("", "", std::vector<std::string>{ widthClass }, NoxUI::UIState::Normal).Metric("width", fallbackWidth);
        const std::map<std::string, float> saved = LoadPanelWidths();
        if (const auto it = saved.find(key); it != saved.end() && it->second >= minWidth)
            width = it->second;

        Ref<NoxUI::UISplitter> split(new NoxUI::UISplitter(NoxUI::UIOrientation::Horizontal));
        split->WidthMode = NoxUI::UISizeMode::Fill;
        split->HeightMode = NoxUI::UISizeMode::Fill;
        split->FixedPane = sideIsFirst ? NoxUI::UISplitterFixedPane::First : NoxUI::UISplitterFixedPane::Second;
        split->FixedPaneSize = width;
        split->MinPaneSize = minWidth;
        split->DividerThickness = 6.0f;
        // The side's width now comes from the divider, not from its theme class.
        Ref<NoxUI::UIElement> side = sideIsFirst ? first : second;
        side->StyleClasses.clear();
        for (const Ref<NoxUI::UIElement>& pane : { first, second })
        {
            pane->WidthMode = NoxUI::UISizeMode::Fill;
            pane->HeightMode = NoxUI::UISizeMode::Fill;
        }
        split->SetPanes(first, second);
        NoxUI::UISplitter* raw = split.get();
        split->OnResizeEnd = [key, raw]() { SavePanelWidth(key, raw->FixedPaneSize); };
        return split;
    }
}

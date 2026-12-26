// The open / closed state of the editor's collapsible sections, kept per project (see EditorUIState.h).
#include "EditorUIState.h"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <system_error>

#include <SDL3/SDL_timer.h>

#include "NoxCore/Core/Log.h"

namespace Nox
{
    EditorUIState& EditorUIState::Get()
    {
        static EditorUIState state;
        return state;
    }

    void EditorUIState::Track(const std::string& key, std::unordered_map<std::string, bool>* sections)
    {
        if (!sections)
            return;
        Untrack(sections);
        m_Tracked.emplace_back(key, sections);
        if (auto saved = m_Saved.find(key); saved != m_Saved.end())
            for (const auto& [title, open] : saved->second)
                (*sections)[title] = open;
    }

    void EditorUIState::Untrack(const std::unordered_map<std::string, bool>* sections)
    {
        if (!sections)
            return;
        // What it holds now is kept (a closed asset editor's sections are remembered for the next one).
        for (const auto& [key, map] : m_Tracked)
            if (map == sections)
                for (const auto& [title, open] : *map)
                    m_Saved[key][title] = open;
        std::erase_if(m_Tracked, [sections](const auto& entry) { return entry.second == sections; });
    }

    void EditorUIState::Load(const std::filesystem::path& file)
    {
        m_File = file;
        m_Saved.clear();
        for (const auto& [key, map] : m_Tracked)
            if (key == "InspectorFavorites" || key == "InspectorOptions") map->clear();
        std::ifstream in(file, std::ios::binary);
        std::error_code ec;
        if (!in && (std::filesystem::exists(file, ec) || ec))
        {
            NOX_CORE_WARN("Cannot read {}. Section preferences will not be overwritten.", file.generic_string());
            m_File.clear();
            return;
        }
        if (in)
        {
            std::stringstream text;
            text << in.rdbuf();
            if (in.bad() || text.bad() || (text.fail() && std::filesystem::file_size(file, ec) != 0))
            {
                NOX_CORE_WARN("Could not read all of {}. Preserving the file.", file.generic_string());
                m_File.clear();
                return;
            }
            m_Saved = Parse(text.str());
        }
        for (const auto& [key, map] : m_Tracked)
            if (auto saved = m_Saved.find(key); saved != m_Saved.end())
                for (const auto& [title, open] : saved->second)
                    (*map)[title] = open;
    }

    EditorUIState::State EditorUIState::Current() const
    {
        State state = m_Saved;
        for (const auto& [key, map] : m_Tracked)
            for (const auto& [title, open] : *map)
                state[key][title] = open;
        return state;
    }

    void EditorUIState::SaveIfChanged(bool force)
    {
        if (m_File.empty())
            return;
        const uint64_t now = SDL_GetTicks();
        if (!force && now - m_LastCheckMs < 1000)
            return;
        m_LastCheckMs = now;
        State state = Current();
        if (state == m_Saved)
            return;
        std::error_code error;
        std::filesystem::create_directories(m_File.parent_path(), error);
        std::ofstream out(m_File, std::ios::binary | std::ios::trunc);
        out << Serialize(state);
        if (!out)
        {
            NOX_CORE_WARN("Could not write {} (which sections are open)", m_File.generic_string());
            return;
        }
        m_Saved = std::move(state);
    }

    std::string EditorUIState::Serialize(const State& state)
    {
        std::string text = "# Open (1) and closed (0) sections of NoxEditor's panels: panel, section title, state.\n";
        for (const auto& [key, sections] : state)
            for (const auto& [title, open] : sections)
            {
                // (A tab or line break in a title would break the line: such a title is not kept.)
                if (key.find_first_of("\t\r\n") != std::string::npos || title.find_first_of("\t\r\n") != std::string::npos)
                    continue;
                text += key + "\t" + title + "\t" + (open ? "1" : "0") + "\n";
            }
        return text;
    }

    EditorUIState::State EditorUIState::Parse(const std::string& text)
    {
        State state;
        std::istringstream in(text);
        for (std::string line; std::getline(in, line);)
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.empty() || line[0] == '#')
                continue;
            const size_t first = line.find('\t');
            const size_t second = first == std::string::npos ? std::string::npos : line.find('\t', first + 1);
            if (second == std::string::npos || line.size() != second + 2 || (line[second + 1] != '0' && line[second + 1] != '1'))
                continue;
            state[line.substr(0, first)][line.substr(first + 1, second - first - 1)] = line[second + 1] == '1';
        }
        return state;
    }
}

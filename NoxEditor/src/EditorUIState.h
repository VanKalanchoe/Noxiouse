#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Nox
{
    // Which collapsible sections the user left open or closed -- Renderer Settings, Project Settings, World Partition, the Inspector's
    // component cards, the input asset editors -- kept per project and user in Saved/Layout/ExpandedSections.txt (Unreal keeps the
    // same in EditorPerProjectUserSettings). NoxUI's sections keep their state in a map the panel owns (title -> open); a panel
    // tracks that map here under its own key, and the store fills it from the file and writes it back when it changes.
    class EditorUIState
    {
    public:
        static EditorUIState& Get();

        // The panel's map is filled with what was saved under `key` now and at every Load; it is written under `key` while tracked.
        // Two maps under one key (two editors of the same kind) share the saved state; the one changed last wins.
        void Track(const std::string& key, std::unordered_map<std::string, bool>* sections);
        void Untrack(const std::unordered_map<std::string, bool>* sections);

        // The project's file (Saved/Layout/ExpandedSections.txt); a missing file is an empty state.
        void Load(const std::filesystem::path& file);
        // Writes the file when a tracked section changed since the last write (looked at once a second, or now with `force`).
        void SaveIfChanged(bool force = false);

        // The file's text and its reading (tests): "key<TAB>title<TAB>0|1" lines.
        using State = std::map<std::string, std::map<std::string, bool>>;
        static std::string Serialize(const State& state);
        static State Parse(const std::string& text);

    private:
        State Current() const;

        std::filesystem::path m_File;
        State m_Saved; // as last read or written (sections of panels not open now are kept)
        std::vector<std::pair<std::string, std::unordered_map<std::string, bool>*>> m_Tracked;
        uint64_t m_LastCheckMs = 0;
    };

    // A panel's section map (title -> open) for NoxUI's Section() / collapsible cards, saved per project while the panel lives:
    // `EditorSectionState m_Expanded{ "RendererSettings" };` and `rows.Section(title, open, m_Expanded.Get())`.
    struct EditorSectionState
    {
        explicit EditorSectionState(std::string key) { EditorUIState::Get().Track(key, &Map); }
        ~EditorSectionState() { EditorUIState::Get().Untrack(&Map); }
        EditorSectionState(const EditorSectionState&) = delete;
        EditorSectionState& operator=(const EditorSectionState&) = delete;

        std::unordered_map<std::string, bool>* Get() { return &Map; }

        std::unordered_map<std::string, bool> Map;
    };
}

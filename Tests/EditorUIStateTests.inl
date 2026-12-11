// Which collapsible sections are open, saved per project (EditorUIState, 2026-12-11): the file's text and its reading, panels'
// maps filled from the file and written back, a panel closed (its sections kept), a broken line skipped. Files only (a temp folder).
#include "EditorUIState.h"

#include <fstream>
#include <sstream>

inline void TestEditorUIState()
{
    using Nox::EditorUIState;
    std::printf("\n[EditorUIState]\n");

    // Text: one line per section, read back the same; titles with spaces and symbols; broken lines skipped.
    EditorUIState::State state;
    state["RendererSettings"]["Anti-Aliasing and Transparency"] = true;
    state["RendererSettings"]["Shadows"] = false;
    state["Inspector"]["Transform"] = false;
    state["Inspector"]["Mesh Renderer (Static Mesh)"] = true;
    const std::string text = EditorUIState::Serialize(state);
    CHECK(EditorUIState::Parse(text) == state, "serialize then parse gives the same state");
    const EditorUIState::State broken = EditorUIState::Parse("# comment\nA\tB\t1\r\nno tabs\nA\tC\t2\nA\tD\t0\nA\tE\t10\n\nX\tY\t1");
    CHECK(broken.size() == 2 && broken.at("A").size() == 2 && broken.at("A").at("B") && !broken.at("A").at("D") && broken.at("X").at("Y"),
          "bad lines skipped (no tabs, a value other than 0 / 1), CRLF and a last line without a line break read");
    EditorUIState::State tabbed;
    tabbed["P"]["a\ttab"] = true;
    tabbed["P"]["ok"] = true;
    CHECK(EditorUIState::Parse(EditorUIState::Serialize(tabbed)).at("P").size() == 1, "a title with a tab is not written");

    // The store: a tracked map filled from the file, a change written, an untracked panel's sections kept.
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "NoxEditorUIStateTest";
    std::error_code error;
    std::filesystem::remove_all(folder, error);
    const std::filesystem::path file = folder / "Saved" / "Layout" / "ExpandedSections.txt";
    std::filesystem::create_directories(file.parent_path(), error);
    {
        std::ofstream out(file, std::ios::binary);
        out << EditorUIState::Serialize(state);
    }
    EditorUIState& store = EditorUIState::Get();
    {
        Nox::EditorSectionState renderer{ "RendererSettings" };
        store.Load(file);
        CHECK(renderer.Map.size() == 2 && renderer.Map.at("Anti-Aliasing and Transparency") && !renderer.Map.at("Shadows"),
              "a panel's map gets the saved sections at Load");
        Nox::EditorSectionState inspector{ "Inspector" };
        CHECK(inspector.Map.size() == 2 && !inspector.Map.at("Transform"), "a panel tracked after Load gets them too");

        renderer.Map["Shadows"] = true; // opened by the user
        renderer.Map["Denoising"] = false;
        store.SaveIfChanged(true);
        std::ifstream in(file, std::ios::binary);
        std::stringstream saved;
        saved << in.rdbuf();
        const EditorUIState::State written = EditorUIState::Parse(saved.str());
        CHECK(written.at("RendererSettings").at("Shadows") && !written.at("RendererSettings").at("Denoising") && written.at("Inspector").size() == 2,
              "a change is written, the other panel's sections with it");
    }
    {
        // The panels are gone (closed); a new one of the same kind gets what they had.
        Nox::EditorSectionState renderer{ "RendererSettings" };
        CHECK(renderer.Map.size() == 3 && renderer.Map.at("Shadows"), "a panel made again gets the sections it had when it closed");
        const auto before = std::filesystem::last_write_time(file, error);
        store.SaveIfChanged(true);
        CHECK(std::filesystem::last_write_time(file, error) == before, "nothing changed: the file is not written again");
    }
    store.Load({}); // (no file: later tests and the editor start empty)
    std::filesystem::remove_all(folder, error);
}

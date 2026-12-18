#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "NoxCore/Audio/AudioMixer.h"
#include "NoxCore/Core/Ref.h"
#include <NoxUI/Core/UITypes.h>

namespace NoxUI
{
        class UIContext;
        class UIElement;
        class UIStackBox;
    }

namespace Nox
{

    // Window > Mixer (the editor UI plan's concept B): the project's audio mixer (.nmixer) -- a strip per bus (name, where it plays
    // into, meter with the live gain reduction hatched on it, fader, dB, mute / solo / bypass, then its slots in signal order: effects
    // with a bypass switch and their key value, sends with their level, the ducking; "+" adds an effect or a send); the pane at the
    // right shows the clicked slot (an effect's parameters, a send's level, the ducking) with the bus's own rows folded under it, or
    // the bus (name, Output To, volume, Duck When); snapshots, the voice budget, headphones and the acoustics (Steam Audio).
    // Values a snapshot being edited overrides are marked (orange dot); right-click a value: Reset, Remove from Snapshot. Its own
    // history (the whole mixer per finished change, 100 steps): Ctrl+Z / Ctrl+Y while the window has the keyboard.
    class MixerPanel
    {
    public:
        const Ref<NoxUI::UIElement>& BuildUI(NoxUI::UIContext* context);
        const Ref<NoxUI::UIElement>& GetRoot() const { return m_Root; }
        // Once a frame while shown: meters, values, the history.
        void Update();
        // The mixer was read from its file again (Don't Save on closing): the history starts over.
        void Reloaded() { m_LoadedPath.clear(); }

    private:
        uint64_t StructureSignature() const;
        void Rebuild();
        void BuildToolbar(NoxUI::UIStackBox& into);
        void BuildSnapshots(NoxUI::UIStackBox& into);
        void BuildStrips(NoxUI::UIStackBox& into);
        void BuildDetails(NoxUI::UIStackBox& into);
        // The pane's title row: "<bus> ›" muted, the slot's name, its actions (icons).
        Ref<NoxUI::UIElement> PaneHeader(const std::string& bus, const std::string& title, std::vector<Ref<NoxUI::UIElement>> actions);
        // The bus's own rows as a section ("Bus"): open when the bus itself is picked, folded under a slot's settings.
        void BuildBusSection(NoxUI::UIStackBox& into, bool open);
        Ref<NoxUI::UIElement> DuckSourceButton(uint64_t bus);
        // A strip's "+": Add Effect / Add Send.
        void ShowAddMenu(uint64_t bus, const NoxUI::UIRect& anchor);
        void ShowAcoustics(const NoxUI::UIRect& anchor);
        // A value a snapshot can override: a field with the override dot, right-click Reset / Remove from Snapshot.
        Ref<NoxUI::UIElement> ValueRow(const std::string& label, const AudioMixerValueKey& key, float min, float max, const char* format, float resetValue,
                                    const std::string& tooltip = {});
        void DeleteBus(uint64_t id);
        // One effect / send / ducking edit, shared by the pane's buttons and the slots' right-click menu (each drops the snapshot
        // values that pointed at what is gone).
        void MoveEffect(uint64_t bus, uint64_t effect, int delta);
        void RemoveEffect(uint64_t bus, uint64_t effect);
        void RemoveSend(uint64_t bus, uint64_t target);
        void StopDucking(uint64_t bus);
        void Changed(bool structure);
        void CommitHistory();
        void Undo();
        void Redo();
        bool HandleKey(const NoxUI::UIKeyEvent& e);

        NoxUI::UIContext* m_Context = nullptr;
        Ref<NoxUI::UIElement> m_Root;
        Ref<NoxUI::UIStackBox> m_Body;
        Ref<NoxUI::UIStackBox> m_Snapshots; // the snapshot row and its status line
        Ref<NoxUI::UIStackBox> m_Strips;    // the strips (a StripRow)
        Ref<NoxUI::UIStackBox> m_Details;   // the pane: the clicked slot, or the bus
        // What the pane shows: the bus (None) or one of its slots -- an effect (its id), a send (its target bus), the ducking.
        enum class SlotKind : uint8_t { None, Effect, Send, Duck };
        SlotKind m_SlotKind = SlotKind::None;
        uint64_t m_SlotId = 0;
        std::unordered_map<std::string, bool> m_BusSection; // (the Bus section's open state for its card)
        uint64_t m_Signature = 0;
        bool m_Rebuild = true;
        uint64_t m_SelectedBus = NoxAudio::kAudioBusMaster;
        std::unordered_map<uint64_t, bool> m_CollapsedEffects;

        // History: the whole mixer before each finished change (it is small).
        std::vector<AudioMixerData> m_UndoStack;
        std::vector<AudioMixerData> m_RedoStack;
        AudioMixerData m_Committed;
        bool m_HaveCommitted = false;
        bool m_PendingChange = false;
        std::filesystem::path m_LoadedPath; // the mixer the history is of
    };
}

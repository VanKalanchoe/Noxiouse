#pragma once

#include <cstdint>
#include <functional>
#include <set>
#include <string>

#include "NoxCore/Core/Ref.h"
#include "NoxCore/Input/InputAction.h"

namespace NoxUI
{
    class UIContext;
    class UIElement;
    class UIStackBox;
}

namespace Nox
{
    // Project Settings > Input: the whole input map on one page (Godot's Input Map on Unreal's Enhanced Input assets).
    //   - Tabs: the project's default mapping contexts (on from the first frame of Play and of the game); "+" makes a new one
    //     (IMC_<Name>) or adds an existing context.
    //   - The project's actions as rounded rows: the name, the keys this context binds to it as key chips (an arrow for the way a key
    //     pushes an axis), "+" to bind the next key, gamepad button or stick pressed. A row opens to its settings: value type, when it
    //     fires, the sticks' dead zone, Consume Input, whether players may rebind it.
    //   - Typing a name and Enter makes the action (Input/IA_<Name>.ninputaction) -- and a first context (Input/IMC_Default) when the
    //     project has none. Every change writes the asset at once; scripts read the action by its name (Input.Action("Jump")).
    // The assets stay Unreal's: a key's direction is its mapping's Swizzle / Negate modifiers (InputMapEditing.h), and the Input
    // Action / Input Mapping Context windows show and edit the same data (modifiers and triggers beyond the page's choices).
    class InputSettingsPage
    {
    public:
        struct Hooks
        {
            std::function<void(uint64_t handle)> OpenAsset;
            // An open window for the asset with unsaved edits: the page does not write that asset (its window would overwrite it).
            std::function<bool(uint64_t handle)> HasUnsavedEditor;
            // The page wrote the asset: an open window without edits reads it again.
            std::function<void(uint64_t handle)> AssetWritten;
            // New files were made (the Content Browser shows them).
            std::function<void()> AssetsCreated;
        };

        void SetHooks(Hooks hooks) { m_Hooks = std::move(hooks); }
        // The page's root (built once; its content follows the project's assets).
        const Ref<NoxUI::UIStackBox>& GetRoot(NoxUI::UIContext* context);
        // Once a frame while Project Settings is shown: listens for a key to bind, rebuilds after a change.
        void Update();
        void MarkDirty() { m_Rebuild = true; }

    private:
        void Rebuild();
        void BuildTabs(NoxUI::UIStackBox& parent);
        void BuildContextControls(NoxUI::UIStackBox& row);
        void BuildAddAction(NoxUI::UIStackBox& parent);
        void BuildAction(NoxUI::UIStackBox& parent, uint64_t action);

        uint64_t SelectedContext();
        bool EditContext(uint64_t context, const std::function<void(InputMappingContextData&)>& edit);
        bool EditAction(uint64_t action, const std::function<void(InputActionData&)>& edit);
        void BindKey(Key pressed);
        void StartListening(uint64_t action, int replaceIndex);
        void StopListening();

        uint64_t CreateAction(const std::string& typed, InputValueType type);
        uint64_t CreateContext(const std::string& typed);

        Hooks m_Hooks;
        NoxUI::UIContext* m_Context = nullptr;
        Ref<NoxUI::UIStackBox> m_Root;
        uint64_t m_Selected = 0;             // the context tab
        std::set<uint64_t> m_Open;           // actions whose rows are open
        uint64_t m_ListenAction = 0;         // listening for a key for this action (0: not)
        int m_ListenReplace = -1;            // the mapping whose key is changed (-1: a new mapping)
        uint64_t m_ListenFrame = 0;
        uint64_t m_Frame = 0;
        int m_NewType = 0;                   // the add bar's type (InputValueType: Button, Axis 1D / 2D / 3D)
        bool m_NamingContext = false;        // the "+" tab shows a name field
        std::string m_Message;               // the last problem (a name taken, an asset open with edits)
        bool m_Rebuild = true;
    };
}

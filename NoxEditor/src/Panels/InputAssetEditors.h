#pragma once

#include "EditorUIState.h"
#include <string>
#include <unordered_map>

#include "NoxCore/Input/InputAction.h"
#include "Panels/AssetEditor.h"

namespace NoxUI
{
    class UIStackBox;
}

namespace Nox
{
    // The two input assets in their own windows (Unreal's Input Action and Input Mapping Context editors). Edits change the loaded
    // asset at once (a running Play uses them the next frame) and mark it unsaved; Save writes the file; closing with unsaved edits
    // asks (Save / Don't Save / Cancel).
    class InputAssetEditorBase : public AssetEditor
    {
    public:
        explicit InputAssetEditorBase(AssetHandle handle);

        AssetHandle GetHandle() const override { return m_Handle; }
        const std::string& GetName() const override { return m_Name; }
        bool IsValid() const override { return m_Loaded; }
        Ref<NoxUI::UIElement> BuildUI() override;
        void Update() override;
        bool IsDirty() const override { return m_Dirty; }
        void Save() override;
        bool RevertToDisk() override;

    protected:
        // The working copy as text (to compare with the file's), written to the loaded asset, written to the file, read from it.
        virtual std::string Serialized() const = 0;
        virtual void ApplyToAsset() = 0;
        virtual bool WriteFile(const std::filesystem::path& path) const = 0;
        virtual bool ReadFile() = 0;
        virtual void BuildBody(NoxUI::UIStackBox& body) = 0;
        virtual void UpdateEditor() {}

        // After any edit: the loaded asset follows, the unsaved mark is set (or cleared when it is the file's again).
        void Changed(bool rebuild = false);

        AssetHandle m_Handle = 0;
        std::string m_Name;
        std::string m_SavedText;
        bool m_Loaded = false;
        bool m_Dirty = false;
        bool m_Rebuild = true;
        Ref<NoxUI::UIStackBox> m_Body;
        Ref<NoxUI::UIElement> m_SaveButton;
        Ref<NoxUI::UIElement> m_Status;
        EditorSectionState m_Expanded{ "InputAssetEditor" }; // (which sections are open, saved per project)
    };

    class InputActionEditor final : public InputAssetEditorBase
    {
    public:
        explicit InputActionEditor(AssetHandle handle);
        const char* GetKind() const override { return "input action"; }
        std::string GetWindowTitle() const override { return "Input Action: " + m_Name; }
        NoxUI::UIVec2 GetDefaultSize() const override { return { 460.0f, 560.0f }; }

    protected:
        std::string Serialized() const override;
        void ApplyToAsset() override;
        bool WriteFile(const std::filesystem::path& path) const override;
        bool ReadFile() override;
        void BuildBody(NoxUI::UIStackBox& body) override;

    private:
        InputActionData m_Data;
    };

    class InputMappingContextEditor final : public InputAssetEditorBase
    {
    public:
        explicit InputMappingContextEditor(AssetHandle handle);
        const char* GetKind() const override { return "input mapping context"; }
        std::string GetWindowTitle() const override { return "Input Mapping Context: " + m_Name; }
        NoxUI::UIVec2 GetDefaultSize() const override { return { 520.0f, 680.0f }; }

    protected:
        std::string Serialized() const override;
        void ApplyToAsset() override;
        bool WriteFile(const std::filesystem::path& path) const override;
        bool ReadFile() override;
        void BuildBody(NoxUI::UIStackBox& body) override;
        void UpdateEditor() override;

    private:
        InputKeyMapping* Mapping(size_t index) { return index < m_Data.Mappings.size() ? &m_Data.Mappings[index] : nullptr; }
        // A preset: W A S D and the left stick (a move), or the mouse and the right stick (a look), for one action.
        void AddPreset(bool look, AssetHandle action);

        InputMappingContextData m_Data;
        // "Press a Key...": the mapping waiting for a key (-1 none), and the frame it started (that frame's presses do not count).
        int m_Listening = -1;
        uint64_t m_ListenFrame = 0;
        uint64_t m_Frame = 0;
    };
}

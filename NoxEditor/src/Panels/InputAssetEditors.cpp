#include "InputAssetEditors.h"

#include <fstream>
#include <memory>
#include <sstream>

#include "Panels/InspectorWidgets.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Core/Input.h"
#include "NoxCore/Input/InputActionSerializer.h"
#include "NoxCore/Input/InputAssets.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/UI/Core/UILayer.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIPropertyRows.h>
#include <NoxUI/Widgets/UIScrollView.h>

namespace Nox
{
    namespace
    {
        std::filesystem::path AssetFile(AssetHandle handle)
        {
            if (!Project::GetActive())
                return {};
            return Project::GetActiveAssetDirectory() / AssetManager::GetMetadata(handle).FilePath;
        }

        bool ReadWhole(const std::filesystem::path& path, std::string& text)
        {
            std::ifstream in(path, std::ios::binary);
            if (!in)
                return false;
            std::stringstream buffer;
            buffer << in.rdbuf();
            text = buffer.str();
            return true;
        }

        std::vector<std::string> Names(std::span<const char* const> names)
        {
            return std::vector<std::string>(names.begin(), names.end());
        }

        // Labels as the window shows them (the files keep the enum names).
        const std::vector<std::string>& TriggerLabels()
        {
            static const std::vector<std::string> labels{ "Down", "Pressed", "Released", "Hold", "Hold And Release", "Tap" };
            return labels;
        }
        const std::vector<std::string>& ModifierLabels()
        {
            static const std::vector<std::string> labels{ "Dead Zone", "Negate", "Swizzle Input Axis Values", "Scalar" };
            return labels;
        }

        const std::vector<std::string>& KeyNames()
        {
            static const std::vector<std::string> names = []()
            {
                std::vector<std::string> out;
                for (Key key : AllKeys())
                    out.emplace_back(KeyName(key));
                return out;
            }();
            return names;
        }

        int KeyIndex(Key key)
        {
            const std::span<const Key> keys = AllKeys();
            for (size_t i = 0; i < keys.size(); ++i)
                if (keys[i] == key)
                    return static_cast<int>(i);
            return 0;
        }

        // The triggers of an action or a mapping, each in a card with its settings. `list` is asked again on every use (the vector
        // moves when the window is rebuilt).
        void BuildTriggers(NoxUI::UIPropertyRows& rows, const std::string& owner, std::function<std::vector<InputTrigger>*()> list,
                           std::function<void(bool)> changed, std::unordered_map<std::string, bool>& expanded, const std::string& emptyNote)
        {
            std::vector<InputTrigger>* triggers = list();
            if (!triggers)
                return;
            if (triggers->empty())
                rows.Note(emptyNote);
            for (size_t i = 0; i < triggers->size(); ++i)
            {
                const InputTrigger& trigger = (*triggers)[i];
                auto at = [list, i]() -> InputTrigger* { auto* v = list(); return v && i < v->size() ? &(*v)[i] : nullptr; };
                NoxUI::UIPropertyRows card = rows.Section(owner + " Trigger " + std::to_string(i + 1) + ": " + TriggerLabels()[static_cast<size_t>(trigger.Type)],
                                                          true, &expanded);
                card.Choice("Type", TriggerLabels(),
                    [at]() { auto* t = at(); return t ? static_cast<int>(t->Type) : 0; },
                    [at, changed](int index) { if (auto* t = at()) { t->Type = static_cast<InputTriggerType>(index); changed(true); } },
                    "Down: fires every frame the key is held. Pressed: once when it goes down. Released: once when it is let go. Hold: after "
                    "it is held for Hold Time. Hold And Release: when it is let go after Hold Time. Tap: when it is let go within Tap Time.");
                card.Drag("Actuation Threshold", [at]() { auto* t = at(); return t ? t->ActuationThreshold : 0.5f; },
                    [at, changed](float v) { if (auto* t = at()) { t->ActuationThreshold = v; changed(false); } }, 0.01f, 0.0f, 1.0f, "{:.2f}",
                    "How far the value must go to count as pressed (its length: a stick pushed half way is 0.5).");
                if (trigger.Type == InputTriggerType::Hold || trigger.Type == InputTriggerType::HoldAndRelease)
                    card.Drag("Hold Time", [at]() { auto* t = at(); return t ? t->HoldTime : 0.5f; },
                        [at, changed](float v) { if (auto* t = at()) { t->HoldTime = v; changed(false); } }, 0.01f, 0.0f, 10.0f, "{:.2f} s",
                        "Seconds the key must be held.");
                if (trigger.Type == InputTriggerType::Hold)
                    card.Check("Is One Shot", [at]() { auto* t = at(); return t && t->OneShot; },
                        [at, changed](bool v) { if (auto* t = at()) { t->OneShot = v; changed(false); } },
                        "On: fires once when the hold time is reached. Off: fires every frame after it while held.");
                if (trigger.Type == InputTriggerType::Tap)
                    card.Drag("Tap Release Time", [at]() { auto* t = at(); return t ? t->TapTime : 0.2f; },
                        [at, changed](float v) { if (auto* t = at()) { t->TapTime = v; changed(false); } }, 0.01f, 0.0f, 5.0f, "{:.2f} s",
                        "The key must be let go within this many seconds (held longer: Canceled).");
                card.Button("Remove Trigger", [list, i, changed]()
                {
                    if (auto* v = list(); v && i < v->size())
                    {
                        v->erase(v->begin() + static_cast<std::ptrdiff_t>(i));
                        changed(true);
                    }
                });
            }
            rows.Button("Add Trigger", [list, changed]() { if (auto* v = list()) { v->push_back({}); changed(true); } },
                        "Adds a Down trigger; pick its Type in its card.");
        }

        void BuildModifiers(NoxUI::UIPropertyRows& rows, const std::string& owner, std::function<std::vector<InputModifier>*()> list,
                            std::function<void(bool)> changed, std::unordered_map<std::string, bool>& expanded)
        {
            std::vector<InputModifier>* modifiers = list();
            if (!modifiers)
                return;
            for (size_t i = 0; i < modifiers->size(); ++i)
            {
                const InputModifier& modifier = (*modifiers)[i];
                auto at = [list, i]() -> InputModifier* { auto* v = list(); return v && i < v->size() ? &(*v)[i] : nullptr; };
                NoxUI::UIPropertyRows card = rows.Section(owner + " Modifier " + std::to_string(i + 1) + ": " + ModifierLabels()[static_cast<size_t>(modifier.Type)],
                                                          true, &expanded);
                card.Choice("Type", ModifierLabels(),
                    [at]() { auto* m = at(); return m ? static_cast<int>(m->Type) : 0; },
                    [at, changed](int index) { if (auto* m = at()) { m->Type = static_cast<InputModifierType>(index); changed(true); } },
                    "Dead Zone: small values read as 0 (stick drift). Negate: flips values (S and A in a move). Swizzle: moves the key's X "
                    "into Y (W and S in a move). Scalar: multiplies (sensitivity). They run top to bottom.");
                switch (modifier.Type)
                {
                case InputModifierType::DeadZone:
                    card.Choice("Dead Zone Type", { "Radial", "Axial" },
                        [at]() { auto* m = at(); return m ? static_cast<int>(m->DeadZone) : 0; },
                        [at, changed](int index) { if (auto* m = at()) { m->DeadZone = static_cast<InputDeadZoneKind>(index); changed(false); } },
                        "Radial: on the length of the values together (a stick: no square corners). Axial: on each value by itself.");
                    card.Drag("Lower Threshold", [at]() { auto* m = at(); return m ? m->Lower : 0.2f; },
                        [at, changed](float v) { if (auto* m = at()) { m->Lower = v; changed(false); } }, 0.01f, 0.0f, 1.0f, "{:.2f}",
                        "Values below this read as 0.");
                    card.Drag("Upper Threshold", [at]() { auto* m = at(); return m ? m->Upper : 1.0f; },
                        [at, changed](float v) { if (auto* m = at()) { m->Upper = v; changed(false); } }, 0.01f, 0.0f, 1.0f, "{:.2f}",
                        "Values above this read as 1; in between they are scaled to 0..1.");
                    break;
                case InputModifierType::Negate:
                    card.Check("X", [at]() { auto* m = at(); return m && m->NegateX; }, [at, changed](bool v) { if (auto* m = at()) { m->NegateX = v; changed(false); } });
                    card.Check("Y", [at]() { auto* m = at(); return m && m->NegateY; }, [at, changed](bool v) { if (auto* m = at()) { m->NegateY = v; changed(false); } });
                    card.Check("Z", [at]() { auto* m = at(); return m && m->NegateZ; }, [at, changed](bool v) { if (auto* m = at()) { m->NegateZ = v; changed(false); } });
                    break;
                case InputModifierType::Swizzle:
                    card.Choice("Order", Names(InputSwizzleOrderNames()),
                        [at]() { auto* m = at(); return m ? static_cast<int>(m->Order) : 0; },
                        [at, changed](int index) { if (auto* m = at()) { m->Order = static_cast<InputSwizzleOrder>(index); changed(false); } },
                        "Where X, Y and Z go. YXZ swaps X and Y: a key's 1 (in X) becomes Y -- forward in a move.");
                    break;
                case InputModifierType::Scale:
                    card.Drag("Scalar X", [at]() { auto* m = at(); return m ? m->Scale.X : 1.0f; }, [at, changed](float v) { if (auto* m = at()) { m->Scale.X = v; changed(false); } }, 0.01f);
                    card.Drag("Scalar Y", [at]() { auto* m = at(); return m ? m->Scale.Y : 1.0f; }, [at, changed](float v) { if (auto* m = at()) { m->Scale.Y = v; changed(false); } }, 0.01f);
                    card.Drag("Scalar Z", [at]() { auto* m = at(); return m ? m->Scale.Z : 1.0f; }, [at, changed](float v) { if (auto* m = at()) { m->Scale.Z = v; changed(false); } }, 0.01f);
                    break;
                }
                card.Button("Remove Modifier", [list, i, changed]()
                {
                    if (auto* v = list(); v && i < v->size())
                    {
                        v->erase(v->begin() + static_cast<std::ptrdiff_t>(i));
                        changed(true);
                    }
                });
            }
            rows.Button("Add Modifier", [list, changed]() { if (auto* v = list()) { v->push_back({}); changed(true); } },
                        "Adds a Dead Zone; pick its Type in its card.");
        }
    }

    // ---- Shared window ----

    InputAssetEditorBase::InputAssetEditorBase(AssetHandle handle)
        : m_Handle(handle), m_Name(AssetDisplayName(handle))
    {
    }

    Ref<NoxUI::UIElement> InputAssetEditorBase::BuildUI()
    {
        auto root = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 6.0f);
        root->WidthMode = NoxUI::UISizeMode::Fill;
        root->HeightMode = NoxUI::UISizeMode::Fill;
        root->StyleClass = "Surface";
        root->DrawBackground = true;
        root->Padding = NoxUI::UIThickness::All(10.0f);

        auto bar = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 8.0f);
        bar->WidthMode = NoxUI::UISizeMode::Fill;
        Ref<NoxUI::UIButton> save(new NoxUI::UIButton("Save", [this]() { Save(); }));
        m_SaveButton = save;
        bar->AddChild(save);
        auto status = NoxUI::Label("", 13.0f);
        status->UseColorOverride = true;
        status->ColorOverride = NoxUI::ThemeColor("TextMuted", { 0.58f, 0.64f, 0.74f, 1.0f });
        status->VAlign = NoxUI::UIAlignment::Center;
        m_Status = status;
        bar->AddChild(status);
        root->AddChild(bar);

        auto scroll = NoxUI::MakeUI<NoxUI::UIScrollView>();
        scroll->WidthMode = NoxUI::UISizeMode::Fill;
        scroll->HeightMode = NoxUI::UISizeMode::Fill;
        scroll->ChildSpacing = 6.0f;
        root->AddChild(scroll);

        m_Body = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 6.0f);
        m_Body->WidthMode = NoxUI::UISizeMode::Fill;
        scroll->AddChild(m_Body);
        m_Rebuild = true;
        Update();
        return root;
    }

    void InputAssetEditorBase::Changed(bool rebuild)
    {
        ApplyToAsset();
        m_Dirty = Serialized() != m_SavedText;
        if (rebuild)
            m_Rebuild = true;
    }

    void InputAssetEditorBase::Save()
    {
        if (!m_Dirty)
            return;
        if (WriteFile(AssetFile(m_Handle)))
        {
            m_SavedText = Serialized();
            m_Dirty = false;
            if (Notify)
                Notify({ NoxUI::UINotificationSeverity::Success, std::string("Saved ") + GetKind(), m_Name });
        }
        else if (Notify)
            Notify({ NoxUI::UINotificationSeverity::Error, std::string("Not saved: ") + GetKind(), m_Name + " could not be written -- see the Output Log." });
    }

    bool InputAssetEditorBase::RevertToDisk()
    {
        if (!ReadFile())
        {
            if (Notify)
                Notify({ NoxUI::UINotificationSeverity::Error, "Changes not discarded", m_Name + ": the file could not be read back. The edits stay." });
            return false;
        }
        ApplyToAsset();
        m_Dirty = false;
        m_Rebuild = true;
        return true;
    }

    void InputAssetEditorBase::Update()
    {
        if (!m_Body)
            return;
        if (auto* save = static_cast<NoxUI::UIButton*>(m_SaveButton.get()))
        {
            save->SetEnabled(m_Dirty);
            save->StyleVariant = m_Dirty ? "primary" : "";
            save->Tooltip = m_Dirty ? "Write it to its file" : "Saved: nothing changed since";
        }
        if (auto* status = static_cast<NoxUI::UILabel*>(m_Status.get()))
        {
            std::string text = Project::GetActive() ? AssetManager::GetMetadata(m_Handle).FilePath.generic_string() : std::string();
            if (m_Dirty)
                text += "   |   unsaved (Play already uses the edits)";
            status->Text = text;
        }
        UpdateEditor();
        if (!m_Rebuild)
            return;
        m_Rebuild = false;
        m_Body->ClearChildren();
        BuildBody(*m_Body);
    }

    // ---- Input Action ----

    InputActionEditor::InputActionEditor(AssetHandle handle) : InputAssetEditorBase(handle) { m_Loaded = ReadFile(); }

    std::string InputActionEditor::Serialized() const { return SerializeInputAction(m_Data); }

    void InputActionEditor::ApplyToAsset()
    {
        if (auto* asset = AssetManager::FindLoadedAsset<InputActionAsset>(m_Handle))
            asset->Data = m_Data;
    }

    bool InputActionEditor::WriteFile(const std::filesystem::path& path) const { return InputAssetIO::SaveAction(path, m_Data); }

    bool InputActionEditor::ReadFile()
    {
        std::string text, error;
        InputActionData data;
        if (!ReadWhole(AssetFile(m_Handle), text) || !DeserializeInputAction(text, data, &error))
            return false;
        m_Data = std::move(data);
        m_SavedText = Serialized();
        return true;
    }

    void InputActionEditor::BuildBody(NoxUI::UIStackBox& body)
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        NoxUI::UIPropertyRows rows(Ref<NoxUI::UIStackBox>(&body), uiLayer ? &uiLayer->GetContext() : nullptr);
        rows.Note("Scripts read this action by its file name: Input.Action(\"" + m_Name + "\"). Keys are bound to it in an Input Mapping Context.");
        auto changed = [this](bool rebuild) { Changed(rebuild); };

        NoxUI::UIPropertyRows action = rows.Section("Action", true, m_Expanded.Get());
        action.String("Description", &m_Data.Description, "What it does (for you)", [this]() { Changed(); });
        action.Choice("Value Type", { "Digital (bool)", "Axis1D (float)", "Axis2D (Vector2)", "Axis3D (Vector3)" },
            [this]() { return static_cast<int>(m_Data.ValueType); },
            [this](int index) { m_Data.ValueType = static_cast<InputValueType>(index); Changed(); },
            "Digital: a button (Jump). Axis1D: one value (Zoom). Axis2D: X and Y (Move, Look). Axis3D: X, Y, Z.");
        action.Choice("Accumulation", { "Sum", "Highest Absolute" },
            [this]() { return static_cast<int>(m_Data.Accumulation); },
            [this](int index) { m_Data.Accumulation = static_cast<InputAccumulation>(index); Changed(); },
            "How several keys add up: Sum (W and S together cancel), or per value the one furthest from 0.");
        action.Check("Consume Input", [this]() { return m_Data.ConsumeInput; }, [this](bool v) { m_Data.ConsumeInput = v; Changed(); },
            "On: a key this action uses (while actuated) is not seen by lower-priority mapping contexts.");

        NoxUI::UIPropertyRows triggers = rows.Section("Triggers", true, m_Expanded.Get(),
            "When the action fires. Used by every mapping of this action that has no triggers of its own.");
        BuildTriggers(triggers, "Action", [this]() { return &m_Data.Triggers; }, changed, m_Expanded.Map,
                      "None: an implicit Down (fires every frame a key is held) unless a mapping has its own.");

        NoxUI::UIPropertyRows modifiers = rows.Section("Modifiers", true, m_Expanded.Get(),
            "Change the value after each mapping's own modifiers (a dead zone or a sensitivity for every key).");
        BuildModifiers(modifiers, "Action", [this]() { return &m_Data.Modifiers; }, changed, m_Expanded.Map);
    }

    // ---- Input Mapping Context ----

    InputMappingContextEditor::InputMappingContextEditor(AssetHandle handle) : InputAssetEditorBase(handle) { m_Loaded = ReadFile(); }

    std::string InputMappingContextEditor::Serialized() const { return SerializeInputMappingContext(m_Data); }

    void InputMappingContextEditor::ApplyToAsset()
    {
        if (auto* asset = AssetManager::FindLoadedAsset<InputMappingContextAsset>(m_Handle))
            asset->Data = m_Data;
    }

    bool InputMappingContextEditor::WriteFile(const std::filesystem::path& path) const { return InputAssetIO::SaveContext(path, m_Data); }

    bool InputMappingContextEditor::ReadFile()
    {
        std::string text, error;
        InputMappingContextData data;
        if (!ReadWhole(AssetFile(m_Handle), text) || !DeserializeInputMappingContext(text, data, &error))
            return false;
        m_Data = std::move(data);
        m_SavedText = Serialized();
        return true;
    }

    void InputMappingContextEditor::UpdateEditor()
    {
        ++m_Frame;
        if (m_Listening < 0 || m_Frame <= m_ListenFrame)
            return;
        const Key pressed = Input::GetDevices().FirstPressedKey();
        if (pressed == Key::None)
            return;
        if (pressed != Key::Escape)
            if (InputKeyMapping* mapping = Mapping(static_cast<size_t>(m_Listening)))
                mapping->BoundKey = pressed;
        m_Listening = -1;
        Changed(true);
    }

    void InputMappingContextEditor::AddPreset(bool look, AssetHandle action)
    {
        auto add = [&](Key key, std::vector<InputModifier> modifiers)
        {
            InputKeyMapping mapping;
            mapping.Action = action;
            mapping.BoundKey = key;
            mapping.Modifiers = std::move(modifiers);
            m_Data.Mappings.push_back(std::move(mapping));
        };
        InputModifier swizzle;
        swizzle.Type = InputModifierType::Swizzle;
        swizzle.Order = InputSwizzleOrder::YXZ;
        InputModifier negateX;
        negateX.Type = InputModifierType::Negate;
        negateX.NegateY = negateX.NegateZ = false;
        InputModifier negateY;
        negateY.Type = InputModifierType::Negate;
        negateY.NegateX = negateY.NegateZ = false;
        InputModifier deadZone; // (Radial 0.2..1)
        if (!look)
        {
            add(Key::W, { swizzle });
            add(Key::S, { swizzle, negateY });
            add(Key::A, { negateX });
            add(Key::D, {});
            add(Key::GamepadLeftStick, { deadZone });
        }
        else
        {
            add(Key::MouseXY, {});
            add(Key::GamepadRightStick, { deadZone });
        }
        Changed(true);
    }

    void InputMappingContextEditor::BuildBody(NoxUI::UIStackBox& body)
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        NoxUI::UIContext* context = uiLayer ? &uiLayer->GetContext() : nullptr;
        NoxUI::UIPropertyRows rows(Ref<NoxUI::UIStackBox>(&body), context);
        rows.Note("Keys bound to Input Actions. Turn it on in Project Settings > Input (from the start of Play) or from a script: "
                  "Input.AddMappingContext(\"" + m_Name + "\", priority).");
        auto changed = [this](bool rebuild) { Changed(rebuild); };

        NoxUI::UIPropertyRows top = rows.Section("Context", true, m_Expanded.Get());
        top.String("Description", &m_Data.Description, "When it is on (for you)", [this]() { Changed(); });

        // Presets: W A S D + left stick (a move) / mouse + right stick (a look), for an action picked from the project's.
        for (int preset = 0; preset < 2; ++preset)
        {
            auto anchor = std::make_shared<NoxUI::UIElement*>(nullptr);
            const bool look = preset == 1;
            Ref<NoxUI::UIElement> button = top.Button(look ? "Add Mouse + Right Stick (Look)..." : "Add WASD + Left Stick (Move)...",
                [this, anchor, look]()
                {
                    NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
                    if (!ctx || !*anchor)
                        return;
                    ShowSearchableAssetPicker(*ctx, (*anchor)->GetBounds(), "Cancel", 0, CollectAssetPickerOptions({ AssetType::InputAction }),
                        [this, look](AssetHandle action) { if (action) AddPreset(look, action); });
                },
                look ? "Pick an Axis2D action (Look): adds Mouse XY and the right stick (with a dead zone)."
                     : "Pick an Axis2D action (Move): adds W (Swizzle), S (Swizzle + Negate Y), A (Negate X), D, and the left stick (with a dead zone).");
            *anchor = button.get();
        }

        NoxUI::UIPropertyRows mappings = rows.Section("Mappings", true, m_Expanded.Get());
        if (m_Data.Mappings.empty())
            mappings.Note("No mappings yet: Add Mapping, or a preset above.");
        for (size_t i = 0; i < m_Data.Mappings.size(); ++i)
        {
            const InputKeyMapping& mapping = m_Data.Mappings[i];
            const std::string title = std::to_string(i + 1) + ". " + std::string(KeyName(mapping.BoundKey)) + "  ->  " +
                                      AssetDisplayName(mapping.Action, "(no action)");
            NoxUI::UIPropertyRows card = mappings.Section(title, true, m_Expanded.Get());

            InspectorCardBuilder slot{ card.GetBody(), {}, context };
            slot.AddAssetSlot("Action", mapping.Action, { AssetType::InputAction },
                [this, i](AssetHandle action) { if (InputKeyMapping* m = Mapping(i)) { m->Action = action; Changed(true); } }, "(pick an Input Action)");

            card.Choice("Key", KeyNames(),
                [this, i]() { const InputKeyMapping* m = Mapping(i); return m ? KeyIndex(m->BoundKey) : 0; },
                [this, i](int index)
                {
                    if (InputKeyMapping* m = Mapping(i); m && index >= 0 && static_cast<size_t>(index) < AllKeys().size())
                    {
                        m->BoundKey = AllKeys()[static_cast<size_t>(index)];
                        Changed(true);
                    }
                },
                "The key, mouse button or axis, or gamepad button or axis. W is the key's place: the key left of E on any layout.");
            const bool listening = m_Listening == static_cast<int>(i);
            card.Button(listening ? "Press a key, button or stick... (Esc cancels)" : "Press a Key...",
                [this, i]()
                {
                    m_Listening = m_Listening == static_cast<int>(i) ? -1 : static_cast<int>(i);
                    m_ListenFrame = m_Frame;
                    m_Rebuild = true;
                },
                "Then press the key (or a mouse button, or a gamepad button, trigger or stick) to bind. The key also reaches the editor: "
                "pick an editor shortcut key from the Key list instead.");
            card.Text([this, i]()
            {
                const InputKeyMapping* m = Mapping(i);
                if (!m || !m->Action)
                    return std::string("Pick the action this key drives.");
                const Ref<InputActionAsset> action = AssetManager::GetAssetType(m->Action) == AssetType::InputAction
                    ? AssetManager::GetAsset<InputActionAsset>(m->Action) : Ref<InputActionAsset>();
                if (!action)
                    return std::string("The action asset is missing.");
                const bool button = GetKeyKind(m->BoundKey) == KeyKind::Button;
                const bool hasSwizzle = std::any_of(m->Modifiers.begin(), m->Modifiers.end(), [](const InputModifier& x) { return x.Type == InputModifierType::Swizzle; });
                if (action->Data.ValueType == InputValueType::Axis2D && button && !hasSwizzle)
                    return std::string("A key gives 1 in X (right). For forward / back on an Axis2D action add a Swizzle modifier (YXZ); for left / back add Negate.");
                if (action->Data.ValueType == InputValueType::Bool && GetKeyKind(m->BoundKey) != KeyKind::Button)
                    return std::string("An axis on a Digital action: it is pressed past the trigger's Actuation Threshold (0.5).");
                return std::string();
            });
            card.String("Player Mappable Name", &m_Data.Mappings[i].PlayerMappableName, "Empty: the player cannot rebind it",
                [this]() { Changed(); }, "Set it (\"Jump\", \"MoveForward\") to let the player rebind this key (Input.Rebind); "
                                         "the choice is saved per player. Two mappings with one name are rebound together.");
            card.String("Display Name", &m_Data.Mappings[i].DisplayName, "What a controls menu shows (\"Move Forward\")", [this]() { Changed(); });

            BuildModifiers(card, "Mapping", [this, i]() { InputKeyMapping* m = Mapping(i); return m ? &m->Modifiers : nullptr; }, changed, m_Expanded.Map);
            BuildTriggers(card, "Mapping", [this, i]() { InputKeyMapping* m = Mapping(i); return m ? &m->Triggers : nullptr; }, changed, m_Expanded.Map,
                          "No triggers: the action's are used (or an implicit Down).");

            card.Button("Duplicate Mapping", [this, i]()
            {
                if (const InputKeyMapping* m = Mapping(i))
                {
                    InputKeyMapping copy = *m;
                    m_Data.Mappings.insert(m_Data.Mappings.begin() + static_cast<std::ptrdiff_t>(i) + 1, std::move(copy));
                    Changed(true);
                }
            });
            card.Button("Remove Mapping", [this, i]()
            {
                if (i < m_Data.Mappings.size())
                {
                    m_Data.Mappings.erase(m_Data.Mappings.begin() + static_cast<std::ptrdiff_t>(i));
                    if (m_Listening >= 0)
                        m_Listening = -1;
                    Changed(true);
                }
            });
        }
        mappings.Button("Add Mapping", [this]() { m_Data.Mappings.push_back({}); Changed(true); }, "A new row: pick its Action and Key.");
    }
}

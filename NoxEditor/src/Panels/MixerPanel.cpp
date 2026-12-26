#include "MixerPanel.h"
#include "Panels/PanelSplit.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_scancode.h>

#include "PanelChrome.h"
#include "Panels/InspectorWidgets.h"
#include <NoxUI/Widgets/UIPropertyRows.h>
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/EditorAssetManager.h"
#include <NoxAudio/AudioDSP.h>
#include <NoxAudio/AudioEffects.h>
#include "NoxCore/Audio/AudioEngine.h"
#include "NoxCore/Audio/SpatialAudio.h"
#include "NoxCore/Core/UUID.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Renderer/Font.h"
#include <NoxUI/Widgets/UILevelMeter.h>
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Rendering/UISvgIcons.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UICheckBox.h>
#include <NoxUI/Widgets/UIDragScalar.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIMenu.h>
#include <NoxUI/Widgets/UIModal.h>
#include <NoxUI/Widgets/UIPopup.h>
#include <NoxUI/Widgets/UIScrollView.h>
#include <NoxUI/Widgets/UITextInput.h>

namespace Nox
{
    namespace
    {
        constexpr float kMinDb = -60.0f; // the meters' floor
        constexpr float kMaxDb = 6.0f;
        constexpr float kFaderMinDb = NoxAudio::AudioDSP::kSilenceDb;
        constexpr float kFaderMaxDb = 12.0f;
        constexpr float kSlotHeight = 32.0f; // a strip's effect / send / ducking slot
        constexpr NoxUI::UIThemeToken kOverride{ "MixerOverride", { 1.0f, 0.8f, 0.4f, 1.0f } };

        glm::vec4 Token(const NoxUI::UITheme& theme, const char* name, const NoxUI::UIColor& fallback)
        {
            const NoxUI::UIColor c = theme.GetToken(name, fallback);
            return { c.r, c.g, c.b, c.a };
        }

        std::string DbText(float db) { char t[32]; std::snprintf(t, sizeof(t), db <= kFaderMinDb ? "-inf dB" : "%.1f dB", db); return t; }

        // A vertical fader in dB: drag up / down (Shift: finer), double-click 0 dB, right-click its menu.
        class MixerFader final : public NoxUI::UIElement
        {
        public:
            std::function<float()> Get;
            std::function<void(float)> Set;
            std::function<bool()> Overridden;
            std::function<void(const NoxUI::UIVec2&)> OnContext;
            bool Dragging() const { return m_Dragging; }

            MixerFader() { HitTestMode = NoxUI::UIHitTestMode::Self; }

            bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button == 3 && OnContext)
                {
                    OnContext(e.Position);
                    return true;
                }
                if (e.Button != 1)
                    return false;
                const auto now = std::chrono::steady_clock::now();
                if (now - m_LastClick < std::chrono::milliseconds(350) && Set)
                    Set(0.0f);
                m_LastClick = now;
                m_Dragging = true;
                m_LastY = e.Position.y;
                return true;
            }
            bool OnPointerMove(const NoxUI::UIPointerEvent& e) override
            {
                if (!m_Dragging || !Get || !Set)
                    return false;
                const float perPixel = (kFaderMaxDb - kFaderMinDb) / std::max(GetBounds().Height(), 40.0f) * ((e.Modifiers & NoxUI::UIMod::Shift) ? 0.2f : 1.0f);
                Set(std::clamp(Get() - (e.Position.y - m_LastY) * perPixel, kFaderMinDb, kFaderMaxDb));
                m_LastY = e.Position.y;
                return true;
            }
            bool OnPointerUp(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button == 1)
                    m_Dragging = false;
                return true;
            }

        protected:
            NoxUI::UIVec2 ComputeDesiredSize() override { return { 28.0f, 120.0f }; }
            void OnUpdate(float) override
            {
                if (Get)
                    Tooltip = DbText(Get()) + "\nDrag (Shift: finer); double-click: 0 dB; right-click: its menu";
            }
            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme) override
            {
                const NoxUI::UIRect b = GetBounds();
                const float cx = (b.Min.x + b.Max.x) * 0.5f;
                d.AddRoundedRect({ cx - 2.0f, b.Min.y }, { cx + 2.0f, b.Max.y }, Token(theme, "FaderTrack", { 0.122f, 0.141f, 0.188f, 1.0f }), glm::vec4(2.0f));
                const float zero = b.Min.y + b.Height() * (1.0f - (0.0f - kFaderMinDb) / (kFaderMaxDb - kFaderMinDb));
                d.AddRoundedRect({ b.Min.x + 4.0f, zero }, { b.Max.x - 4.0f, zero + 1.0f }, NoxUI::ThemeColor("FaderZeroLine", { 0.439f, 0.478f, 0.549f, 1.0f }));
                const float value = Get ? Get() : 0.0f;
                const float y = b.Min.y + b.Height() * (1.0f - (value - kFaderMinDb) / (kFaderMaxDb - kFaderMinDb));
                const bool overridden = Overridden && Overridden();
                const glm::vec4 knob = overridden ? kOverride : Token(theme, "FaderKnob", { 0.792f, 0.784f, 0.757f, 1.0f });
                d.AddRoundedRect({ b.Min.x + 2.0f, y - 6.0f }, { b.Max.x - 2.0f, y + 6.0f }, knob, glm::vec4(3.0f));
            }

        private:
            bool m_Dragging = false;
            float m_LastY = 0.0f;
            std::chrono::steady_clock::time_point m_LastClick{};
        };

        // A row that opens a menu on right-click (a value's Reset / Remove from Snapshot, a snapshot's Rename / Duplicate / Delete).
        class ContextBox final : public NoxUI::UIStackBox
        {
        public:
            explicit ContextBox(NoxUI::UIOrientation orientation) : NoxUI::UIStackBox(orientation, 6.0f) {}
            std::function<void(const NoxUI::UIVec2&)> OnContext;
            bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button == 3 && OnContext)
                {
                    OnContext(e.Position);
                    return true;
                }
                return NoxUI::UIStackBox::OnPointerDown(e);
            }
        };

        // A horizontal row of fixed-width strips that scrolls sideways with the wheel (the strips can be wider than the window).
        class StripRow final : public NoxUI::UIElement
        {
        public:
            float Spacing = 6.0f;
            float StripWidth = 150.0f; // (the theme's MixerStrip metrics strip_width)
            StripRow() { ClipChildren = true; HitTestMode = NoxUI::UIHitTestMode::Self; WidthMode = NoxUI::UISizeMode::Fill; }
            bool OnMouseWheel(const NoxUI::UIPointerEvent& e) override
            {
                m_Scroll = std::clamp(m_Scroll - (e.ScrollDelta.y + e.ScrollDelta.x) * 48.0f, 0.0f, MaxScroll());
                return true;
            }
            // The scroll bar under the strips (shown only when they are wider than the window): drag its thumb, or click the track.
            bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button != 1 || MaxScroll() <= 0.0f || e.Position.y < GetBounds().Max.y - kBarZone)
                    return NoxUI::UIElement::OnPointerDown(e);
                const NoxUI::UIRect thumb = Thumb();
                if (e.Position.x < thumb.Min.x || e.Position.x > thumb.Max.x) // (the track: the thumb's centre jumps there)
                    m_Scroll = std::clamp((e.Position.x - GetBounds().Min.x - thumb.Width() * 0.5f) / TrackScale(), 0.0f, MaxScroll());
                m_Dragging = true;
                m_DragX = e.Position.x;
                m_DragScroll = m_Scroll;
                return true;
            }
            bool OnPointerMove(const NoxUI::UIPointerEvent& e) override
            {
                if (!m_Dragging)
                    return NoxUI::UIElement::OnPointerMove(e);
                m_Scroll = std::clamp(m_DragScroll + (e.Position.x - m_DragX) / TrackScale(), 0.0f, MaxScroll());
                return true;
            }
            bool OnPointerUp(const NoxUI::UIPointerEvent& e) override
            {
                if (!m_Dragging)
                    return NoxUI::UIElement::OnPointerUp(e);
                m_Dragging = false;
                return true;
            }

        protected:
            NoxUI::UIVec2 ComputeDesiredSize() override
            {
                // Each strip is measured here: a container that skips its children's Measure leaves their desired sizes at 0 -- the
                // slots were 0 px high (the effects and sends looked gone, "+" could not be clicked) and the meter and fader 0 px wide.
                float height = 330.0f;
                for (const auto& child : GetChildren())
                    if (child->Visible)
                        height = std::max(height, child->Measure().y);
                return { 300.0f, height };
            }
            void ArrangeChildren(const NoxUI::UIRect& content) override
            {
                float x = content.Min.x - m_Scroll;
                m_ContentWidth = 0.0f;
                for (const auto& child : GetChildren())
                {
                    if (!child->Visible)
                        continue;
                    child->Arrange({ { x, content.Min.y }, { x + StripWidth, content.Max.y - kBarZone } });
                    x += StripWidth + Spacing;
                    m_ContentWidth += StripWidth + Spacing;
                }
                m_ContentWidth = std::max(0.0f, m_ContentWidth - Spacing);
                m_Scroll = std::clamp(m_Scroll, 0.0f, MaxScroll());
            }
            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme) override
            {
                NoxUI::UIElement::OnPaint(d, theme);
                if (MaxScroll() <= 0.0f)
                    return;
                const NoxUI::UIRect b = GetBounds();
                const float y = b.Max.y - 7.0f;
                const bool hot = m_Dragging || NoxUI::HasState(GetState(), NoxUI::UIState::Hovered);
                // (the tokens NoxUI's own scroll bar uses: ScrollThumb / ScrollThumbHover on Background)
                const auto token = [&theme](const char* name, const NoxUI::UIColor& fallback) { const NoxUI::UIColor c = theme.GetToken(name, fallback); return glm::vec4(c.r, c.g, c.b, c.a); };
                d.AddRoundedRect({ b.Min.x, y - 3.0f }, { b.Max.x, y + 3.0f }, token("Background", { 0.063f, 0.075f, 0.106f, 1.0f }), glm::vec4(3.0f));
                const NoxUI::UIRect thumb = Thumb();
                d.AddRoundedRect(thumb.Min, thumb.Max, hot ? token("ScrollThumbHover", theme.GetToken("TextMuted", { 0.58f, 0.62f, 0.69f, 1.0f }))
                                                           : token("ScrollThumb", theme.GetToken("Border", { 0.20f, 0.235f, 0.32f, 1.0f })), glm::vec4(3.0f));
            }

        private:
            static constexpr float kBarZone = 14.0f; // (the height kept under the strips for the bar)
            float MaxScroll() const { return std::max(0.0f, m_ContentWidth - GetBounds().Width()); }
            float TrackScale() const { return m_ContentWidth > 0.0f ? GetBounds().Width() / m_ContentWidth : 1.0f; }
            NoxUI::UIRect Thumb() const
            {
                const NoxUI::UIRect b = GetBounds();
                const float width = std::max(40.0f, b.Width() * TrackScale());
                const float x = b.Min.x + (MaxScroll() > 0.0f ? (b.Width() - width) * m_Scroll / MaxScroll() : 0.0f);
                const float y = b.Max.y - 7.0f;
                return { { x, y - 3.0f }, { x + width, y + 3.0f } };
            }
            float m_Scroll = 0.0f;
            float m_ContentWidth = 0.0f;
            bool m_Dragging = false;
            float m_DragX = 0.0f, m_DragScroll = 0.0f;
        };

        Ref<NoxUI::UILabel> Muted(const std::string& text, float size = 13.0f)
        {
            Ref<NoxUI::UILabel> label(new NoxUI::UILabel(text, size));
            label->UseColorOverride = true;
            label->ColorOverride = NoxUI::ThemeColor("TextMuted", { 0.60f, 0.64f, 0.72f, 1.0f });
            label->VAlign = NoxUI::UIAlignment::Center;
            return label;
        }

        // Buses `bus` may route into (Output To, a send, a sidechain or ducking source) without closing a loop.
        std::vector<NoxUI::UIMenuItem> BusMenu(const AudioMixerData& data, uint64_t current, bool allowNone, const std::function<bool(const AudioMixerBus&)>& allowed,
                                            const std::function<void(uint64_t)>& pick)
        {
            std::vector<NoxUI::UIMenuItem> items;
            if (allowNone)
                items.push_back({ "None", "", [pick]() { pick(0); }, false, true, current == 0 });
            for (const AudioMixerBus& candidate : data.Buses)
                if (allowed(candidate))
                {
                    const uint64_t id = candidate.Id;
                    items.push_back({ candidate.Name, "", [pick, id]() { pick(id); }, false, true, id == current });
                }
            if (items.empty())
                items.push_back({ "No bus fits (it would loop)", "", {}, false, false, false, true });
            return items;
        }

        std::string BusName(const AudioMixerData& data, uint64_t id, const char* none = "None")
        {
            const AudioMixerBus* bus = data.FindBus(id);
            return bus ? bus->Name : std::string(none);
        }

        // Mixer B's colours (DefaultDark.nstyle): a slot's inset (MixerSlot), its bypass switch on (MixerSlotOn) and bypassed
        // (MixerSlotBypassed), a send's level fill (MixerSendFill), the hatched gain-reduction band on the meter (MixerGainReduction).
        constexpr NoxUI::UIThemeToken kSlot{ "MixerSlot", { 0.122f, 0.141f, 0.188f, 1.0f } };
        constexpr NoxUI::UIThemeToken kSlotOn{ "MixerSlotOn", { 0.529f, 0.851f, 0.424f, 1.0f } };
        constexpr NoxUI::UIThemeToken kSlotBypassed{ "MixerSlotBypassed", { 0.282f, 0.31f, 0.369f, 1.0f } };
        constexpr NoxUI::UIThemeToken kSendFill{ "MixerSendFill", { 0.416f, 0.804f, 1.0f, 1.0f } };
        constexpr NoxUI::UIThemeToken kDuck{ "MixerDuck", { 1.0f, 0.8f, 0.4f, 1.0f } };
        constexpr NoxUI::UIThemeToken kGainReduction{ "MixerGainReduction", { 1.0f, 0.8f, 0.4f, 1.0f } };
        constexpr NoxUI::UIThemeToken kSlotText{ "Text", { 0.996f, 0.98f, 0.925f, 1.0f } };
        constexpr NoxUI::UIThemeToken kSlotMuted{ "TextMuted", { 0.439f, 0.478f, 0.549f, 1.0f } };
        constexpr NoxUI::UIThemeToken kSlotPicked{ "MixerSlotPicked", { 0.996f, 0.98f, 0.925f, 1.0f } };
        constexpr NoxUI::UIThemeToken kSlotHover{ "Surface2", { 0.173f, 0.196f, 0.251f, 1.0f } };

        // The slot's number in a few characters (its unit in the tooltip): -0.3, -20, 20k.
        std::string SlotNumber(float value)
        {
            char text[32];
            const float a = std::fabs(value);
            if (value <= kFaderMinDb)
                std::snprintf(text, sizeof(text), "-inf");
            else if (a >= 1000.0f)
                std::snprintf(text, sizeof(text), "%.0fk", value / 1000.0f);
            else if (a >= 10.0f)
                std::snprintf(text, sizeof(text), "%.0f", value);
            else
                std::snprintf(text, sizeof(text), "%.1f", value);
            return text;
        }

        // The parameter a slot shows on the strip for each effect type (the one most changed while mixing): Limiter Ceiling,
        // Compressor / Gate Threshold, EQ / Distortion Output (EQ) or Drive, Filter Frequency, the reverbs' and Delay's Wet, the
        // modulation effects' Mix, Bitcrusher Bits. Names as AudioEffects.cpp gives them; -1: none.
        int KeyParameter(const NoxAudio::AudioEffectInfo& info)
        {
            const char* name = "";
            switch (info.Type)
            {
            case NoxAudio::AudioEffectType::EQ: name = "Output"; break;
            case NoxAudio::AudioEffectType::Filter: name = "Frequency"; break;
            case NoxAudio::AudioEffectType::Compressor: name = "Threshold"; break;
            case NoxAudio::AudioEffectType::Limiter: name = "Ceiling"; break;
            case NoxAudio::AudioEffectType::Gate: name = "Threshold"; break;
            case NoxAudio::AudioEffectType::Delay:
            case NoxAudio::AudioEffectType::Reverb:
            case NoxAudio::AudioEffectType::ConvolutionReverb:
            case NoxAudio::AudioEffectType::AcousticReverb: name = "Wet"; break;
            case NoxAudio::AudioEffectType::Chorus:
            case NoxAudio::AudioEffectType::Flanger:
            case NoxAudio::AudioEffectType::Phaser: name = "Mix"; break;
            case NoxAudio::AudioEffectType::Distortion: name = "Drive"; break;
            case NoxAudio::AudioEffectType::Bitcrusher: name = "Bits"; break;
            default: break;
            }
            for (size_t p = 0; p < info.Parameters.size(); ++p)
                if (info.Parameters[p].Name == name)
                    return static_cast<int>(p);
            return -1;
        }

        // A slot on a strip (an effect, a send, the ducking, or "+"): its icon (a bypass switch for an effect), name, a small tag
        // ("pre"), its key value (drag sideways to change it, Shift: finer), a thin level fill for a send. Click: shown in the pane.
        class MixerSlot final : public NoxUI::UIElement
        {
        public:
            std::function<std::string()> Icon;
            std::function<glm::vec4()> IconColor;
            std::function<void()> OnIcon;       // the icon is a switch (an effect's bypass)
            std::function<std::string()> Name;
            std::function<bool()> Dimmed;       // bypassed: the name faint
            std::string Tag;                    // "pre"
            std::function<float()> GetValue;    // none: no value
            std::function<void(float)> SetValue;
            float Min = 0.0f, Max = 1.0f;
            bool Logarithmic = false;
            std::function<float()> Fill;        // 0..1: a send's level along the bottom
            std::function<bool()> Picked;
            std::function<void()> OnPick;
            std::function<void(const NoxUI::UIRect&)> OnPickAt; // ("+": its menu under it)
            std::function<void(const NoxUI::UIVec2&)> OnContext; // right-click: Bypass, Move Up / Down, Remove
            std::string PlusLabel;              // the "+" slot's text ("Add Effect")

            MixerSlot()
            {
                StyleClass = "MixerSlot";
                WidthMode = NoxUI::UISizeMode::Fill;
                HitTestMode = NoxUI::UIHitTestMode::Self;
                Interactive = true;
            }

            bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button == 3 && OnContext)
                {
                    if (OnPick)
                        OnPick();
                    OnContext(e.Position);
                    return true;
                }
                if (e.Button != 1)
                    return NoxUI::UIElement::OnPointerDown(e);
                m_Down = e.Position;
                m_Moved = false;
                m_OnValue = GetValue && SetValue && e.Position.x >= ValueLeft();
                m_Pressed = true;
                return true;
            }
            bool OnPointerMove(const NoxUI::UIPointerEvent& e) override
            {
                if (!m_Pressed || !m_OnValue)
                    return true;
                const float dx = e.Position.x - m_Down.x;
                if (!m_Moved && std::fabs(dx) < 3.0f)
                    return true;
                const float step = (e.Position.x - (m_Moved ? m_Last : m_Down.x)) * ((e.Modifiers & NoxUI::UIMod::Shift) ? 0.2f : 1.0f);
                m_Moved = true;
                m_Last = e.Position.x;
                // 200 px across the whole range (a log range per factor, as its field in the pane).
                const float v = GetValue();
                float next;
                if (Logarithmic && Min > 0.0f)
                    next = v * std::pow(Max / Min, step / 200.0f);
                else
                    next = v + (Max - Min) * step / 200.0f;
                SetValue(std::clamp(next, Min, Max));
                return true;
            }
            bool OnPointerUp(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button != 1 || !m_Pressed)
                    return NoxUI::UIElement::OnPointerUp(e);
                m_Pressed = false;
                if (m_Moved || !GetBounds().Contains(e.Position))
                    return true;
                if (OnIcon && e.Position.x < GetBounds().Min.x + IconRight())
                    OnIcon();
                else if (OnPickAt)
                    OnPickAt(GetBounds());
                else if (OnPick)
                    OnPick();
                return true;
            }

        protected:
            NoxUI::UIVec2 ComputeDesiredSize() override { return { 60.0f, kSlotHeight }; }
            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme&) override
            {
                const NoxUI::UIRect b = GetBounds();
                const bool hovered = NoxUI::HasState(GetState(), NoxUI::UIState::Hovered);
                const bool picked = Picked && Picked();
                const bool plus = !Name;
                if (plus)
                    d.AddRoundedRect(b.Min, b.Max, hovered ? glm::vec4(kSlotHover.Get()) : glm::vec4(0.0f), glm::vec4(4.0f), 1.0f, kSlot.Get());
                else
                    d.AddRoundedRect(b.Min, b.Max, hovered ? glm::vec4(kSlotHover.Get()) : glm::vec4(kSlot.Get()), glm::vec4(4.0f), picked ? 1.0f : 0.0f, kSlotPicked.Get());
                const float cy = (b.Min.y + b.Max.y) * 0.5f;
                if (plus)
                {
                    // "+ Add Effect": the icon and the words, centred (the bare "+" was easy to miss).
                    const glm::vec4 color = hovered ? glm::vec4(kSlotText.Get()) : glm::vec4(kSlotMuted.Get());
                    const float textWidth = PlusLabel.empty() ? 0.0f : NoxUI::UILabel::MeasureText(PlusLabel, nullptr, 13.0f).x;
                    const float total = 14.0f + (textWidth > 0.0f ? 6.0f + textWidth : 0.0f);
                    const float left = (b.Min.x + b.Max.x - total) * 0.5f;
                    NoxUI::UISvgIcons::Get().Draw(d, "lucide:plus", { left, cy - 7.0f }, { left + 14.0f, cy + 7.0f }, color);
                    if (textWidth > 0.0f)
                        d.AddText(PlusLabel, nullptr, { left + 20.0f, cy - 13.0f * 0.62f }, 13.0f, color);
                    return;
                }
                d.PushClipRect(b.Min, b.Max);
                float x = b.Min.x + 8.0f;
                if (Icon)
                {
                    NoxUI::UISvgIcons::Get().Draw(d, Icon(), { x, cy - 7.0f }, { x + 14.0f, cy + 7.0f }, IconColor ? IconColor() : glm::vec4(kSlotMuted.Get()));
                    x += 20.0f;
                }
                const bool dim = Dimmed && Dimmed();
                const float size = 14.0f;
                std::string value = GetValue ? SlotNumber(GetValue()) : std::string();
                const float valueWidth = value.empty() ? 0.0f : NoxUI::UILabel::MeasureText(value, nullptr, 13.0f).x;
                const float tagWidth = Tag.empty() ? 0.0f : NoxUI::UILabel::MeasureText(Tag, nullptr, 12.0f).x + 6.0f;
                const float nameRight = b.Max.x - 8.0f - valueWidth - tagWidth - (value.empty() ? 0.0f : 6.0f);
                // A name too long for the slot ends in "..." (never cut mid-letter); the whole name is in the tooltip.
                const std::string name = NoxUI::UILabel::ElideText(Name(), nullptr, size, std::max(0.0f, nameRight - x));
                d.AddText(name, nullptr, { x, cy - size * 0.62f }, size, dim ? kSlotBypassed.Get() : kSlotText.Get());
                if (!Tag.empty())
                    d.AddText(Tag, nullptr, { nameRight + 4.0f, cy - 12.0f * 0.62f }, 12.0f, kSlotMuted.Get());
                if (!value.empty())
                    d.AddText(value, nullptr, { b.Max.x - 8.0f - valueWidth, cy - 13.0f * 0.62f }, 13.0f, dim ? kSlotBypassed.Get() : kSlotText.Get());
                if (Fill)
                {
                    const float f = std::clamp(Fill(), 0.0f, 1.0f);
                    d.AddRoundedRect({ b.Min.x + 2.0f, b.Max.y - 3.0f }, { b.Min.x + 2.0f + (b.Width() - 4.0f) * f, b.Max.y - 1.0f }, kSendFill.Get(), glm::vec4(1.0f));
                }
                d.PopClipRect();
            }

        private:
            float IconRight() const { return Icon ? 26.0f : 0.0f; }
            float ValueLeft() const { return GetBounds().Max.x - 52.0f; } // (the value's end of the slot)
            NoxUI::UIVec2 m_Down{ 0.0f, 0.0f };
            float m_Last = 0.0f;
            bool m_Pressed = false, m_Moved = false, m_OnValue = false;
        };

        // The gain reduction drawn on a bus's meter: a hatched band growing down from the top by the amount (the meter's dB scale).
        class GainReductionBand final : public NoxUI::UIElement
        {
        public:
            uint64_t Bus = 0;
            GainReductionBand() { HitTestMode = NoxUI::UIHitTestMode::None; WidthMode = NoxUI::UISizeMode::Fill; HeightMode = NoxUI::UISizeMode::Fill; }
        protected:
            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme&) override
            {
                const float reduction = AudioMixer::GetMeter(Bus).GainReductionDb;
                if (reduction <= 0.05f)
                    return;
                const NoxUI::UIRect b = GetBounds();
                const float h = std::min(b.Height(), b.Height() * reduction / (kMaxDb - kMinDb));
                const glm::vec4 color = kGainReduction.Get();
                d.PushClipRect(b.Min, { b.Max.x, b.Min.y + h });
                d.AddRoundedRect(b.Min, { b.Max.x, b.Min.y + h }, { color.r, color.g, color.b, color.a * 0.25f });
                for (float x = b.Min.x - h; x < b.Max.x; x += 5.0f) // (45 degree stripes)
                    d.AddBezier({ x, b.Min.y + h }, { x + h / 3.0f, b.Min.y + h * 2.0f / 3.0f }, { x + h * 2.0f / 3.0f, b.Min.y + h / 3.0f }, { x + h, b.Min.y }, 1.5f, color);
                d.PopClipRect();
                char text[24];
                std::snprintf(text, sizeof(text), "-%.1f dB", reduction);
                Tooltip = std::string("Gain reduction now: ") + text;
            }
        };

        // A bus's strip: a card that selects its bus when clicked where none of its controls are.
        class StripCard final : public NoxUI::UIStackBox
        {
        public:
            std::function<void()> OnPick;
            StripCard() : NoxUI::UIStackBox(NoxUI::UIOrientation::Vertical, 0.0f)
            {
                StyleClass = "MixerStrip";
                DrawBackground = true;
                PaddingFromStyle = true;
                HeightMode = NoxUI::UISizeMode::Fill;
                HitTestMode = NoxUI::UIHitTestMode::Self;
            }
            bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button == 1 && OnPick)
                    return true; // (its up picks the bus)
                return NoxUI::UIStackBox::OnPointerDown(e);
            }
            bool OnPointerUp(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button == 1 && OnPick && GetBounds().Contains(e.Position))
                {
                    OnPick();
                    return true;
                }
                return NoxUI::UIStackBox::OnPointerUp(e);
            }
        };
    }

    void MixerPanel::Changed(bool structure)
    {
        if (structure)
            AudioMixer::NotifyStructureChanged();
        else
            AudioMixer::NotifyValuesChanged();
        m_PendingChange = true;
    }

    const Ref<NoxUI::UIElement>& MixerPanel::BuildUI(NoxUI::UIContext* context)
    {
        // Theme classes: MaterialEditorRoot / MaterialEditorBody (lines between the parts), ToolStrip / ToolGroup / ToolButton
        // (".danger": Mute while muting), PanelToolbar (the snapshots), MixerStrip (".on": the picked bus, ".picked": a slot of it
        // picked; metrics strip_width, strip_gap) / MixerStripName / MixerStripRoute / MixerMeterRow / MixerToggles / MixerSlotHeading /
        // MixerSlots, InspectorRoot + .MixerDetails / MixerPaneHeader / MixerPaneBus / MixerPaneTitle / MixerPaneBody, MixerValueLabel.
        m_Context = context;
        // Keys typed in the panel that its children leave (Ctrl+Z, Ctrl+Y) come to its root.
        Ref<NoxUI::UIStackBox> root(new NoxUI::UIStackBox(NoxUI::UIOrientation::Vertical, 0.0f));
        root->OnKey = [this](const NoxUI::UIKeyEvent& e) { return HandleKey(e); };
        root->WidthMode = NoxUI::UISizeMode::Fill;
        root->HeightMode = NoxUI::UISizeMode::Fill;
        root->StyleClass = "MaterialEditorRoot";
        root->DrawBackground = true;
        root->PaddingFromStyle = true;
        root->Focusable = true;
        m_Root = root;
        BuildToolbar(*root);

        auto body = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
        body->StyleClass = "MaterialEditorBody";
        body->WidthMode = NoxUI::UISizeMode::Fill;
        body->HeightMode = NoxUI::UISizeMode::Fill;
        root->AddChild(body);

        auto left = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        left->StyleClass = "MaterialEditorRoot";
        left->WidthMode = NoxUI::UISizeMode::Fill;
        left->HeightMode = NoxUI::UISizeMode::Fill;
        m_Snapshots = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        m_Snapshots->WidthMode = NoxUI::UISizeMode::Fill;
        m_Snapshots->HeightMode = NoxUI::UISizeMode::Auto;
        left->AddChild(m_Snapshots);
        m_Strips = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        m_Strips->StyleClass = "MixerStrips";
        m_Strips->PaddingFromStyle = true;
        m_Strips->WidthMode = NoxUI::UISizeMode::Fill;
        m_Strips->HeightMode = NoxUI::UISizeMode::Fill;
        left->AddChild(m_Strips);

        auto details = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        details->StyleClass = "InspectorRoot";
        details->StyleClasses = { "MixerDetails" };
        details->PaddingFromStyle = true;
        details->WidthMode = NoxUI::UISizeMode::Auto;
        details->HeightMode = NoxUI::UISizeMode::Fill;
        auto scroll = NoxUI::MakeUI<NoxUI::UIScrollView>();
        scroll->WidthMode = NoxUI::UISizeMode::Fill;
        scroll->HeightMode = NoxUI::UISizeMode::Fill;
        scroll->ChildSpacing = 0.0f;
        details->AddChild(scroll);
        m_Details = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        m_Details->StyleClass = "InspectorSections";
        m_Details->WidthMode = NoxUI::UISizeMode::Fill;
        m_Details->HeightMode = NoxUI::UISizeMode::Auto;
        scroll->AddChild(m_Details);
        // The strips | the Details, a divider between them (dragged width kept: PanelSplit).
        body->AddChild(MakeSidePanelSplit("Mixer.Details", left, details, false, "MixerDetails", 420.0f, 260.0f));

        m_Body = root;
        m_Rebuild = true;
        Update();
        return m_Root;
    }

    bool MixerPanel::HandleKey(const NoxUI::UIKeyEvent& e)
    {
        if ((e.Modifiers & NoxUI::UIMod::Ctrl) == 0)
            return false;
        const auto key = static_cast<NoxUI::UIKey>(e.KeyCode);
        if (key == NoxUI::UIKey::Z)
        {
            (e.Modifiers & NoxUI::UIMod::Shift) ? Redo() : Undo();
            return true;
        }
        if (key == NoxUI::UIKey::Y)
        {
            Redo();
            return true;
        }
        return false;
    }

    uint64_t MixerPanel::StructureSignature() const
    {
        // What changes the rows themselves (not the values they show).
        const AudioMixerData& data = AudioMixer::GetData();
        uint64_t h = 1469598103934665603ull;
        const auto mix = [&h](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
        const auto mixText = [&mix](const std::string& s) { for (char c : s) mix(static_cast<unsigned char>(c)); mix(0xFF); };
        mix(data.Buses.size());
        for (const AudioMixerBus& bus : data.Buses)
        {
            mix(bus.Id);
            mixText(bus.Name);
            mix(bus.Parent);
            mix(bus.Duck.Source);
            for (const AudioMixerEffect& effect : bus.Effects)
            {
                mix(effect.Id);
                mix(static_cast<uint64_t>(effect.Type));
                mix(effect.Sidechain);
                mix(static_cast<uint64_t>(effect.Impulse));
            }
            for (const AudioMixerSend& send : bus.Sends)
                mix(send.Target);
        }
        for (const AudioMixerSnapshot& snapshot : data.Snapshots)
            mixText(snapshot.Name);
        mix(static_cast<uint64_t>(AudioMixer::GetEditedSnapshot() + 2));
        mix(m_SelectedBus);
        mix(static_cast<uint64_t>(m_SlotKind));
        mix(m_SlotId);
        for (const auto& [effect, collapsed] : m_CollapsedEffects)
            mix(effect ^ (collapsed ? 0x5555ull : 0xAAAAull));
        return h;
    }

    void MixerPanel::Update()
    {
        if (!m_Body)
            return;
        AudioMixerData& data = AudioMixer::GetData();
        if (AudioMixer::GetPath() != m_LoadedPath)
        {
            // Another project's mixer: its own history.
            m_LoadedPath = AudioMixer::GetPath();
            m_UndoStack.clear();
            m_RedoStack.clear();
            m_HaveCommitted = false;
            m_SelectedBus = NoxAudio::kAudioBusMaster;
            m_Rebuild = true;
        }
        if (!data.FindBus(m_SelectedBus))
        {
            m_SelectedBus = NoxAudio::kAudioBusMaster;
            m_SlotKind = SlotKind::None;
        }
        const uint64_t signature = StructureSignature();
        if (m_Rebuild || signature != m_Signature)
        {
            m_Signature = signature;
            m_Rebuild = false;
            Rebuild();
        }
        // One history step per finished change: taken once no mouse button is held (a fader drag is one step).
        if (!m_HaveCommitted)
        {
            m_Committed = data;
            m_HaveCommitted = true;
            m_PendingChange = false;
        }
        else if (m_PendingChange && !NoxUI::UIContext::IsMouseButtonHeld())
            CommitHistory();
    }

    void MixerPanel::CommitHistory()
    {
        m_UndoStack.push_back(std::move(m_Committed));
        if (m_UndoStack.size() > 100)
            m_UndoStack.erase(m_UndoStack.begin());
        m_RedoStack.clear();
        m_Committed = AudioMixer::GetData();
        m_PendingChange = false;
    }

    void MixerPanel::Undo()
    {
        if (m_PendingChange)
            CommitHistory();
        if (m_UndoStack.empty())
            return;
        AudioMixerData& data = AudioMixer::GetData();
        m_RedoStack.push_back(data);
        data = std::move(m_UndoStack.back());
        m_UndoStack.pop_back();
        m_Committed = data;
        AudioMixer::SetEditedSnapshot(AudioMixer::GetEditedSnapshot()); // (an index past the snapshots there are now: Default)
        AudioMixer::NotifyStructureChanged();
        AudioMixer::MarkDirty();
        m_Rebuild = true;
    }

    void MixerPanel::Redo()
    {
        if (m_RedoStack.empty() || m_PendingChange)
            return;
        AudioMixerData& data = AudioMixer::GetData();
        m_UndoStack.push_back(data);
        data = std::move(m_RedoStack.back());
        m_RedoStack.pop_back();
        m_Committed = data;
        AudioMixer::SetEditedSnapshot(AudioMixer::GetEditedSnapshot());
        AudioMixer::NotifyStructureChanged();
        AudioMixer::MarkDirty();
        m_Rebuild = true;
    }

    void MixerPanel::Rebuild()
    {
        m_Snapshots->ClearChildren();
        m_Strips->ClearChildren();
        m_Details->ClearChildren();
        BuildSnapshots(*m_Snapshots);
        BuildStrips(*m_Strips);
        BuildDetails(*m_Details);
    }

    Ref<NoxUI::UIElement> MixerPanel::ValueRow(const std::string& label, const AudioMixerValueKey& key, float min, float max, const char* format,
                                              float resetValue, const std::string& tooltip)
    {
        Ref<ContextBox> row(new ContextBox(NoxUI::UIOrientation::Horizontal));
        row->WidthMode = NoxUI::UISizeMode::Fill;
        auto name = PanelChrome::Text(label, "MixerValueLabel"); // (its width: the theme's .MixerValueColumn)
        name->StyleClasses = { "MixerValueColumn" };
        name->Tooltip = tooltip.empty() ? label : label + "\n" + tooltip;
        row->AddChild(name);
        Ref<NoxUI::UIDragScalar> field = CreateSliderField(AudioMixer::GetValue(key), min, max, [this, key](float v)
        {
            AudioMixer::SetValue(key, v);
            m_PendingChange = true;
        });
        field->Format = format;
        field->WidthMode = NoxUI::UISizeMode::Fill;
        row->AddChild(field);
        auto dot = Muted("in snapshot", 12.0f);
        dot->UseColorOverride = true;
        dot->ColorOverride = kOverride.Get();
        dot->Tooltip = "The snapshot being edited sets this value (right-click: Remove from Snapshot)";
        row->AddChild(dot);
        row->OnContext = [this, key, resetValue](const NoxUI::UIVec2& at)
        {
            if (!m_Context)
                return;
            char reset[48];
            std::snprintf(reset, sizeof(reset), "Reset (%g)", resetValue);
            NoxUI::UIMenuPopup::ShowContextMenu(*m_Context, at, {
                { reset, "", [this, key, resetValue]() { AudioMixer::SetValue(key, resetValue); m_PendingChange = true; } },
                { "Remove from Snapshot", "", [this, key]() { AudioMixer::ClearOverride(key); m_PendingChange = true; }, false, AudioMixer::IsOverridden(key) },
            });
        };
        NoxUI::AppendSync(*row, [field, dot, key]() // (on the row: it holds both)
        {
            if (!field->IsInteracting())
                field->Value = AudioMixer::GetValue(key);
            dot->Visible = AudioMixer::IsOverridden(key);
        });
        return row;
    }

    void MixerPanel::BuildToolbar(NoxUI::UIStackBox& into)
    {
        using namespace PanelChrome;
        auto bar = Row("ToolStrip");
        Ref<NoxUI::UIButton> save = ToolButton("Save", "lucide:save", "Save: writes the mixer to its file (File > Save Scene saves it too)", true, []() { AudioMixer::Save(); });
        Ref<NoxUI::UIButton> undo = ToolButton("Undo", "lucide:undo-2", "Undo: Ctrl+Z (while the Mixer has the keyboard)", true, [this]() { Undo(); });
        Ref<NoxUI::UIButton> redo = ToolButton("Redo", "lucide:redo-2", "Redo: Ctrl+Y / Ctrl+Shift+Z", true, [this]() { Redo(); });
        bar->AddChild(ToolGroup({ save, undo, redo }));
        Ref<NoxUI::UIButton> addBus = ToolButton("Add Bus", "lucide:plus",
            "Add Bus: a new bus into Master (up to " + std::to_string(AudioEngine::MaxBuses) + "). Its Output To (in the pane) puts it under another bus.", false, [this]()
        {
            AudioMixerData& data = AudioMixer::GetData();
            if (data.Buses.size() >= AudioEngine::MaxBuses)
                return;
            AudioMixerBus bus;
            bus.Id = UUID();
            int number = static_cast<int>(data.Buses.size());
            do
                bus.Name = "Bus " + std::to_string(number++);
            while (AudioMixer::FindBus(bus.Name));
            bus.Parent = NoxAudio::kAudioBusMaster;
            data.Buses.push_back(bus);
            m_SelectedBus = bus.Id;
            m_SlotKind = SlotKind::None;
            Changed(true);
        });
        bar->AddChild(ToolGroup({ addBus }));
        Ref<NoxUI::UIButton> headphones = ToggleButton("Headphones (HRTF)", "lucide:headphones",
            "Headphones (HRTF): 3D sounds set to Default Spatialization are binaural (Steam Audio's HRTF -- for headphones); off: panned left / right "
            "(for speakers). A game's options menu changes it: Audio.SetHeadphones.", false,
            []() { return AudioMixer::GetData().Headphones; }, [this](bool v) { AudioMixer::GetData().Headphones = v; Changed(false); });
        auto voicesLabel = MutedLabel("Real Voices");
        auto voices = NoxUI::MakeUI<NoxUI::UIDragScalar>(static_cast<float>(AudioMixer::GetData().RealVoices), 0.25f, [this](float v)
        {
            AudioMixer::GetData().RealVoices = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(v)), 1, static_cast<int>(AudioEngine::MaxVoices)));
            Changed(false);
        });
        voices->Min = 1.0f;
        voices->Max = static_cast<float>(AudioEngine::MaxVoices);
        voices->Step = 1.0f;
        voices->Format = "{:.0f}";
        voices->StyleClasses = { "MixerVoices" };
        voices->WidthMode = NoxUI::UISizeMode::Auto;
        voices->VAlign = NoxUI::UIAlignment::Center;
        Ref<NoxUI::UIButton> acoustics = ToolButton("Acoustics", "lucide:radio",
            "Acoustics: Steam Audio's real-time reflections (rays bounced off the level give the nearest sounds their echoes and reverb) and the baked acoustics", false, {});
        NoxUI::UIButton* acousticsRaw = acoustics.get();
        acoustics->OnClick = [this, acousticsRaw]() { ShowAcoustics(acousticsRaw->GetBounds()); };
        bar->AddChild(ToolGroup({ headphones, voicesLabel, voices, acoustics }));
        bar->AddChild(Filler());
        auto file = MutedLabel("");
        auto dirty = MutedLabel("*");
        dirty->UseColorOverride = true;
        dirty->ColorOverride = NoxUI::ThemeColor("Warning", { 1.0f, 0.8f, 0.4f, 1.0f });
        dirty->Tooltip = "Unsaved changes";
        bar->AddChild(file);
        bar->AddChild(dirty);
        into.AddChild(bar);
        NoxUI::AppendSync(*bar, [this, save, undo, redo, voices, file, dirty]() // (on the bar: it holds them)
        {
            save->SetEnabled(AudioMixer::IsDirty() && !AudioMixer::GetPath().empty());
            const char* saveVariant = AudioMixer::IsDirty() ? "on" : "";
            if (save->StyleVariant != saveVariant)
                save->StyleVariant = saveVariant;
            undo->SetEnabled(!m_UndoStack.empty() || m_PendingChange);
            redo->SetEnabled(!m_RedoStack.empty() && !m_PendingChange);
            if (!voices->IsInteracting())
                voices->Value = static_cast<float>(AudioMixer::GetData().RealVoices);
            const AudioStats stats = AudioEngine::GetStats();
            voices->Tooltip = "Real Voices: how many sounds are mixed at most (of " + std::to_string(AudioEngine::MaxVoices) + " voices). Beyond it the quietest x "
                              "lowest-priority ones are virtual: silent, their playhead going on. Now: " + std::to_string(stats.Voices) + " playing, " +
                              std::to_string(stats.RealVoices) + " real, " + std::to_string(stats.VirtualVoices) + " virtual.";
            const std::string text = AudioMixer::GetPath().empty() ? std::string("(no project: the default buses)") : AudioMixer::GetPath().filename().string();
            if (file->Text != text)
                file->Text = text;
            dirty->Visible = AudioMixer::IsDirty();
            // The acoustic scene in the file name's tooltip (it was on the bar).
            std::string tip = AudioMixer::GetPath().empty() ? std::string() : AudioMixer::GetPath().generic_string();
            const SpatialAudio::SceneStats acoustic = SpatialAudio::GetSceneStats();
            if (acoustic.Instances > 0 || acoustic.Building > 0)
            {
                char scene[128];
                std::snprintf(scene, sizeof(scene), "\nAcoustic scene: %u meshes, %.1fk triangles", acoustic.Instances, static_cast<double>(acoustic.Triangles) / 1000.0);
                tip += scene;
                if (acoustic.Building > 0)
                    tip += " (" + std::to_string(acoustic.Building) + " building)";
            }
            if (file->Tooltip != tip)
                file->Tooltip = std::move(tip);
        });
    }

    void MixerPanel::ShowAcoustics(const NoxUI::UIRect& anchor)
    {
        if (!m_Context)
            return;
        // A card like the viewport bars' popovers (theme class Popover: Surface1 fill, edge, shadow): it had no background of its own,
        // so the strips showed through it, and a width that was never applied (FixedSize without WidthMode Fixed) cut its fields.
        auto box = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 4.0f);
        box->StyleClass = "Popover";
        box->DrawBackground = true;
        box->PaddingFromStyle = true;
        box->WidthMode = NoxUI::UISizeMode::Fixed;
        box->FixedSize = { 460.0f, 0.0f };
        box->HeightMode = NoxUI::UISizeMode::Auto;
        // (its rows follow the settings while the popup is up: their syncs are part of the overlay, and stop with it)
        NoxUI::UIPropertyRows rows(box, m_Context);
        AudioReflectionSettings* r = &AudioMixer::GetData().Reflections;
        const auto changed = [this]() { Changed(false); };
        rows.Check("Reflections", [r]() { return r->Enabled; }, [r, changed](bool v) { r->Enabled = v; changed(); },
                   "Real-time reflections from the level's geometry (its static meshes and their acoustic materials).");
        rows.Int("Voices", [r]() { return r->MaxSources; }, [r, changed](int v) { r->MaxSources = v; changed(); }, 0, SpatialAudio::MaxReflectionSources,
                 "How many sounds get reflections at once: the nearest ones (each costs mixer time).");
        rows.Int("Rays", [r]() { return r->Rays; }, [r, changed](int v) { r->Rays = v; changed(); }, 256, 16384,
                 "Rays traced from the listener each run: more is smoother and costs more on the reflection thread.");
        rows.Int("Bounces", [r]() { return r->Bounces; }, [r, changed](int v) { r->Bounces = v; changed(); }, 1, 16);
        rows.Slider("Duration (s)", [r]() { return r->Duration; }, [r, changed](float v) { r->Duration = v; changed(); }, 0.1f, SpatialAudio::MaxReflectionDuration, "{:.2f}",
                    "How long each sound's response (echoes and reverb tail) is simulated and convolved.");
        std::vector<std::string> busNames;
        std::vector<uint64_t> busIds;
        for (const AudioMixerBus& bus : AudioMixer::GetData().Buses)
        {
            busNames.push_back(bus.Name);
            busIds.push_back(bus.Id);
        }
        rows.Choice("Output Bus", busNames,
            [r, busIds]() { const auto found = std::find(busIds.begin(), busIds.end(), r->Bus); return found == busIds.end() ? 0 : static_cast<int>(found - busIds.begin()); },
            [r, busIds, changed](int i) { r->Bus = busIds[static_cast<size_t>(i)]; changed(); }, "The bus the reflections are heard through (Master by default).");
        rows.Slider("Level (dB)", [r]() { return r->LevelDb; }, [r, changed](float v) { r->LevelDb = v; changed(); }, kFaderMinDb, 12.0f, "{:.1f}");
        rows.Header("Baked acoustics");
        rows.Choice("Listener Reverb", { "Off", "Real time", "Baked" }, [r]() { return static_cast<int>(r->ListenerReverb); },
            [r, changed](int v) { r->ListenerReverb = static_cast<NoxAudio::AudioListenerReverb>(v); changed(); },
            "The reverb an Acoustic Reverb effect applies: Baked looks it up in the Acoustic Probe Volume the listener is in; Real time traces it "
            "from the listener; Off: none.");
        rows.Int("Pathing Voices", [r]() { return r->PathingSources; }, [r, changed](int v) { r->PathingSources = v; changed(); }, 0, SpatialAudio::MaxPathingSources,
                 "How many sounds with Pathing find their way around corners at once (the nearest).");
        rows.Text([]()
        {
            const AudioEngine::ReflectionStats stats = AudioEngine::GetReflectionStats();
            const auto toDb = [](float gain) { return gain > 1e-5f ? 20.0f * std::log10(gain) : -100.0f; };
            const SpatialAudio::ProbeStats probes = SpatialAudio::GetProbeStats();
            char text[400];
            std::snprintf(text, sizeof(text),
                          "Reflections out: RMS %.1f dB, peak %.1f dB\n%d voice(s) with reflections | last run %.1f ms on the reflection thread\n"
                          "Probe volumes: %u baked in, %u active (%u probes) | listener %s | reverb at listener: %s | %d voice(s) with paths",
                          toDb(stats.Rms), toDb(stats.Peak), stats.Voices, stats.Milliseconds, probes.Batches, probes.Active, probes.Probes,
                          probes.ListenerInside ? "inside one" : "outside them", stats.ListenerReverb ? "yes" : "no", stats.PathingVoices);
            return std::string(text);
        });
        NoxUI::UIPopup::Show(*m_Context, anchor, box);
    }

    void MixerPanel::BuildSnapshots(NoxUI::UIStackBox& into)
    {
        AudioMixerData& data = AudioMixer::GetData();
        auto row = PanelChrome::Row("PanelToolbar", 4.0f, false);
        row->AddChild(PanelChrome::MutedLabel("Snapshot:"));
        const int32_t edited = AudioMixer::GetEditedSnapshot();
        Ref<NoxUI::UIButton> defaultButton(new NoxUI::UIButton("Default", []() { AudioMixer::SetEditedSnapshot(-1); }));
        defaultButton->StyleClass = "Button";
        defaultButton->StyleVariant = edited < 0 ? "on" : "segment";
        defaultButton->Tooltip = "The mix itself: every value as set here. Snapshots change some of these values.";
        row->AddChild(defaultButton);
        for (int32_t i = 0; i < static_cast<int32_t>(data.Snapshots.size()); ++i)
        {
            Ref<ContextBox> holder(new ContextBox(NoxUI::UIOrientation::Horizontal));
            Ref<NoxUI::UIButton> button(new NoxUI::UIButton(data.Snapshots[static_cast<size_t>(i)].Name, [i]() { AudioMixer::SetEditedSnapshot(i); }));
            button->StyleClass = "Button";
            button->StyleVariant = edited == i ? "on" : "segment";
            button->Tooltip = "Pick to hear it and to change it: what you change is stored in this snapshot. Right-click: Rename, Duplicate, Delete.";
            holder->AddChild(button);
            holder->OnContext = [this, i](const NoxUI::UIVec2& at)
            {
                if (!m_Context)
                    return;
                NoxUI::UIMenuPopup::ShowContextMenu(*m_Context, at, {
                    { "Rename", "", [this, i]()
                    {
                        AudioMixerData& d = AudioMixer::GetData();
                        if (i >= static_cast<int32_t>(d.Snapshots.size()) || !m_Context)
                            return;
                        auto content = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 6.0f);
                        content->WidthMode = NoxUI::UISizeMode::Fill;
                        auto field = NoxUI::MakeUI<NoxUI::UITextInput>();
                        field->Text = d.Snapshots[static_cast<size_t>(i)].Name;
                        field->WidthMode = NoxUI::UISizeMode::Fill;
                        content->AddChild(field);
                        NoxUI::UITextInput* raw = field.get();
                        const auto apply = [this, i, raw]()
                        {
                            AudioMixerData& now = AudioMixer::GetData();
                            if (i < static_cast<int32_t>(now.Snapshots.size()) && !raw->Text.empty())
                            {
                                now.Snapshots[static_cast<size_t>(i)].Name = raw->Text;
                                Changed(false);
                            }
                        };
                        field->OnSubmit = [this, apply](const std::string&) { apply(); if (m_Context) m_Context->ClearOverlay(); };
                        NoxUI::UIModal::ShowCustom(*m_Context, "Rename Snapshot", content, { { "Rename", apply, true }, { "Cancel", {} } }, 380.0f);
                        m_Context->SetFocus(raw);
                    } },
                    { "Duplicate", "", [this, i]()
                    {
                        AudioMixerData& d = AudioMixer::GetData();
                        if (i >= static_cast<int32_t>(d.Snapshots.size()))
                            return;
                        AudioMixerSnapshot copy = d.Snapshots[static_cast<size_t>(i)];
                        copy.Name += " Copy";
                        d.Snapshots.push_back(copy);
                        AudioMixer::SetEditedSnapshot(static_cast<int32_t>(d.Snapshots.size()) - 1);
                        Changed(false);
                    } },
                    { "Delete", "", [this, i]()
                    {
                        AudioMixerData& d = AudioMixer::GetData();
                        if (i >= static_cast<int32_t>(d.Snapshots.size()))
                            return;
                        d.Snapshots.erase(d.Snapshots.begin() + i);
                        AudioMixer::SetEditedSnapshot(-1);
                        Changed(false);
                    } },
                });
            };
            row->AddChild(holder);
        }
        Ref<NoxUI::UIButton> add = PanelChrome::Button("Button", "New Snapshot", "lucide:plus", "", true, [this]()
        {
            AudioMixerData& d = AudioMixer::GetData();
            AudioMixerSnapshot snapshot;
            int number = static_cast<int>(d.Snapshots.size()) + 1;
            const auto taken = [&](const std::string& name) { return std::any_of(d.Snapshots.begin(), d.Snapshots.end(), [&](const AudioMixerSnapshot& s) { return s.Name == name; }); };
            do
                snapshot.Name = "Snapshot " + std::to_string(number++);
            while (taken(snapshot.Name));
            d.Snapshots.push_back(snapshot);
            AudioMixer::SetEditedSnapshot(static_cast<int32_t>(d.Snapshots.size()) - 1);
            Changed(false);
        });
        add->StyleVariant = "segment";
        add->Tooltip = "New Snapshot: it starts as the Default mix"" (it starts as the Default mix; change faders, sends and effect values to store them in it).";
        row->AddChild(add);
        into.AddChild(row);

        auto status = Muted("");
        status->UseColorOverride = true;
        status->ColorOverride = NoxUI::ThemeColor("Warning", { 1.0f, 0.8f, 0.4f, 1.0f });
        status->Margin = NoxUI::UIThickness{ 10.0f, 0.0f, 10.0f, 6.0f };
        status->WordWrap = true;
        status->WidthMode = NoxUI::UISizeMode::Fill;
        into.AddChild(status);
        NoxUI::AppendSync(*Raw(status), [status = Raw(status)]()
        {
            const AudioMixerData& d = AudioMixer::GetData();
            const int32_t snapshot = AudioMixer::GetEditedSnapshot();
            const bool editingSnapshot = snapshot >= 0 && static_cast<size_t>(snapshot) < d.Snapshots.size();
            const std::string playing = AudioMixer::GetSnapshot();
            std::string text;
            if (editingSnapshot)
                text = "Editing '" + d.Snapshots[static_cast<size_t>(snapshot)].Name + "': fader, send and effect values you change are stored in it "
                       "(marked 'in snapshot'; right-click one: Remove from Snapshot).  ";
            if (playing != (editingSnapshot ? d.Snapshots[static_cast<size_t>(snapshot)].Name : std::string("Default")))
                text += "Heard now (set by the game): " + playing;
            status->Visible = !text.empty();
            if (status->Text != text)
                status->Text = text;
        });
    }

    void MixerPanel::BuildStrips(NoxUI::UIStackBox& into)
    {
        using namespace PanelChrome;
        AudioMixerData& data = AudioMixer::GetData();
        Ref<StripRow> strips(new StripRow());
        strips->HeightMode = NoxUI::UISizeMode::Fill;
        if (const NoxUI::UITheme* theme = m_Context ? m_Context->GetTheme().get() : nullptr)
        {
            const NoxUI::UIStyleBox style = theme->Resolve("MixerStrip", "", NoxUI::UIState::Normal);
            strips->StripWidth = style.Metric("strip_width", strips->StripWidth);
            strips->Spacing = style.Metric("strip_gap", strips->Spacing);
        }
        size_t maxSlots = 1; // (the "+")
        for (const AudioMixerBus& bus : data.Buses)
            maxSlots = std::max(maxSlots, bus.Effects.size() + bus.Sends.size() + (bus.Duck.Source != 0 ? 1u : 0u) + 1u);
        for (const AudioMixerBus& bus : data.Buses)
        {
            const uint64_t id = bus.Id;
            const bool selected = id == m_SelectedBus;
            Ref<StripCard> strip(new StripCard());
            strip->StyleVariant = selected && m_SlotKind == SlotKind::None ? "on" : selected ? "picked" : "";
            strip->OnPick = [this, id]() { m_SelectedBus = id; m_SlotKind = SlotKind::None; m_SlotId = 0; };
            strip->Tooltip = "Click: the bus's settings in the pane at the right";

            // Name and where it plays into.
            {
                auto head = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 2.0f);
                head->WidthMode = NoxUI::UISizeMode::Fill;
                head->HitTestMode = NoxUI::UIHitTestMode::None;
                head->AddChild(Text(bus.Name, "MixerStripName"));
                head->AddChild(Text("\xE2\x86\x92 " + (id == NoxAudio::kAudioBusMaster ? std::string("Speakers") : BusName(data, bus.Parent, "Master")), "MixerStripRoute"));
                strip->AddChild(head);
            }

            const AudioMixerValueKey volume{ id, AudioMixerValueKind::Volume, 0, 0 };
            auto meterRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 6.0f);
            meterRow->StyleClass = "MixerMeterRow";
            meterRow->PaddingFromStyle = true;
            meterRow->WidthMode = NoxUI::UISizeMode::Fill;
            meterRow->HeightMode = NoxUI::UISizeMode::Fill;
            meterRow->AddChild(Filler());
            // The bus's level: RMS filled, the peak a line, a tick every 12 dB (UI::UILevelMeter); the gain reduction hatched over it.
            auto meterStage = NoxUI::MakeUI<NoxUI::UIOverlayBox>();
            meterStage->WidthMode = NoxUI::UISizeMode::Auto;
            meterStage->HeightMode = NoxUI::UISizeMode::Fill;
            Ref<NoxUI::UILevelMeter> meter(new NoxUI::UILevelMeter(NoxUI::UIOrientation::Vertical));
            meter->MinDb = kMinDb;
            meter->MaxDb = kMaxDb;
            meter->Source = [id]()
            {
                const AudioBusMeter m = AudioMixer::GetMeter(id);
                return NoxUI::UILevelMeter::Values{ m.RmsLeft, m.RmsRight, m.PeakLeft, m.PeakRight };
            };
            meter->HeightMode = NoxUI::UISizeMode::Fill;
            meterStage->AddChild(meter);
            Ref<GainReductionBand> band(new GainReductionBand());
            band->Bus = id;
            meterStage->AddChild(band);
            meterRow->AddChild(meterStage);
            Ref<MixerFader> fader(new MixerFader());
            fader->HeightMode = NoxUI::UISizeMode::Fill;
            fader->Get = [volume]() { return AudioMixer::GetValue(volume); };
            fader->Set = [this, volume](float db) { AudioMixer::SetValue(volume, db); m_PendingChange = true; };
            fader->Overridden = [volume]() { return AudioMixer::IsOverridden(volume); };
            fader->OnContext = [this, volume](const NoxUI::UIVec2& at)
            {
                if (m_Context)
                    NoxUI::UIMenuPopup::ShowContextMenu(*m_Context, at, {
                        { "0 dB", "", [this, volume]() { AudioMixer::SetValue(volume, 0.0f); m_PendingChange = true; } },
                        { "Remove from Snapshot", "", [this, volume]() { AudioMixer::ClearOverride(volume); m_PendingChange = true; }, false, AudioMixer::IsOverridden(volume) },
                    });
            };
            meterRow->AddChild(fader);
            meterRow->AddChild(Filler());
            strip->AddChild(meterRow);

            auto db = NoxUI::MakeUI<NoxUI::UIDragScalar>(AudioMixer::GetValue(volume), 0.1f, [this, volume](float v) { AudioMixer::SetValue(volume, v); m_PendingChange = true; });
            db->Min = kFaderMinDb;
            db->Max = kFaderMaxDb;
            db->Format = "{:.1f} dB";
            db->WidthMode = NoxUI::UISizeMode::Fill;
            db->Tooltip = "Volume (dB): drag or click to type; right-click the fader: 0 dB, Remove from Snapshot";
            db->InlineStyle.FillToken = "MixerSlot"; // (the slots' inset colour on every strip; it showed only on the picked strip's lighter card)
            strip->AddChild(db);

            // Mute (red while muting), Solo, Bypass every effect.
            auto toggles = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 2.0f);
            toggles->StyleClass = "MixerToggles";
            toggles->PaddingFromStyle = true;
            toggles->WidthMode = NoxUI::UISizeMode::Fill;
            const auto toggle = [this, id, &toggles](const char* label, const char* icon, bool AudioMixerBus::*field, const char* tooltip, const char* onVariant)
            {
                Ref<NoxUI::UIButton> button = ToolButton(label, icon, tooltip, true, [this, id, field]()
                {
                    if (AudioMixerBus* b = AudioMixer::GetData().FindBus(id))
                    {
                        b->*field = !(b->*field);
                        Changed(false);
                    }
                });
                button->WidthMode = NoxUI::UISizeMode::Fill;
                NoxUI::UIButton* raw = button.get();
                NoxUI::AppendSync(*button, [raw, id, field, onVariant]()
                {
                    const AudioMixerBus* b = AudioMixer::GetData().FindBus(id);
                    const char* variant = b && b->*field ? onVariant : "";
                    if (raw->StyleVariant != variant)
                        raw->StyleVariant = variant;
                });
                toggles->AddChild(button);
            };
            toggle("Mute", "lucide:volume-x", &AudioMixerBus::Mute, "Mute", "danger");
            toggle("Solo", "lucide:ear", &AudioMixerBus::Solo, "Solo: only the soloed buses (with what feeds them, where they go and the buses they send to) are heard", "on");
            toggle("Bypass", "lucide:zap-off", &AudioMixerBus::Bypass, "Bypass every effect of this bus", "on");
            strip->AddChild(toggles);

            // ---- The slots, in signal order: effects (top to bottom: processing order), sends, the ducking; "+" adds ----
            auto heading = Text("EFFECTS \xC2\xB7 SENDS", "MixerSlotHeading");
            heading->HitTestMode = NoxUI::UIHitTestMode::None;
            strip->AddChild(heading);
            auto slots = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 4.0f);
            slots->StyleClass = "MixerSlots";
            slots->WidthMode = NoxUI::UISizeMode::Fill;
            // As tall as the longest strip's list, so the meters, faders and dB fields line up across the strips.
            slots->HeightMode = NoxUI::UISizeMode::Fixed;
            slots->FixedSize = { 0.0f, static_cast<float>(maxSlots) * kSlotHeight + static_cast<float>(maxSlots - 1) * 4.0f };
            for (size_t index = 0; index < bus.Effects.size(); ++index)
            {
                const AudioMixerEffect& effect = bus.Effects[index];
                const uint64_t effectId = effect.Id;
                const NoxAudio::AudioEffectInfo& info = NoxAudio::GetAudioEffectInfo(effect.Type);
                const auto findEffect = [id, effectId]() -> AudioMixerEffect*
                {
                    AudioMixerBus* b = AudioMixer::GetData().FindBus(id);
                    if (!b)
                        return nullptr;
                    for (AudioMixerEffect& e : b->Effects)
                        if (e.Id == effectId)
                            return &e;
                    return nullptr;
                };
                Ref<MixerSlot> slot(new MixerSlot());
                slot->Icon = []() { return std::string("lucide:power"); };
                slot->IconColor = [findEffect]() { const AudioMixerEffect* e = findEffect(); return glm::vec4(e && e->Bypass ? kSlotBypassed.Get() : kSlotOn.Get()); };
                slot->OnIcon = [this, findEffect]() { if (AudioMixerEffect* e = findEffect()) { e->Bypass = !e->Bypass; Changed(false); } };
                const std::string name = info.Name;
                slot->Name = [name]() { return name; };
                slot->Dimmed = [findEffect]() { const AudioMixerEffect* e = findEffect(); return e && e->Bypass; };
                std::string tooltip = std::to_string(index + 1) + ". " + info.Name + ": " + info.Description + "\nThe switch at its left: Bypass. Click: its settings in the pane.";
                if (const int key = KeyParameter(info); key >= 0)
                {
                    const NoxAudio::AudioEffectParameterInfo& parameter = info.Parameters[static_cast<size_t>(key)];
                    const AudioMixerValueKey valueKey{ id, AudioMixerValueKind::Effect, effectId, static_cast<uint32_t>(key) };
                    slot->GetValue = [valueKey]() { return AudioMixer::GetValue(valueKey); };
                    slot->SetValue = [this, valueKey](float v) { AudioMixer::SetValue(valueKey, v); m_PendingChange = true; };
                    slot->Min = parameter.Min;
                    slot->Max = parameter.Max;
                    slot->Logarithmic = parameter.Logarithmic;
                    tooltip += "\nThe number: " + parameter.Name + (parameter.Unit.empty() ? std::string() : " (" + parameter.Unit + ")") + " -- drag it sideways (Shift: finer).";
                }
                slot->Tooltip = tooltip;
                slot->Picked = [this, effectId]() { return m_SlotKind == SlotKind::Effect && m_SlotId == effectId; };
                slot->OnPick = [this, id, effectId]() { m_SelectedBus = id; m_SlotKind = SlotKind::Effect; m_SlotId = effectId; };
                const size_t count = bus.Effects.size();
                slot->OnContext = [this, id, effectId, index, count, findEffect](const NoxUI::UIVec2& at)
                {
                    const AudioMixerEffect* e = findEffect();
                    if (!m_Context || !e)
                        return;
                    NoxUI::UIMenuPopup::ShowContextMenu(*m_Context, at, {
                        { e->Bypass ? "Turn On" : "Bypass", "", [this, findEffect]() { if (AudioMixerEffect* x = findEffect()) { x->Bypass = !x->Bypass; Changed(false); } } },
                        { "Move Up", "", [this, id, effectId]() { MoveEffect(id, effectId, -1); }, false, index > 0 },
                        { "Move Down", "", [this, id, effectId]() { MoveEffect(id, effectId, 1); }, false, index + 1 < count },
                        { "", "", {}, true },
                        { "Remove Effect", "", [this, id, effectId]() { RemoveEffect(id, effectId); } },
                    });
                };
                slots->AddChild(slot);
            }
            for (const AudioMixerSend& send : bus.Sends)
            {
                const uint64_t target = send.Target;
                const AudioMixerValueKey key{ id, AudioMixerValueKind::Send, target, 0 };
                Ref<MixerSlot> slot(new MixerSlot());
                slot->Icon = []() { return std::string("lucide:corner-down-right"); };
                slot->IconColor = []() { return glm::vec4(kSendFill.Get()); };
                const std::string name = BusName(data, target, "(missing)");
                slot->Name = [name]() { return name; };
                slot->Tag = send.PreFader ? "pre" : "";
                slot->GetValue = [key]() { return AudioMixer::GetValue(key); };
                slot->SetValue = [this, key](float v) { AudioMixer::SetValue(key, v); m_PendingChange = true; };
                slot->Min = kFaderMinDb;
                slot->Max = kFaderMaxDb;
                slot->Fill = [key]() { return (AudioMixer::GetValue(key) - kFaderMinDb) / (kFaderMaxDb - kFaderMinDb); };
                slot->Tooltip = "Send to " + name + ": a copy of this bus's sound into it" + std::string(send.PreFader ? " (pre: before the fader)" : "") +
                                ".\nThe number: its level (dB) -- drag it sideways. Click: its settings in the pane.";
                slot->Picked = [this, target]() { return m_SlotKind == SlotKind::Send && m_SlotId == target; };
                slot->OnPick = [this, id, target]() { m_SelectedBus = id; m_SlotKind = SlotKind::Send; m_SlotId = target; };
                const bool preFader = send.PreFader;
                slot->OnContext = [this, id, target, preFader](const NoxUI::UIVec2& at)
                {
                    if (!m_Context)
                        return;
                    NoxUI::UIMenuPopup::ShowContextMenu(*m_Context, at, {
                        { "Pre-Fader", "", [this, id, target]()
                          {
                              if (AudioMixerBus* b = AudioMixer::GetData().FindBus(id))
                                  for (AudioMixerSend& s : b->Sends)
                                      if (s.Target == target) { s.PreFader = !s.PreFader; Changed(true); }
                          }, false, true, preFader, false, "Taken before this bus's fader: it still sends when the bus is turned down." },
                        { "", "", {}, true },
                        { "Remove Send", "", [this, id, target]() { RemoveSend(id, target); } },
                    });
                };
                slots->AddChild(slot);
            }
            if (bus.Duck.Source != 0)
            {
                Ref<MixerSlot> slot(new MixerSlot());
                slot->Icon = []() { return std::string("lucide:arrow-down-right"); };
                slot->IconColor = []() { return glm::vec4(kDuck.Get()); };
                const std::string name = "Duck: " + BusName(data, bus.Duck.Source);
                slot->Name = [name]() { return name; };
                slot->GetValue = [id]() { const AudioMixerBus* b = AudioMixer::GetData().FindBus(id); return b ? b->Duck.DepthDb : 0.0f; };
                slot->SetValue = [this, id](float v) { if (AudioMixerBus* b = AudioMixer::GetData().FindBus(id)) { b->Duck.DepthDb = v; Changed(true); } };
                slot->Min = -40.0f;
                slot->Max = 0.0f;
                slot->Tooltip = "Ducking: turned down while " + BusName(data, bus.Duck.Source) + " plays.\nThe number: Depth (dB) -- drag it sideways. Click: its settings in the pane.";
                slot->Picked = [this, id]() { return m_SlotKind == SlotKind::Duck && m_SelectedBus == id; };
                slot->OnPick = [this, id]() { m_SelectedBus = id; m_SlotKind = SlotKind::Duck; m_SlotId = 0; };
                slot->OnContext = [this, id](const NoxUI::UIVec2& at)
                {
                    if (m_Context)
                        NoxUI::UIMenuPopup::ShowContextMenu(*m_Context, at, { { "Stop Ducking", "", [this, id]() { StopDucking(id); } } });
                };
                slots->AddChild(slot);
            }
            {
                Ref<MixerSlot> add(new MixerSlot());
                add->PlusLabel = "Add";
                add->Tooltip = "Add an effect (at the end of the chain) or a send";
                add->OnPickAt = [this, id](const NoxUI::UIRect& at) { ShowAddMenu(id, at); };
                slots->AddChild(add);
            }
            strip->AddChild(slots);
            strips->AddChild(strip);

            NoxUI::AppendSync(*strip, [volume, db]() // (on the strip: it holds the field)
            {
                if (!db->IsInteracting())
                    db->Value = AudioMixer::GetValue(volume);
            });
        }
        into.AddChild(strips);
    }

    void MixerPanel::ShowAddMenu(uint64_t busId, const NoxUI::UIRect& anchor)
    {
        if (!m_Context)
            return;
        const AudioMixerData& d = AudioMixer::GetData();
        const AudioMixerBus* b = d.FindBus(busId);
        if (!b)
            return;
        std::vector<NoxUI::UIMenuItem> effects;
        for (uint32_t t = 0; t < static_cast<uint32_t>(NoxAudio::AudioEffectType::Count); ++t)
        {
            const NoxAudio::AudioEffectInfo& info = NoxAudio::GetAudioEffectInfo(static_cast<NoxAudio::AudioEffectType>(t));
            const NoxAudio::AudioEffectType type = info.Type;
            effects.push_back({ info.Name, "", [this, busId, type]()
            {
                AudioMixerBus* target = AudioMixer::GetData().FindBus(busId);
                if (!target)
                    return;
                AudioMixerEffect effect;
                effect.Id = UUID();
                effect.Type = type;
                effect.Values = DefaultEffectValues(type);
                const uint64_t effectId = effect.Id;
                target->Effects.push_back(std::move(effect));
                m_SelectedBus = busId;
                m_SlotKind = SlotKind::Effect;
                m_SlotId = effectId;
                Changed(true);
            }, false, true, false, false, info.Description });
        }
        std::vector<NoxUI::UIMenuItem> sends = BusMenu(d, 0, false,
            [&d, b, busId](const AudioMixerBus& candidate)
            {
                const bool exists = std::any_of(b->Sends.begin(), b->Sends.end(), [&](const AudioMixerSend& s) { return s.Target == candidate.Id; });
                return candidate.Id != busId && !exists && !d.WouldLoop(busId, candidate.Id) && !d.IsUnder(candidate.Id, busId);
            },
            [this, busId](uint64_t chosen)
            {
                AudioMixerBus* target = AudioMixer::GetData().FindBus(busId);
                if (!target || chosen == 0)
                    return;
                AudioMixerSend send;
                send.Target = chosen;
                send.LevelDb = -6.0f;
                target->Sends.push_back(send);
                m_SelectedBus = busId;
                m_SlotKind = SlotKind::Send;
                m_SlotId = chosen;
                Changed(true);
            });
        // One click to an effect: the effects are the menu itself (as Unity's strip "Add..." and Godot's "Add Effect" list them), then
        // "Send To" with the buses a send may go to.
        std::vector<NoxUI::UIMenuItem> items;
        NoxUI::UIMenuItem title{ "Add Effect (end of the chain)" };
        title.IsInfo = true;
        items.push_back(std::move(title));
        for (NoxUI::UIMenuItem& effect : effects)
            items.push_back(std::move(effect));
        items.push_back({ "", "", {}, true });
        NoxUI::UIMenuItem addSend{ "Send To", "", {} };
        addSend.SubItems = std::move(sends);
        addSend.Tooltip = "A copy of this bus's sound into another bus (a shared Reverb)";
        if (addSend.SubItems.empty())
        {
            addSend.Enabled = false;
            addSend.Tooltip = "Every bus this one may send to already has a send from it";
        }
        items.push_back(std::move(addSend));
        NoxUI::UIMenuPopup::ShowPopupMenu(*m_Context, anchor, std::move(items));
    }

    Ref<NoxUI::UIElement> MixerPanel::PaneHeader(const std::string& busName, const std::string& title, std::vector<Ref<NoxUI::UIElement>> actions)
    {
        using namespace PanelChrome;
        auto header = Row("MixerPaneHeader", 6.0f, false);
        if (!busName.empty())
        {
            auto bus = Text(busName + " \xE2\x80\xBA", "MixerPaneBus");
            header->AddChild(bus);
        }
        auto name = Text(title, "MixerPaneTitle");
        header->AddChild(name);
        header->AddChild(Filler());
        if (!actions.empty())
            header->AddChild(Group("ToolGroup", std::move(actions)));
        return header;
    }

    void MixerPanel::BuildDetails(NoxUI::UIStackBox& into)
    {
        using namespace PanelChrome;
        AudioMixerData& data = AudioMixer::GetData();
        AudioMixerBus* bus = data.FindBus(m_SelectedBus);
        if (!bus)
            return;
        const uint64_t id = bus->Id;
        const std::string busName = bus->Name;

        // ---- The clicked slot: an effect ----
        if (m_SlotKind == SlotKind::Effect)
        {
            const auto it = std::find_if(bus->Effects.begin(), bus->Effects.end(), [&](const AudioMixerEffect& e) { return e.Id == m_SlotId; });
            if (it != bus->Effects.end())
            {
                const size_t index = static_cast<size_t>(it - bus->Effects.begin());
                const AudioMixerEffect& effect = *it;
                const uint64_t effectId = effect.Id;
                const NoxAudio::AudioEffectInfo& info = NoxAudio::GetAudioEffectInfo(effect.Type);
                const auto findEffect = [id, effectId]() -> AudioMixerEffect*
                {
                    AudioMixerBus* b = AudioMixer::GetData().FindBus(id);
                    if (!b)
                        return nullptr;
                    for (AudioMixerEffect& e : b->Effects)
                        if (e.Id == effectId)
                            return &e;
                    return nullptr;
                };
                Ref<NoxUI::UIButton> onOff = ToolButton("Bypass", "lucide:power", "", true, [this, findEffect]() { if (AudioMixerEffect* e = findEffect()) { e->Bypass = !e->Bypass; Changed(false); } });
                NoxUI::AppendSync(*onOff, [raw = onOff.get(), findEffect]()
                {
                    const AudioMixerEffect* e = findEffect();
                    const bool bypassed = e && e->Bypass;
                    const char* variant = bypassed ? "on" : "";
                    if (raw->StyleVariant != variant)
                        raw->StyleVariant = variant;
                    raw->Tooltip = bypassed ? "Bypassed: the sound passes it untouched (click: on again)" : "Bypass: the sound passes it untouched";
                });
                Ref<NoxUI::UIButton> up = ToolButton("Up", "lucide:arrow-up", "Up: earlier in the chain", true, [this, id, effectId]() { MoveEffect(id, effectId, -1); });
                Ref<NoxUI::UIButton> down = ToolButton("Down", "lucide:arrow-down", "Down: later in the chain", true, [this, id, effectId]() { MoveEffect(id, effectId, 1); });
                up->SetEnabled(index > 0);
                down->SetEnabled(index + 1 < bus->Effects.size());
                Ref<NoxUI::UIButton> remove = ToolButton("Remove Effect", "lucide:trash-2", "Remove Effect (Undo brings it back)", true,
                                                         [this, id, effectId]() { RemoveEffect(id, effectId); });
                into.AddChild(PaneHeader(busName, std::to_string(index + 1) + ". " + info.Name, { onOff, up, down, remove }));

                auto body = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 2.0f);
                body->StyleClass = "MixerPaneBody";
                body->PaddingFromStyle = true;
                body->WidthMode = NoxUI::UISizeMode::Fill;
                body->Tooltip = info.Description;
                into.AddChild(body);
                NoxUI::UIPropertyRows effectRows(body, m_Context);
                if (info.Sidechain)
                {
                    Ref<NoxUI::UIButton> key = PanelChrome::Button("Dropdown", BusName(data, effect.Sidechain), nullptr, "", false, {});
                    NoxUI::UIButton* keyRaw = key.get();
                    key->WidthMode = NoxUI::UISizeMode::Fill;
                    key->OnClick = [this, id, findEffect, keyRaw]()
                    {
                        const AudioMixerEffect* e = findEffect();
                        if (!m_Context || !e)
                            return;
                        const AudioMixerData& d = AudioMixer::GetData();
                        NoxUI::UIMenuPopup::ShowPopupMenu(*m_Context, keyRaw->GetBounds(), BusMenu(d, e->Sidechain, true,
                            [&d, id](const AudioMixerBus& candidate) { return candidate.Id != id && !d.WouldLoop(candidate.Id, id); },
                            [this, findEffect](uint64_t chosen) { if (AudioMixerEffect* target = findEffect()) { target->Sidechain = chosen; Changed(true); } }));
                    };
                    effectRows.Row("Sidechain", key, "Listen to another bus instead of this one (None): a compressor keyed by Voice turns this bus down while someone speaks.");
                }
                if (info.ImpulseResponse)
                {
                    InspectorCardBuilder builder{ body, {}, m_Context };
                    builder.AddAssetSlot("Impulse Response", effect.Impulse, { AssetType::AudioClip },
                        [this, findEffect](AssetHandle clip) { if (AudioMixerEffect* e = findEffect()) { e->Impulse = clip; Changed(true); } });
                }
                for (uint32_t p = 0; p < info.Parameters.size(); ++p)
                {
                    const NoxAudio::AudioEffectParameterInfo& parameter = info.Parameters[p];
                    if (!parameter.Options.empty())
                    {
                        // Choices are the mix's (snapshots blend numbers only).
                        effectRows.Choice(parameter.Name, parameter.Options,
                            [findEffect, p]() { const AudioMixerEffect* e = findEffect(); return e && p < e->Values.size() ? static_cast<int>(e->Values[p]) : 0; },
                            [this, findEffect, p](int v) { if (AudioMixerEffect* e = findEffect(); e && p < e->Values.size()) { e->Values[p] = static_cast<float>(v); Changed(false); } });
                    }
                    else if (parameter.Toggle)
                    {
                        effectRows.Check(parameter.Name,
                            [findEffect, p]() { const AudioMixerEffect* e = findEffect(); return e && p < e->Values.size() && e->Values[p] >= 0.5f; },
                            [this, findEffect, p](bool v) { if (AudioMixerEffect* e = findEffect(); e && p < e->Values.size()) { e->Values[p] = v ? 1.0f : 0.0f; Changed(false); } });
                    }
                    else
                    {
                        const std::string format = parameter.Unit.empty() ? std::string("{:.2f}") : "{:.2f} " + parameter.Unit;
                        body->AddChild(ValueRow(parameter.Name, { id, AudioMixerValueKind::Effect, effectId, p }, parameter.Min, parameter.Max, format.c_str(), parameter.Default));
                    }
                }
                if (info.ReportsGainReduction)
                    effectRows.Text([id, index]()
                    {
                        char text[48];
                        std::snprintf(text, sizeof(text), "Gain reduction now: -%.1f dB", AudioMixer::GetEffectGainReduction(id, static_cast<uint32_t>(index)));
                        return std::string(text);
                    }, NoxUI::ThemeColor("Warning", { 1.0f, 0.8f, 0.4f, 1.0f }));
                BuildBusSection(into, false);
                return;
            }
        }

        // ---- The clicked slot: a send ----
        if (m_SlotKind == SlotKind::Send)
        {
            const uint64_t target = m_SlotId;
            const auto findSend = [id, target]() -> AudioMixerSend*
            {
                AudioMixerBus* b = AudioMixer::GetData().FindBus(id);
                if (!b)
                    return nullptr;
                for (AudioMixerSend& s : b->Sends)
                    if (s.Target == target)
                        return &s;
                return nullptr;
            };
            if (findSend())
            {
                Ref<NoxUI::UIButton> remove = ToolButton("Remove Send", "lucide:trash-2", "Remove Send (Undo brings it back)", true,
                                                         [this, id, target]() { RemoveSend(id, target); });
                into.AddChild(PaneHeader(busName, "Send to " + BusName(data, target, "(missing)"), { remove }));
                auto body = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 2.0f);
                body->StyleClass = "MixerPaneBody";
                body->PaddingFromStyle = true;
                body->WidthMode = NoxUI::UISizeMode::Fill;
                into.AddChild(body);
                body->AddChild(ValueRow("Level", { id, AudioMixerValueKind::Send, target, 0 }, kFaderMinDb, kFaderMaxDb, "{:.1f} dB", 0.0f,
                                        "A copy of this bus's sound into " + BusName(data, target, "(missing)") + " at this level."));
                NoxUI::UIPropertyRows rows(body, m_Context);
                rows.Check("Pre-Fader", [findSend]() { const AudioMixerSend* s = findSend(); return s && s->PreFader; },
                           [this, findSend](bool v) { if (AudioMixerSend* s = findSend()) { s->PreFader = v; Changed(true); } },
                           "Taken before this bus's fader: it still sends when the bus is turned down.");
                BuildBusSection(into, false);
                return;
            }
        }

        // ---- The clicked slot: the ducking ----
        if (m_SlotKind == SlotKind::Duck && bus->Duck.Source != 0 && id != NoxAudio::kAudioBusMaster)
        {
            Ref<NoxUI::UIButton> remove = ToolButton("Stop Ducking", "lucide:trash-2", "Stop Ducking: Duck When back to None", true, [this, id]() { StopDucking(id); });
            into.AddChild(PaneHeader(busName, "Ducking", { remove }));
            auto body = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 2.0f);
            body->StyleClass = "MixerPaneBody";
            body->PaddingFromStyle = true;
            body->WidthMode = NoxUI::UISizeMode::Fill;
            body->Tooltip = "This bus is turned down while another bus plays (Music ducked by Voice: dialogue stays clear).";
            into.AddChild(body);
            NoxUI::UIPropertyRows rows(body, m_Context);
            rows.Row("Duck When", DuckSourceButton(id), "The bus whose sound turns this one down.");
            const auto findBus = [id]() { return AudioMixer::GetData().FindBus(id); };
            const auto duck = [&rows, this, findBus](const std::string& label, float AudioMixerDuck::*field, float min, float max, const char* format, const std::string& tooltip)
            {
                rows.Slider(label, [findBus, field]() { AudioMixerBus* b = findBus(); return b ? b->Duck.*field : 0.0f; },
                            [this, findBus, field](float v) { if (AudioMixerBus* b = findBus()) { b->Duck.*field = v; Changed(true); } }, min, max, format, tooltip);
            };
            duck("Depth (dB)", &AudioMixerDuck::DepthDb, -40.0f, 0.0f, "{:.1f}", "How far it goes down.");
            duck("Threshold (dB)", &AudioMixerDuck::ThresholdDb, -80.0f, 0.0f, "{:.1f}", "The other bus counts as playing above this level.");
            duck("Attack (s)", &AudioMixerDuck::Attack, 0.005f, 2.0f, "{:.3f}", "How fast it goes down.");
            duck("Release (s)", &AudioMixerDuck::Release, 0.02f, 5.0f, "{:.2f}", "How fast it comes back up once the other bus is quiet.");
            BuildBusSection(into, false);
            return;
        }

        // ---- No slot: the bus itself ----
        m_SlotKind = SlotKind::None;
        into.AddChild(PaneHeader("", busName, {}));
        BuildBusSection(into, true);
    }

    Ref<NoxUI::UIElement> MixerPanel::DuckSourceButton(uint64_t id)
    {
        const AudioMixerData& data = AudioMixer::GetData();
        const AudioMixerBus* bus = data.FindBus(id);
        Ref<NoxUI::UIButton> source = PanelChrome::Button("Dropdown", BusName(data, bus ? bus->Duck.Source : 0), nullptr, "", false, {});
        source->WidthMode = NoxUI::UISizeMode::Fill;
        NoxUI::UIButton* sourceRaw = source.get();
        source->OnClick = [this, id, sourceRaw]()
        {
            if (!m_Context)
                return;
            const AudioMixerData& d = AudioMixer::GetData();
            const AudioMixerBus* b = d.FindBus(id);
            NoxUI::UIMenuPopup::ShowPopupMenu(*m_Context, sourceRaw->GetBounds(), BusMenu(d, b ? b->Duck.Source : 0, true,
                [&d, id](const AudioMixerBus& candidate) { return candidate.Id != id && !d.WouldLoop(candidate.Id, id); },
                [this, id](uint64_t chosen)
                {
                    if (AudioMixerBus* target = AudioMixer::GetData().FindBus(id))
                    {
                        target->Duck.Source = chosen;
                        m_SelectedBus = id;
                        m_SlotKind = chosen != 0 ? SlotKind::Duck : SlotKind::None;
                        Changed(true);
                    }
                }));
        };
        return source;
    }

    // The bus's own rows (Name, Output To, Plays While Paused, Volume, Duck When, Delete Bus): a section, folded under a slot's
    // settings, open when the bus itself is picked; "<bus> · Output To <parent>" at its header's right.
    void MixerPanel::BuildBusSection(NoxUI::UIStackBox& into, bool open)
    {
        AudioMixerData& data = AudioMixer::GetData();
        AudioMixerBus* bus = data.FindBus(m_SelectedBus);
        if (!bus)
            return;
        const uint64_t id = bus->Id;
        const bool isMaster = id == NoxAudio::kAudioBusMaster;
        const auto findBus = [id]() { return AudioMixer::GetData().FindBus(id); };
        NoxUI::UIPropertyRows top(Ref<NoxUI::UIStackBox>(&into), m_Context);
        // (folded or open by what is picked, not remembered: a slot's settings come first)
        m_BusSection["Bus"] = open;
        NoxUI::UIPropertyRows rows = top.Section("Bus", open, &m_BusSection);
        if (!open)
        {
            const Ref<NoxUI::UIElement> card = rows.GetCard();
            if (!card->GetChildren().empty()) // (the card's first child is its header row)
                card->GetChildren().front()->AddChild(PanelChrome::MutedLabel(bus->Name + " \xC2\xB7 Output To " + (isMaster ? std::string("Speakers") : BusName(data, bus->Parent, "Master"))));
        }
        const Ref<NoxUI::UIStackBox>& body = rows.GetBody();

        if (isMaster)
            rows.Note("Master -- everything ends here, then the speakers.");
        else
        {
            // Renamed when the edit ends (Enter or click away), if the name is free; scripts name buses by it.
            auto field = NoxUI::MakeUI<NoxUI::UITextInput>();
            field->Text = bus->Name;
            field->WidthMode = NoxUI::UISizeMode::Fill;
            NoxUI::UITextInput* raw = field.get();
            const auto apply = [this, findBus, raw]()
            {
                AudioMixerBus* b = findBus();
                if (!b || raw->Text.empty() || raw->Text == b->Name)
                    return;
                const AudioMixerBus* other = AudioMixer::FindBus(raw->Text);
                if (other && other != b)
                {
                    raw->Text = b->Name; // (taken: back)
                    return;
                }
                b->Name = raw->Text;
                Changed(false);
            };
            field->OnSubmit = [apply](const std::string&) { apply(); };
            rows.Row("Name", field, "Scripts name buses by this (Audio.SetBusVolume(\"Music\", 0.5f)).");
            NoxUI::AppendSync(*field, [field = field.get(), apply]()
            {
                if (!NoxUI::HasState(field->GetState(), NoxUI::UIState::Focused))
                    apply();
            });

            Ref<NoxUI::UIButton> output = PanelChrome::Button("Dropdown", BusName(data, bus->Parent, "Master"), nullptr, "", false, {});
            output->WidthMode = NoxUI::UISizeMode::Fill;
            NoxUI::UIButton* outputRaw = output.get();
            output->OnClick = [this, id, outputRaw]()
            {
                if (!m_Context)
                    return;
                const AudioMixerData& d = AudioMixer::GetData();
                const AudioMixerBus* b = d.FindBus(id);
                NoxUI::UIMenuPopup::ShowPopupMenu(*m_Context, outputRaw->GetBounds(), BusMenu(d, b ? b->Parent : 0, false,
                    [&d, id](const AudioMixerBus& candidate) { return candidate.Id != id && !d.WouldLoop(id, candidate.Id) && !d.IsUnder(candidate.Id, id); },
                    [this, id](uint64_t chosen) { if (AudioMixerBus* target = AudioMixer::GetData().FindBus(id)) { target->Parent = chosen; Changed(true); } }));
            };
            rows.Row("Output To", output, "The bus this one plays into (its parent): Music -> Master, Footsteps -> SFX.");
        }
        rows.Check("Plays While Paused", [findBus]() { AudioMixerBus* b = findBus(); return b && b->PlaysWhilePaused; },
                   [this, findBus](bool v) { if (AudioMixerBus* b = findBus()) { b->PlaysWhilePaused = v; Changed(true); } },
                   "Its sounds keep playing while the game is paused (the UI bus: a pause menu's clicks).");
        body->AddChild(ValueRow("Volume", { id, AudioMixerValueKind::Volume, 0, 0 }, kFaderMinDb, kFaderMaxDb, "{:.1f} dB", 0.0f));
        if (!isMaster)
        {
            rows.Row("Duck When", DuckSourceButton(id), "This bus is turned down while that bus plays (Music ducked by Voice: dialogue stays clear). Its "
                                                        "Depth, Threshold, Attack and Release: click the Duck slot on the strip.");
            rows.Button("Delete Bus", [this, id]()
            {
                const AudioMixerBus* b = AudioMixer::GetData().FindBus(id);
                if (!b || !m_Context)
                    return;
                auto text = NoxUI::Label("Delete '" + b->Name + "'? Its children go to its Output To; sounds on it play into Master. (Undo brings it back.)", 16.0f);
                text->WordWrap = true;
                text->WidthMode = NoxUI::UISizeMode::Fill;
                NoxUI::UIModal::ShowCustom(*m_Context, "Delete Bus", text, { { "Delete", [this, id]() { DeleteBus(id); }, true, {}, true }, { "Cancel", {} } }, 420.0f);
            });
        }
    }

    void MixerPanel::MoveEffect(uint64_t busId, uint64_t effectId, int delta)
    {
        AudioMixerBus* b = AudioMixer::GetData().FindBus(busId);
        if (!b)
            return;
        const auto found = std::find_if(b->Effects.begin(), b->Effects.end(), [&](const AudioMixerEffect& e) { return e.Id == effectId; });
        if (found == b->Effects.end())
            return;
        const ptrdiff_t index = found - b->Effects.begin();
        const ptrdiff_t other = index + delta;
        if (other < 0 || other >= static_cast<ptrdiff_t>(b->Effects.size()))
            return;
        std::swap(b->Effects[static_cast<size_t>(index)], b->Effects[static_cast<size_t>(other)]);
        Changed(true);
    }

    void MixerPanel::RemoveEffect(uint64_t busId, uint64_t effectId)
    {
        AudioMixerBus* b = AudioMixer::GetData().FindBus(busId);
        if (!b)
            return;
        std::erase_if(b->Effects, [&](const AudioMixerEffect& e) { return e.Id == effectId; });
        for (AudioMixerSnapshot& snapshot : AudioMixer::GetData().Snapshots)
            std::erase_if(snapshot.Values, [&](const auto& entry) { return entry.first.Bus == busId && entry.first.Kind == AudioMixerValueKind::Effect && entry.first.Item == effectId; });
        if (m_SlotKind == SlotKind::Effect && m_SlotId == effectId)
        {
            m_SlotKind = SlotKind::None;
            m_SlotId = 0;
        }
        Changed(true);
    }

    void MixerPanel::RemoveSend(uint64_t busId, uint64_t target)
    {
        AudioMixerBus* b = AudioMixer::GetData().FindBus(busId);
        if (!b)
            return;
        std::erase_if(b->Sends, [&](const AudioMixerSend& s) { return s.Target == target; });
        for (AudioMixerSnapshot& snapshot : AudioMixer::GetData().Snapshots)
            std::erase_if(snapshot.Values, [&](const auto& entry) { return entry.first.Bus == busId && entry.first.Kind == AudioMixerValueKind::Send && entry.first.Item == target; });
        if (m_SlotKind == SlotKind::Send && m_SlotId == target)
        {
            m_SlotKind = SlotKind::None;
            m_SlotId = 0;
        }
        Changed(true);
    }

    void MixerPanel::StopDucking(uint64_t busId)
    {
        if (AudioMixerBus* b = AudioMixer::GetData().FindBus(busId))
        {
            b->Duck.Source = 0;
            if (m_SlotKind == SlotKind::Duck)
                m_SlotKind = SlotKind::None;
            Changed(true);
        }
    }

    void MixerPanel::DeleteBus(uint64_t id)
    {
        AudioMixerData& data = AudioMixer::GetData();
        const AudioMixerBus* bus = data.FindBus(id);
        if (!bus || id == NoxAudio::kAudioBusMaster)
            return;
        const uint64_t parent = bus->Parent;
        for (AudioMixerBus& other : data.Buses)
        {
            if (other.Parent == id)
                other.Parent = parent;
            std::erase_if(other.Sends, [&](const AudioMixerSend& send) { return send.Target == id; });
            for (AudioMixerEffect& effect : other.Effects)
                if (effect.Sidechain == id)
                    effect.Sidechain = 0;
            if (other.Duck.Source == id)
                other.Duck.Source = 0;
        }
        if (data.Reflections.Bus == id)
            data.Reflections.Bus = NoxAudio::kAudioBusMaster; // (the old panel left the reflections on a bus that was gone)
        for (AudioMixerSnapshot& snapshot : data.Snapshots)
            std::erase_if(snapshot.Values, [&](const auto& entry) { return entry.first.Bus == id || (entry.first.Kind == AudioMixerValueKind::Send && entry.first.Item == id); });
        std::erase_if(data.Buses, [&](const AudioMixerBus& candidate) { return candidate.Id == id; });
        m_SelectedBus = parent;
        m_SlotKind = SlotKind::None;
        m_SlotId = 0;
        Changed(true);
    }
}

#include "McpUITools.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <format>
#include <memory>
#include <typeinfo>

#include <SDL3/SDL.h>

#include "McpToolHelpers.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/UI/Core/UILayer.h"
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Core/UIViewportManager.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UITextInput.h>

namespace Nox::Mcp
{
    using namespace ::NoxMcp;
    namespace
    {
        struct Window
        {
            SDL_WindowID Id = 0;
            std::string Title;
            NoxUI::UIContext* Context = nullptr;
            float Scale = 1.0f; // window coordinates per UI unit
        };

        // The editor's main window first, then the panels that were torn off into windows of their own.
        std::vector<Window> Windows()
        {
            std::vector<Window> windows;
            UILayer* layer = Application::Get().GetUILayer();
            if (!layer)
                return windows;
            auto add = [&](SDL_Window* window, NoxUI::UIContext& context)
            {
                const float density = std::max(SDL_GetWindowPixelDensity(window), 0.01f);
                windows.push_back({ SDL_GetWindowID(window), SDL_GetWindowTitle(window), &context, context.GetEffectiveUIScale() / density });
            };
            add(Application::Get().getWindow()->getHandle(), layer->GetContext());
            int count = 0;
            if (SDL_Window** all = SDL_GetWindows(&count))
            {
                for (int i = 0; i < count; ++i)
                    if (NoxUI::UIViewport* viewport = layer->GetViewportManager() ? layer->GetViewportManager()->FindByWindowID(SDL_GetWindowID(all[i])) : nullptr)
                        add(all[i], viewport->Context);
                SDL_free(all);
            }
            return windows;
        }

        std::string TextOf(const NoxUI::UIElement& element)
        {
            if (const auto* button = dynamic_cast<const NoxUI::UIButton*>(&element))
                return button->GetText();
            if (const auto* label = dynamic_cast<const NoxUI::UILabel*>(&element))
                return label->Text;
            if (const auto* input = dynamic_cast<const NoxUI::UITextInput*>(&element))
                return input->Text;
            return {};
        }

        std::string ClassOf(const NoxUI::UIElement& element)
        {
            std::string name = typeid(element).name();
            if (const size_t colon = name.rfind(':'); colon != std::string::npos)
                name.erase(0, colon + 1);
            return name.starts_with("class ") ? name.substr(6) : name;
        }

        std::string LowerCase(std::string text)
        {
            std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        bool Has(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

        // The visible part of an element in window coordinates (clipped by what it is in: a row scrolled away has none).
        void Collect(const NoxUI::UIElement& element, const NoxUI::UIRect& clip, const Window& window, const std::string& text, const std::string& kind, size_t limit,
                     Json& found)
        {
            if (!element.Visible || found.size() >= limit)
                return;
            const NoxUI::UIRect bounds = element.GetBounds();
            const glm::vec2 low = glm::max(bounds.Min, clip.Min), high = glm::min(bounds.Max, clip.Max);
            const bool shown = high.x > low.x && high.y > low.y;
            if (shown)
            {
                const std::string own = TextOf(element), name = ClassOf(element);
                const bool texts = text.empty() ? !own.empty() || !element.Tooltip.empty() || !kind.empty()
                                                : Has(LowerCase(own), text) || Has(LowerCase(element.Tooltip), text);
                if (texts && (kind.empty() || Has(LowerCase(name), kind)))
                {
                    const glm::vec2 a = low * window.Scale, b = high * window.Scale;
                    Json entry{ { "window", window.Id }, { "class", name }, { "text", own }, { "x", std::round((a.x + b.x) * 0.5f) }, { "y", std::round((a.y + b.y) * 0.5f) } };
                    entry["rect"] = Json::array({ std::round(a.x), std::round(a.y), std::round(b.x), std::round(b.y) });
                    if (!element.Tooltip.empty())
                        entry["tooltip"] = element.Tooltip;
                    found.push_back(std::move(entry));
                }
            }
            for (const Ref<NoxUI::UIElement>& child : element.GetChildren())
                if (child)
                    Collect(*child, element.ClipChildren ? NoxUI::UIRect{ low, glm::max(low, high) } : clip, window, text, kind, limit, found);
        }

        SDL_Keymod ParseModifiers(const std::string& text)
        {
            int mods = SDL_KMOD_NONE;
            const std::string lower = LowerCase(text);
            if (Has(lower, "ctrl"))
                mods |= SDL_KMOD_LCTRL;
            if (Has(lower, "shift"))
                mods |= SDL_KMOD_LSHIFT;
            if (Has(lower, "alt"))
                mods |= SDL_KMOD_LALT;
            return static_cast<SDL_Keymod>(mods);
        }

        // One event a frame, so the editor sees what a hand would do: a press, moves, a release.
        struct Playback
        {
            std::deque<std::function<void()>> Steps;
            glm::vec2 Pointer{ 0.0f };
            SDL_WindowID Target = 0;
            SDL_MouseButtonFlags Held = 0;

            void Then(std::function<void()> run) { Steps.push_back(std::move(run)); }
            void Move(glm::vec2 to)
            {
                Then([this, to]()
                {
                    SDL_Event e{};
                    e.type = SDL_EVENT_MOUSE_MOTION;
                    e.motion.windowID = Target;
                    e.motion.timestamp = SDL_GetTicksNS();
                    e.motion.state = Held;
                    e.motion.x = to.x;
                    e.motion.y = to.y;
                    e.motion.xrel = to.x - Pointer.x;
                    e.motion.yrel = to.y - Pointer.y;
                    Pointer = to;
                    SDL_PushEvent(&e);
                });
            }
            void Button(int button, bool down, int clicks)
            {
                Then([this, button, down, clicks]()
                {
                    SDL_Event e{};
                    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
                    e.button.windowID = Target;
                    e.button.timestamp = SDL_GetTicksNS();
                    e.button.button = static_cast<Uint8>(button);
                    e.button.down = down;
                    e.button.clicks = static_cast<Uint8>(clicks);
                    e.button.x = Pointer.x;
                    e.button.y = Pointer.y;
                    const SDL_MouseButtonFlags bit = SDL_BUTTON_MASK(button);
                    Held = down ? Held | bit : Held & ~bit;
                    SDL_PushEvent(&e);
                });
            }
            void Key(SDL_Scancode scancode, SDL_Keycode key, SDL_Keymod mods, bool down)
            {
                Then([this, scancode, key, mods, down]()
                {
                    SDL_Event e{};
                    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
                    e.key.windowID = Target;
                    e.key.timestamp = SDL_GetTicksNS();
                    e.key.scancode = scancode;
                    e.key.key = key;
                    e.key.mod = mods;
                    e.key.down = down;
                    SDL_PushEvent(&e);
                });
            }
        };
    }

    std::vector<Tool> CreateUITools(const EditorContext& context)
    {
        std::vector<Tool> tools;
        {
            Tool tool;
            tool.Name = "find_ui";
            tool.Title = "Find in the editor's windows";
            tool.Description = "What the editor's own windows show: every visible element whose text or tooltip contains 'text' (case ignored), with its class, its "
                               "window and its middle in window coordinates (what ui_input takes). Without 'text': everything that has a text or a tooltip. Also "
                               "lists the windows.";
            tool.Access = ToolAccess::Execute;
            tool.InputSchema = Schema()
                                   .String("text", "Part of the text or the tooltip")
                                   .String("class", "Part of the element's class (UIButton, UITextInput, SheetCanvas ...)")
                                   .Integer("window", "Only this window", false, 0)
                                   .Integer("limit", "At most this many (default 60)", false, 1, 1000);
            tool.Handler = [](const Json& arguments, ToolDone done)
            {
                Json windows = Json::array(), elements = Json::array();
                const size_t limit = arguments.value("limit", 60);
                const SDL_WindowID only = arguments.value("window", 0u);
                const std::string text = LowerCase(arguments.value("text", std::string())), kind = LowerCase(arguments.value("class", std::string()));
                for (const Window& window : Windows())
                {
                    int width = 0, height = 0;
                    SDL_GetWindowSize(SDL_GetWindowFromID(window.Id), &width, &height);
                    windows.push_back(Json{ { "window", window.Id }, { "title", window.Title }, { "width", width }, { "height", height } });
                    if (only != 0 && only != window.Id)
                        continue;
                    const NoxUI::UIRect all{ glm::vec2(0.0f), glm::vec2(1.0e6f) };
                    // (the menu or dialog on top first)
                    if (window.Context->GetOverlayCount() > 0 && window.Context->GetOverlay())
                        Collect(*window.Context->GetOverlay(), all, window, text, kind, limit, elements);
                    if (window.Context->GetRoot())
                        Collect(*window.Context->GetRoot(), all, window, text, kind, limit, elements);
                }
                done(ToolResult::Data(Json{ { "windows", windows }, { "elements", elements } }));
            };
            tools.push_back(std::move(tool));
        }
        {
            Tool tool;
            tool.Name = "ui_input";
            tool.Title = "Use the editor's windows";
            tool.Description =
                "Pointer and keyboard input into one of the editor's own windows, one event a frame; the real mouse is not moved. 'steps' run in order, each one "
                "of: {\"move\":[x,y]}, {\"click\":[x,y],\"button\":1,\"count\":2}, {\"drag\":[[x,y],[x,y],...],\"button\":1}, {\"down\":1}, {\"up\":1}, "
                "{\"wheel\":[dx,dy]}, {\"key\":\"Delete\"} (SDL key names: Return, Escape, Space, A, F2 ...), {\"text\":\"typed\"}, {\"wait\":frames}. "
                "\"mods\":\"ctrl shift alt\" goes with any of them. Places are find_ui's.";
            tool.Access = ToolAccess::Execute;
            tool.InputSchema = Schema().Array("steps", "The input, in order", "object", true).Integer("window", "The window (find_ui; default: the main one)", false, 0);
            tool.Handler = [context](const Json& arguments, ToolDone done)
            {
                const std::vector<Window> windows = Windows();
                const SDL_WindowID wanted = arguments.value("window", 0u);
                const auto window = std::ranges::find_if(windows, [&](const Window& w) { return wanted == 0 || w.Id == wanted; });
                if (window == windows.end() || !context.EveryFrame)
                {
                    done(ToolResult::Error("no such window"));
                    return;
                }
                auto play = std::make_shared<Playback>();
                play->Target = window->Id;
                play->Pointer = window->Context->GetLastMousePos() * window->Scale;
                Playback* p = play.get();
                try
                {
                    for (const Json& step : arguments.at("steps"))
                    {
                        const SDL_Keymod mods = ParseModifiers(step.value("mods", std::string()));
                        const int button = step.value("button", 1);
                        auto place = [](const Json& at) { return glm::vec2(at.at(0).get<float>(), at.at(1).get<float>()); };
                        if (mods != SDL_KMOD_NONE)
                            p->Then([mods]() { SDL_SetModState(mods); });
                        if (step.contains("move"))
                            p->Move(place(step["move"]));
                        else if (step.contains("click"))
                        {
                            p->Move(place(step["click"]));
                            for (int i = 1; i <= step.value("count", 1); ++i)
                            {
                                p->Button(button, true, i);
                                p->Button(button, false, i);
                            }
                        }
                        else if (step.contains("drag"))
                        {
                            const Json& path = step["drag"];
                            glm::vec2 from = place(path.at(0));
                            p->Move(from);
                            p->Button(button, true, 1);
                            for (size_t i = 1; i < path.size(); ++i)
                            {
                                const glm::vec2 to = place(path.at(i));
                                const int parts = std::clamp(static_cast<int>(glm::length(to - from) / 12.0f), 2, 24);
                                for (int part = 1; part <= parts; ++part)
                                    p->Move(glm::mix(from, to, static_cast<float>(part) / static_cast<float>(parts)));
                                from = to;
                            }
                            p->Button(button, false, 1);
                        }
                        else if (step.contains("down"))
                            p->Button(step["down"].get<int>(), true, 1);
                        else if (step.contains("up"))
                            p->Button(step["up"].get<int>(), false, 1);
                        else if (step.contains("wheel"))
                            p->Then([p, by = place(step["wheel"])]()
                            {
                                SDL_Event e{};
                                e.type = SDL_EVENT_MOUSE_WHEEL;
                                e.wheel.windowID = p->Target;
                                e.wheel.x = by.x;
                                e.wheel.y = by.y;
                                e.wheel.mouse_x = p->Pointer.x;
                                e.wheel.mouse_y = p->Pointer.y;
                                SDL_PushEvent(&e);
                            });
                        else if (step.contains("key"))
                        {
                            const std::string name = step["key"].get<std::string>();
                            const SDL_Keycode key = SDL_GetKeyFromName(name.c_str());
                            if (key == SDLK_UNKNOWN)
                            {
                                done(ToolResult::Error(std::format("unknown key '{}'", name)));
                                return;
                            }
                            const SDL_Scancode scancode = SDL_GetScancodeFromKey(key, nullptr);
                            p->Key(scancode, key, mods, true);
                            p->Key(scancode, key, mods, false);
                        }
                        else if (step.contains("text"))
                            p->Then([p, text = step["text"].get<std::string>()]()
                            {
                                // (the text of a pushed event has no owner: it goes to the window's context itself, as the event would)
                                for (const Window& w : Windows())
                                    if (w.Id == p->Target)
                                        w.Context->OnTextInput(text);
                            });
                        else if (step.contains("wait"))
                            for (int i = 0; i < std::clamp(step["wait"].get<int>(), 0, 600); ++i)
                                p->Then([]() {});
                        else
                        {
                            done(ToolResult::Error("a step has nothing to do: " + step.dump()));
                            return;
                        }
                        if (mods != SDL_KMOD_NONE)
                            p->Then([]() { SDL_SetModState(SDL_KMOD_NONE); });
                    }
                }
                catch (const std::exception& e)
                {
                    done(ToolResult::Error(std::format("the steps cannot be read: {}", e.what())));
                    return;
                }
                for (int i = 0; i < 3; ++i) // (what the last event changed is drawn when the answer comes)
                    p->Then([]() {});
                context.EveryFrame([play, done]()
                {
                    if (play->Steps.empty())
                    {
                        done(ToolResult::Text("done"));
                        return true;
                    }
                    const std::function<void()> step = std::move(play->Steps.front());
                    play->Steps.pop_front();
                    step();
                    return false;
                });
            };
            tools.push_back(std::move(tool));
        }
        return tools;
    }
}

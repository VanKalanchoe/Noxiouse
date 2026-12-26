#include "McpInputAutomation.h"
#include "McpHost.h"
#include "McpSceneHelpers.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <format>
#include <memory>

#include "NoxCore/Core/Input.h"

namespace Nox::Mcp
{
    using namespace ::NoxMcp;
    namespace
    {
        constexpr double MaxSeconds = 50.0;     // of one call (under the server's 60 s call time-out)
        constexpr double DefaultHold = 0.1;     // seconds
        constexpr double DefaultStepWait = 0.05;

        double Seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

        int ButtonByName(const std::string& name)
        {
            const std::string lower = Lower(name);
            return lower == "left" ? 1 : lower == "middle" ? 2 : lower == "right" ? 3 : 0;
        }

        bool Number(const Json& object, const char* name, double fallback, double minimum, double maximum, double& out, std::string& error)
        {
            out = fallback;
            const auto found = object.find(name);
            if (found == object.end())
                return true;
            if (found->is_number())
                out = found->get<double>();
            if (!found->is_number() || !(out >= minimum && out <= maximum))
            {
                error = std::format("'{}' must be a number from {:g} to {:g}", name, minimum, maximum);
                return false;
            }
            return true;
        }

        bool Pair(const Json& object, const char* name, double& x, double& y, std::string& error)
        {
            const Json& pair = object[name];
            if (!pair.is_array() || pair.size() != 2 || !pair[0].is_number() || !pair[1].is_number())
            {
                error = std::format("'{}' must be [x, y]", name);
                return false;
            }
            x = pair[0].get<double>();
            y = pair[1].get<double>();
            return true;
        }

        // One set of keys, buttons, motion ... (a step, or a whole call) without its times.
        bool ParseHold(const Json& step, const glm::vec2& view, InputPlayer::Hold& hold, std::string& error)
        {
            for (const char* name : { "keys", "mouse_buttons" })
            {
                const auto found = step.find(name);
                if (found == step.end())
                    continue;
                if (!found->is_array() || !std::ranges::all_of(*found, [](const Json& value) { return value.is_string(); }))
                {
                    error = std::format("'{}' must be a list of names", name);
                    return false;
                }
                const bool keys = std::string_view(name) == "keys";
                for (const Json& value : *found)
                {
                    const std::string text = value.get<std::string>();
                    const int code = keys ? KeyScancode(text) : ButtonByName(text);
                    if (code == 0)
                    {
                        if (!keys)
                            error = std::format("unknown mouse button '{}' (left, right, middle)", text);
                        else
                        {
                            std::string names;
                            for (const std::string& known : KeyNames())
                                names += (names.empty() ? "" : ", ") + known;
                            error = std::format("unknown key '{}' (keys: {})", text, names);
                        }
                        return false;
                    }
                    (keys ? hold.Keys : hold.Buttons).push_back(code);
                }
            }
            double x = 0.0, y = 0.0;
            if (step.contains("mouse_move"))
            {
                if (!Pair(step, "mouse_move", x, y, error))
                    return false;
                hold.MoveX = static_cast<float>(x);
                hold.MoveY = static_cast<float>(y);
            }
            if (step.contains("mouse_position"))
            {
                glm::vec2 place;
                if (!Pair(step, "mouse_position", x, y, error) || !ParseViewPosition(x, y, view, place, error))
                    return false;
                hold.HasPosition = true;
                hold.X = place.x;
                hold.Y = place.y;
            }
            double scroll = 0.0;
            if (!Number(step, "scroll", 0.0, -1000.0, 1000.0, scroll, error))
                return false;
            hold.Scroll = static_cast<float>(scroll);
            if (const auto text = step.find("text"); text != step.end())
            {
                if (!text->is_string())
                {
                    error = "'text' must be a string";
                    return false;
                }
                hold.Text = text->get<std::string>();
            }
            return true;
        }

        bool Does(const InputPlayer::Hold& hold)
        {
            return !hold.Keys.empty() || !hold.Buttons.empty() || hold.MoveX != 0.0f || hold.MoveY != 0.0f || hold.Scroll != 0.0f || hold.HasPosition ||
                   !hold.Text.empty();
        }

        bool ParseNumber(const std::string& text, double& out)
        {
            const char* end = text.data() + text.size();
            const auto result = std::from_chars(text.data(), end, out);
            return result.ec == std::errc() && result.ptr == end && std::isfinite(out);
        }
    }

    InputAutomation& InputAutomation::Get()
    {
        static InputAutomation automation;
        return automation;
    }

    void InputAutomation::Play(std::vector<InputPlayer::Hold> holds, std::function<void(bool)> answer)
    {
        Call call;
        call.Answer = std::move(answer);
        for (InputPlayer::Hold& hold : holds)
            call.Ids.push_back(m_Player.Add(std::move(hold)));
        if (call.Ids.empty())
        {
            if (call.Answer)
                call.Answer(true);
        }
        else if (call.Answer)
            m_Calls.push_back(std::move(call));
    }

    void InputAutomation::Apply(const InputPlayer::Frame& frame)
    {
        for (const auto& [key, down] : frame.Keys)
            Input::SetInjectedKey(static_cast<Key>(static_cast<uint16_t>(key)), down);
        for (const auto& [button, down] : frame.Buttons)
            Input::SetInjectedMouseButton(button, down);
        if (frame.MoveX != 0.0f || frame.MoveY != 0.0f)
            Input::AddInjectedMouseMotion(frame.MoveX, frame.MoveY);
        if (frame.Scroll != 0.0f)
            Input::AddInjectedScroll(frame.Scroll);
        if (!frame.Text.empty())
            Input::AddInjectedText(frame.Text);
        if (frame.HasPosition)
        {
            Input::SetInjectedCursor({ frame.X, frame.Y });
            m_CursorFrames = 2;
        }
        else if (m_CursorFrames > 0 && --m_CursorFrames == 0)
            Input::ReleaseInjectedCursor();
    }

    void InputAutomation::Answer(const InputPlayer::Frame& frame, bool played)
    {
        std::vector<Call> finished;
        for (auto call = m_Calls.begin(); call != m_Calls.end();)
        {
            std::erase_if(call->Ids, [&](uint64_t id) { return std::ranges::find(frame.Finished, id) != frame.Finished.end(); });
            if (!call->Ids.empty())
            {
                ++call;
                continue;
            }
            finished.push_back(std::move(*call));
            call = m_Calls.erase(call);
        }
        for (const Call& call : finished) // (an answer may start the next call)
            call.Answer(played);
    }

    void InputAutomation::Update(bool playing)
    {
        if (!playing)
        {
            if (!m_Player.Empty() || m_CursorFrames > 0)
                Stop();
            return;
        }
        if (m_Player.Empty() && m_CursorFrames == 0)
            return;
        const InputPlayer::Frame frame = m_Player.Advance(Seconds());
        Apply(frame);
        Answer(frame, true);
    }

    void InputAutomation::Stop()
    {
        const InputPlayer::Frame frame = m_Player.Clear();
        Apply(frame);
        Input::ClearInjected();
        m_CursorFrames = 0;
        m_WaitUntil = 0.0;
        Answer(frame, false);
    }

    void InputAutomation::Wait(double seconds)
    {
        m_WaitUntil = std::max(m_WaitUntil, Seconds()) + std::max(seconds, 0.0);
    }

    double InputAutomation::GetWait() const { return std::max(0.0, m_WaitUntil - Seconds()); }

    bool ParseViewPosition(double x, double y, const glm::vec2& view, glm::vec2& normalized, std::string& error)
    {
        if (x >= 0.0 && y >= 0.0 && x <= 1.0 && y <= 1.0)
        {
            normalized = { static_cast<float>(x), static_cast<float>(y) };
            return true;
        }
        if (view.x < 1.0f || view.y < 1.0f)
        {
            error = "the game has no view yet: give the mouse position as parts of it (0..1)";
            return false;
        }
        if (x < 0.0 || y < 0.0 || x > view.x || y > view.y)
        {
            error = std::format("mouse position {:g}, {:g} is outside the game's view ({:g} x {:g} pixels; or 0..1 for a part of it)", x, y, view.x, view.y);
            return false;
        }
        normalized = { static_cast<float>(x / view.x), static_cast<float>(y / view.y) };
        return true;
    }

    bool ParseInput(const Json& arguments, const glm::vec2& view, std::vector<InputPlayer::Hold>& holds, double& seconds, std::string& error)
    {
        holds.clear();
        seconds = 0.0;
        InputPlayer::Hold whole;
        if (!ParseHold(arguments, view, whole, error))
            return false;
        const auto sequence = arguments.find("sequence");
        if (sequence == arguments.end())
        {
            if (!Number(arguments, "duration", DefaultHold, 0.0, MaxSeconds, seconds, error))
                return false;
            if (!Does(whole))
            {
                error = "nothing to do: give keys, mouse_buttons, mouse_position, mouse_move, scroll or text, or a sequence of them";
                return false;
            }
            whole.Duration = seconds;
            holds.push_back(std::move(whole));
            return true;
        }

        if (!sequence->is_array() || sequence->empty())
        {
            error = "'sequence' must be a list of steps";
            return false;
        }
        double at = 0.0; // where the next step starts, without its wait
        for (size_t index = 0; index < sequence->size(); ++index)
        {
            const Json& step = (*sequence)[index];
            InputPlayer::Hold hold;
            double wait = 0.0;
            if (!step.is_object())
                error = "not an object";
            else if (ParseHold(step, view, hold, error) && Number(step, "duration", DefaultHold, 0.0, MaxSeconds, hold.Duration, error) &&
                     Number(step, "wait", index == 0 ? 0.0 : DefaultStepWait, 0.0, MaxSeconds, wait, error) &&
                     Number(step, "at", at + wait, 0.0, MaxSeconds, hold.Delay, error) && !Does(hold))
            {
                hold.Duration = step.contains("duration") ? hold.Duration : 0.0; // (a step that only waits)
            }
            if (!error.empty())
            {
                error = std::format("step {} of the sequence: {}", index + 1, error);
                return false;
            }
            at = hold.Delay + hold.Duration;
            seconds = std::max(seconds, at);
            if (Does(hold))
                holds.push_back(std::move(hold));
        }
        if (seconds > MaxSeconds)
        {
            error = std::format("the sequence takes {:.1f} s: at most {:g} s in one call", seconds, MaxSeconds);
            return false;
        }
        // The cursor stays where a step put it until a later one moves it: a hold of its own up to there, so the real mouse does not take
        // it away between two clicks.
        std::vector<InputPlayer::Hold> cursors;
        for (const InputPlayer::Hold& hold : holds)
        {
            if (!hold.HasPosition)
                continue;
            double until = seconds;
            for (const InputPlayer::Hold& other : holds)
                if (other.HasPosition && other.Delay > hold.Delay)
                    until = std::min(until, other.Delay);
            InputPlayer::Hold cursor;
            cursor.Delay = hold.Delay;
            cursor.Duration = std::max(until - hold.Delay, 0.0);
            cursor.HasPosition = true;
            cursor.X = hold.X;
            cursor.Y = hold.Y;
            cursors.push_back(std::move(cursor));
        }
        holds.insert(holds.end(), cursors.begin(), cursors.end());
        if (Does(whole))
        {
            if (!Number(arguments, "duration", seconds, 0.0, MaxSeconds, whole.Duration, error))
                return false;
            seconds = std::max(seconds, whole.Duration);
            // (first, so that a step's own position wins over it from the step's start)
            holds.insert(holds.begin(), std::move(whole));
        }
        if (holds.empty())
        {
            error = "nothing to do: the sequence's steps press and move nothing";
            return false;
        }
        return true;
    }

    std::vector<Console::Registration> RegisterInputCommands(std::function<bool()> playing, std::function<glm::vec2()> view)
    {
        std::vector<Console::Registration> commands;
        Console& console = Console::Get();
        // Fills the hold from the arguments; an empty answer: play it, else what is wrong.
        using Fill = std::function<std::string(const std::vector<std::string>&, InputPlayer::Hold&)>;
        auto add = [&](const char* name, std::string usage, const char* help, Fill fill)
        {
            commands.push_back(console.RegisterCommand({ name, usage, help, ::Nox::ConsoleAccess::Write,
                [playing, fill = std::move(fill), usage](const std::vector<std::string>& arguments, ConsoleOutput& output)
                {
                    if (!playing())
                    {
                        output.Error("input goes to the game: start Play first");
                        return;
                    }
                    InputPlayer::Hold hold;
                    if (const std::string error = fill(arguments, hold); !error.empty())
                    {
                        output.Error(std::format("{} (usage: {})", error, usage));
                        return;
                    }
                    hold.Delay = InputAutomation::Get().GetWait();
                    InputAutomation::Get().Play({ std::move(hold) });
                } }));
        };
        // An optional last argument: how long, in seconds.
        auto time = [](const std::vector<std::string>& arguments, size_t index, double fallback, InputPlayer::Hold& hold) -> std::string
        {
            hold.Duration = fallback;
            if (index < arguments.size() && (!ParseNumber(arguments[index], hold.Duration) || hold.Duration < 0.0 || hold.Duration > 3600.0))
                return std::format("'{}' is not a time in seconds", arguments[index]);
            return arguments.size() > index + 1 ? std::string("too many arguments") : std::string();
        };
        auto place = [view](const std::vector<std::string>& arguments, size_t index, InputPlayer::Hold& hold) -> std::string
        {
            double x = 0.0, y = 0.0;
            glm::vec2 at;
            std::string error;
            if (index + 1 >= arguments.size() || !ParseNumber(arguments[index], x) || !ParseNumber(arguments[index + 1], y))
                return "x and y: pixels of the game's view, or 0..1";
            if (!ParseViewPosition(x, y, view(), at, error))
                return error;
            hold.HasPosition = true;
            hold.X = at.x;
            hold.Y = at.y;
            return {};
        };

        add("input.mouse", "input.mouse <x> <y> [seconds]", "Puts the game's cursor there: pixels of its view, or 0..1; it stays until the real mouse moves",
            [place, time](const std::vector<std::string>& arguments, InputPlayer::Hold& hold)
            {
                const std::string error = place(arguments, 0, hold);
                return error.empty() ? time(arguments, 2, 0.0, hold) : error;
            });
        add("input.click", "input.click [left|right|middle] [x y] [seconds]", "Clicks (or holds) a mouse button in the game, at a place of its view when given",
            [place, time](const std::vector<std::string>& arguments, InputPlayer::Hold& hold)
            {
                size_t next = 0;
                int button = 1;
                if (!arguments.empty())
                {
                    double number = 0.0;
                    if (!ParseNumber(arguments[0], number))
                    {
                        button = ButtonByName(arguments[0]);
                        if (button == 0)
                            return std::format("unknown mouse button '{}'", arguments[0]);
                        next = 1;
                    }
                }
                hold.Buttons.push_back(button);
                if (arguments.size() >= next + 2)
                {
                    if (const std::string error = place(arguments, next, hold); !error.empty())
                        return error;
                    next += 2;
                }
                return time(arguments, next, 0.05, hold);
            });
        add("input.key", "input.key <key[+key...]> [seconds]", "Holds keys in the game: input.key W 0.5, input.key LeftShift+W 2",
            [time](const std::vector<std::string>& arguments, InputPlayer::Hold& hold)
            {
                if (arguments.empty())
                    return std::string("which key?");
                size_t start = 0;
                while (start <= arguments[0].size())
                {
                    const size_t end = std::min(arguments[0].find('+', start), arguments[0].size());
                    const std::string name = arguments[0].substr(start, end - start);
                    const int key = KeyScancode(name);
                    if (key == 0)
                        return std::format("unknown key '{}'", name);
                    hold.Keys.push_back(key);
                    start = end + 1;
                }
                return time(arguments, 1, 0.05, hold);
            });
        add("input.move", "input.move <dx> <dy> [seconds]", "Moves the mouse by pixels over the time (what a camera turns by), not the cursor",
            [time](const std::vector<std::string>& arguments, InputPlayer::Hold& hold)
            {
                double x = 0.0, y = 0.0;
                if (arguments.size() < 2 || !ParseNumber(arguments[0], x) || !ParseNumber(arguments[1], y))
                    return std::string("how far, in pixels?");
                hold.MoveX = static_cast<float>(x);
                hold.MoveY = static_cast<float>(y);
                return time(arguments, 2, 0.1, hold);
            });
        add("input.scroll", "input.scroll <notches> [seconds]", "Turns the mouse wheel in the game (positive: away from you)",
            [time](const std::vector<std::string>& arguments, InputPlayer::Hold& hold)
            {
                double notches = 0.0;
                if (arguments.empty() || !ParseNumber(arguments[0], notches))
                    return std::string("how many notches?");
                hold.Scroll = static_cast<float>(notches);
                return time(arguments, 1, 0.0, hold);
            });
        add("input.text", "input.text <text>", "Types into the focused text field of the game's UI",
            [](const std::vector<std::string>& arguments, InputPlayer::Hold& hold)
            {
                for (const std::string& word : arguments)
                    hold.Text += (hold.Text.empty() ? "" : " ") + word;
                return hold.Text.empty() ? std::string("which text?") : std::string();
            });
        commands.push_back(console.RegisterCommand({ "input.wait", "input.wait <seconds>",
            "The input commands after it start that much later: input.key W 1; input.wait 1.2; input.click left", ::Nox::ConsoleAccess::Write,
            [](const std::vector<std::string>& arguments, ConsoleOutput& output)
            {
                double seconds = 0.0;
                if (arguments.size() != 1 || !ParseNumber(arguments[0], seconds) || seconds < 0.0 || seconds > 3600.0)
                    output.Error("usage: input.wait <seconds>");
                else
                    InputAutomation::Get().Wait(seconds);
            } }));
        commands.push_back(console.RegisterCommand({ "input.release", "input.release", "Lets go of every key, button and the cursor the input commands hold",
            ::Nox::ConsoleAccess::Write, [](const std::vector<std::string>&, ConsoleOutput&) { InputAutomation::Get().Stop(); } }));
        return commands;
    }
}

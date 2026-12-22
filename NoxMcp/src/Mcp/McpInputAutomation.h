#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include <NoxMcp/McpInputPlayer.h>
#include <NoxMcp/McpProtocol.h>
#include "NoxCore/Console/Console.h"

namespace Nox::Mcp
{
    // Plays timed input into the running game -- keys, mouse buttons, the cursor, the wheel, text -- as its scripts (C# Input) and its UI
    // documents read it, whether the window is in front or not: what the inject_input tool and the console's input.* commands share. The
    // host (EditorLayer, RuntimeLayer) calls Update once a frame, before the scene's.
    class InputAutomation
    {
    public:
        static InputAutomation& Get();

        // `answer` (optional) once all of them have let go: true; false when Play ended first.
        void Play(std::vector<NoxMcp::InputPlayer::Hold> holds, std::function<void(bool played)> answer = {});
        void Update(bool playing); // (not playing: lets go of everything)
        void Stop();               // lets go of everything now; the answers still waited for get false
        bool Empty() const { return m_Player.Empty(); }

        // The console's timeline: commands start where input.wait has moved it to (seconds from now).
        void Wait(double seconds);
        double GetWait() const;

    private:
        void Apply(const NoxMcp::InputPlayer::Frame& frame);
        void Answer(const NoxMcp::InputPlayer::Frame& frame, bool played);

        struct Call
        {
            std::vector<uint64_t> Ids; // the holds still going
            std::function<void(bool)> Answer;
        };
        NoxMcp::InputPlayer m_Player;
        std::vector<Call> m_Calls;
        double m_WaitUntil = 0.0;
        int m_CursorFrames = 0; // frames until the injected cursor is let go: the button let go with it still lands there
    };

    // What an inject_input call asks for, as holds: its keys, buttons, motion, position, wheel and text at once, or its 'sequence' one step
    // after the other (what stands beside the sequence is held all along). `view`: the game's view in pixels. False: `error` says why.
    bool ParseInput(const NoxMcp::Json& arguments, const glm::vec2& view, std::vector<NoxMcp::InputPlayer::Hold>& holds, double& seconds, std::string& error);
    // A place in the game's view: two numbers up to 1 are parts of it, else pixels from the top-left corner. Out: 0..1.
    bool ParseViewPosition(double x, double y, const glm::vec2& view, glm::vec2& normalized, std::string& error);

    // input.mouse, input.click, input.key, input.move, input.scroll, input.text, input.wait, input.release. `playing`: the game takes
    // input (now, or once its scene runs); `view`: its view in pixels ((0, 0): not known yet).
    std::vector<Console::Registration> RegisterInputCommands(std::function<bool()> playing, std::function<glm::vec2()> view);
}

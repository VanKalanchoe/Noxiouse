#pragma once

namespace Nox
{
    // What the running game asks of the program around it (Game.Quit / Game.QuitOnEscape in scripts). NoxRuntime and NoxEditor read it
    // after the scene's update: NoxRuntime closes, NoxEditor stops Play. Main thread only.
    class GameControl
    {
    public:
        static void RequestQuit() { s_QuitRequested = true; }
        // True once after RequestQuit.
        static bool TakeQuitRequest()
        {
            const bool requested = s_QuitRequested;
            s_QuitRequested = false;
            return requested;
        }

        // On (the default): Esc quits NoxRuntime and stops the editor's Play. Off: Esc is the game's, for its pause menu.
        static bool QuitsOnEscape() { return s_QuitOnEscape; }
        static void SetQuitOnEscape(bool quit) { s_QuitOnEscape = quit; }

        // Back to the defaults: when Play stops, or another scene / project is started.
        static void Reset()
        {
            s_QuitRequested = false;
            s_QuitOnEscape = true;
        }

    private:
        static inline bool s_QuitRequested = false;
        static inline bool s_QuitOnEscape = true;
    };
}

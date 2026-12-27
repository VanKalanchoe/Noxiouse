// The program's entry: SDL's callbacks (start, events, frames, end). A file of its own, apart from Application: a program with its own
// main() (NoxToolsTest, NoxNetTest) links Application with the scene and must not get this one's main() with it.
#include "Application.h"

#define SDL_MAIN_USE_CALLBACKS 1  /* use the callbacks instead of main() */
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cctype>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "NoxCore/Animation/AnimationGraphNodes.h"
#include "NoxCore/Audio/AudioGraph.h"
#include "NoxCore/Core/EngineFolder.h"
#include "NoxCore/Core/Input.h"
#include "NoxCore/Events/InputEvents.h"
#include "NoxCore/Events/WindowEvents.h"
#include "NoxCore/Renderer/MaterialGraph.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/UI/Core/UILayer.h"
#include <NoxUI/Backends/noxui_impl_sdl3.h>
#include <NoxUI/Core/UIViewportManager.h>

#ifdef _WIN32
// Last: its macros (near, far, min, max...) must not reach the engine's headers.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

static bool minimized = false;

/* This function runs once at startup. */
SDL_AppResult SDL_AppInit(void** appstate, int argc, char* argv[])
{
    SDL_SetAppMetadata("Nox Engine", "1.0", "com.example.renderer-clear");

#ifdef _WIN32
    // A dedicated server (--server) or a command (--import) of a distribution build, which is a windowed (no console) program: its log and console go to the
    // console it was started from, else a new one -- before the log opens its console output.
    for (int index = 1; index < argc; ++index)
    {
        if ((std::string_view(argv[index]) == "--server" || std::string_view(argv[index]).starts_with("--import")) && !GetConsoleWindow())
        {
            // Output that goes to a file or another program (a script reads it) stays there.
            const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
            const DWORD kind = output && output != INVALID_HANDLE_VALUE ? GetFileType(output) : FILE_TYPE_UNKNOWN;
            if (kind == FILE_TYPE_DISK || kind == FILE_TYPE_PIPE)
                break;
            if (!AttachConsole(ATTACH_PARENT_PROCESS))
                AllocConsole();
            FILE* stream = nullptr;
            freopen_s(&stream, "CONOUT$", "w", stdout);
            freopen_s(&stream, "CONOUT$", "w", stderr);
            freopen_s(&stream, "CONIN$", "r", stdin);
            break;
        }
    }
#endif

    Nox::ApplicationCommandLineArgs args;
    args.Count = argc;
    args.Args = argv;

    // The engine folder (assets/shaders, fonts, templates: EngineFolder.h) becomes the working directory, wherever the program was
    // started from -- before the log opens, so Nox.log is always there. The start folder is kept for relative command-line paths.
    {
        std::error_code error;
        args.LaunchDirectory = std::filesystem::current_path(error);
    }
    const char* executableFolder = SDL_GetBasePath();
    const char* requestedEngineFolder = args.Value("--engine-folder");
    const Nox::EngineFolderSearch engineFolder = Nox::FindEngineFolder(requestedEngineFolder ? std::filesystem::path(requestedEngineFolder) : std::filesystem::path(),
                                                                       args.LaunchDirectory, executableFolder ? std::filesystem::path(executableFolder) : std::filesystem::path());
    if (!engineFolder.Folder.empty())
    {
        std::error_code error;
        std::filesystem::current_path(engineFolder.Folder, error);
    }

    // Each program of a multiplayer test its own log (several NoxRuntimes in one folder wrote into one Nox.log, mixed):
    // NoxServer.log, NoxListen.log, NoxClient-<name>.log (--name; else the process id); Nox.log otherwise (the editor, a game).
    std::string logFile = "Nox.log";
    if (args.IsDedicatedServer())
        logFile = "NoxServer.log";
    else if (args.HasSwitch("--listen"))
        logFile = "NoxListen.log";
    else if (args.HasSwitch("--import") || args.HasSwitch("--import-new"))
        logFile = "NoxImport.log"; // (the editor may be open: Nox.log is its)
    else if (args.HasSwitch("--package"))
        logFile = "NoxPackage.log";
    else if (args.Value("--connect"))
    {
        std::string name;
        if (const char* playerName = args.Value("--name"))
            for (const char* c = playerName; *c && name.size() < 32; ++c)
                if (std::isalnum(static_cast<unsigned char>(*c)) || *c == '-' || *c == '_')
                    name += *c;
#ifdef _WIN32
        if (name.empty())
            name = std::to_string(GetCurrentProcessId());
#else
        if (name.empty())
            name = std::to_string(getpid());
#endif
        logFile = "NoxClient-" + name + ".log";
    }
    Nox::Log::Init(logFile); // todo: make it disalable when shipping
    if (!engineFolder.Folder.empty())
        NOX_CORE_INFO("Engine folder: {} ({})", engineFolder.Folder.generic_string(), engineFolder.How);
    else if (args.IsDedicatedServer())
        NOX_CORE_INFO("Engine folder: none found -- a dedicated server reads none (working in {})", args.LaunchDirectory.generic_string());
    else
    {
        std::string looked;
        for (const std::filesystem::path& folder : engineFolder.Looked)
            looked += "\n  " + folder.generic_string();
        NOX_CORE_ERROR("Engine folder not found: no assets/shaders in{}\nStart the program from its folder, or pass --engine-folder=<the folder "
                       "that holds assets/>.", looked);
    }

    // Node-graph domains register their node types once, here, regardless of editor vs. future standalone
    // runtime (NodeTypeRegistry has no de-duplication, so this must run exactly once).
    Nox::RegisterAnimationGraphNodeTypes();
    Nox::RegisterAudioGraphNodeTypes();
    Nox::RegisterMaterialGraphNodeTypes();

    if (const std::optional<int> exitCode = Nox::RunCommand(args))
        return *exitCode == 0 ? SDL_APP_SUCCESS : SDL_APP_FAILURE;

    auto applicationState = new Nox::AppState();
    applicationState->app = Nox::CreateApplication(args);
    Nox::Log::OpenPlayerLog({}); // (nothing when the game opened its own)
    *appstate = applicationState;

    return SDL_APP_CONTINUE; /* carry on with the program! */
}

namespace
{
    // The real devices' state (Nox::Input: keys, mouse buttons, motion, wheel, pads) follows every event, before the UI sees it:
    // it is what the devices ARE, not who the event went to. The UI takes the events over its widgets -- the editor's viewport is
    // one -- so recording only what the UI left over lost the right mouse button and WASD over the viewport (the editor camera
    // stood still). Before Input N4 the camera asked SDL (SDL_GetKeyboardState / SDL_GetMouseState), which the UI never filtered.
    void RecordInputDevices(const SDL_Event& e)
    {
        switch (e.type)
        {
        case SDL_EVENT_MOUSE_MOTION:
            Nox::Input::AddMouseMotion(e.motion.xrel, e.motion.yrel); // also in relative mode, where x / y stand still
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            Nox::Input::AddMouseWheel(e.wheel.y);
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            Nox::Input::OnMouseButtonEvent(e.button.button, e.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
            break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            // The key's place (scancode = Nox::Key's HID value), not the layout's letter: KeyDisplayName gives the letter.
            // (a repeat changes nothing there)
            Nox::Input::OnKeyEvent(static_cast<Nox::Key>(static_cast<int>(e.key.scancode)), e.type == SDL_EVENT_KEY_DOWN);
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            Nox::Input::OnFocusLost(); // (SDL sends key-ups for held keys too; this also lets go of mouse buttons held off-window)
            break;
        case SDL_EVENT_GAMEPAD_ADDED:
            Nox::Input::OnGamepadAdded(static_cast<uint32_t>(e.gdevice.which));
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            Nox::Input::OnGamepadRemoved(static_cast<uint32_t>(e.gdevice.which));
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
            Nox::Input::OnGamepadButtonEvent(static_cast<uint32_t>(e.gbutton.which), e.gbutton.button, e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN);
            break;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            Nox::Input::OnGamepadAxisEvent(static_cast<uint32_t>(e.gaxis.which), e.gaxis.axis, e.gaxis.value);
            break;
        default:
            break;
        }
    }
}

// A window event of the main window (not the splash's or another SDL window's: their sizes are not the swapchain's).
static bool IsMainWindowEvent(Nox::AppState& state, const SDL_Event& event)
{
    SDL_Window* mainWindow = state.app->getWindow() ? state.app->getWindow()->getHandle() : nullptr;
    return mainWindow && event.window.windowID == SDL_GetWindowID(mainWindow);
}

// While the mouse is held (the editor camera flies, a game has locked the cursor) SDL's events still carry a position, which the motion
// moves over the whole window. The UI must not follow it: its hidden cursor left the viewport, clicked other panels, and the game lost
// the mouse with it. Motion, presses and the wheel stay away from the UI meanwhile; releases go through (nothing is left pressed there).
static bool IsHeldMouseEvent(const SDL_Event& event)
{
    return (event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_WHEEL) &&
           Nox::Input::IsRelativeMouseMode();
}

/* This function runs when a new event (mouse input, keypresses, etc) occurs. */
SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* currentEvent)
{
    // SDL can call this (and SDL_AppIterate) before SDL_AppInit has returned: Windows runs a modal loop while a window is dragged
    // (the main window during the start-up screen) and SDL keeps the program iterating from inside it. Nothing exists yet then.
    auto applicationState = static_cast<Nox::AppState*>(appstate);
    if (!applicationState || !applicationState->app)
        return SDL_APP_CONTINUE;

    RecordInputDevices(*currentEvent);

    if (Nox::UILayer* uiLayer = applicationState->app->GetUILayer(); uiLayer && !IsHeldMouseEvent(*currentEvent))
    {
        // A button let go while the mouse is held: where the UI last saw the cursor, not at the event's wandering position.
        if (currentEvent->type == SDL_EVENT_MOUSE_BUTTON_UP && Nox::Input::IsRelativeMouseMode())
        {
            if (uiLayer->GetContext().OnPointerUp(static_cast<int>(currentEvent->button.button)))
                return SDL_APP_CONTINUE;
        }
        else if (NoxUI_ImplSDL3_ProcessEvent(currentEvent, uiLayer->GetContext(), uiLayer->GetViewportManager()))
            return SDL_APP_CONTINUE;
    }

    switch (currentEvent->type)
    {
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        {
            SDL_Window* mainWin = applicationState->app->getWindow() ? applicationState->app->getWindow()->getHandle() : nullptr;
            if (!mainWin || currentEvent->window.windowID != SDL_GetWindowID(mainWin))
                return SDL_APP_CONTINUE;
            [[fallthrough]];
        }
    case SDL_EVENT_QUIT:
        {
            // A quit from outside the program (close button, Alt+F4): the layers may keep it running (unsaved changes to ask about).
            if (!Nox::Application::s_QuitConfirmed)
            {
                Nox::WindowClosedEvent closeEvent;
                applicationState->app->RaiseEvent(closeEvent);
                if (closeEvent.Handled)
                    return SDL_APP_CONTINUE;
            }
            return SDL_APP_SUCCESS; /* end the program, reporting success to the OS. */
        }
    case SDL_EVENT_WINDOW_RESIZED:
        {
            if (!applicationState->app->GetRenderer())
                return SDL_APP_CONTINUE;
            if (!IsMainWindowEvent(*applicationState, *currentEvent))
                return SDL_APP_CONTINUE;
            applicationState->app->GetRenderer()->resizeWindow();

            int width, height;
            applicationState->app->getWindow()->getSizeInPixels(width, height);

            Nox::WindowResizeEvent event(width, height); //maybe uint32_t in the future cast ?
            applicationState->app->RaiseEvent(event);

            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: /* framebuffer resize swapchain */
        {
            if (!applicationState->app->GetRenderer())
                return SDL_APP_CONTINUE;
            if (!IsMainWindowEvent(*applicationState, *currentEvent))
                return SDL_APP_CONTINUE;
            applicationState->app->GetRenderer()->resizeWindow();

            int width, height;
            applicationState->app->getWindow()->getSizeInPixels(width, height);

            Nox::WindowResizeEvent event(width, height); //maybe uint32_t in the future cast ?
            applicationState->app->RaiseEvent(event);

            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_WINDOW_MINIMIZED:
        {
            if (IsMainWindowEvent(*applicationState, *currentEvent))
                minimized = true;
            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_WINDOW_RESTORED:
        {
            if (IsMainWindowEvent(*applicationState, *currentEvent))
                minimized = false;
            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_MOUSE_MOTION:
        {
            SDL_MouseMotionEvent motion = currentEvent->motion;

            Nox::MouseMovedEvent event(static_cast<double>(motion.x), static_cast<double>(motion.y));
            applicationState->app->RaiseEvent(event);

            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_MOUSE_WHEEL:
        {
            Nox::MouseScrolledEvent event(currentEvent->wheel.x, currentEvent->wheel.y);
            applicationState->app->RaiseEvent(event);

            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        {
            Uint8 sdlButton = currentEvent->button.button;

            Nox::MouseButtonPressedEvent event(sdlButton);
            applicationState->app->RaiseEvent(event);

            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_MOUSE_BUTTON_UP:
        {
            Uint8 sdlButton = currentEvent->button.button;

            Nox::MouseButtonReleasedEvent event(sdlButton);
            applicationState->app->RaiseEvent(event);

            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_KEY_DOWN:
        {
            // Keys are the layers' (the editor's shortcuts skip text fields; the runtime quits on Esc): handled here, before them,
            // F froze the culling view and Esc quit the editor while a name was typed or an entity framed.
            const int scan = static_cast<int>(currentEvent->key.scancode);
            bool repeat = (currentEvent->key.repeat != 0);

            Nox::KeyPressedEvent event(scan, repeat, currentEvent->key.mod);
            applicationState->app->RaiseEvent(event);

            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_KEY_UP:
        {
            const int scan = static_cast<int>(currentEvent->key.scancode);
            Nox::KeyReleasedEvent event(scan);
            applicationState->app->RaiseEvent(event);
            return SDL_APP_CONTINUE;
        }
    // (focus and gamepads: recorded by RecordInputDevices above)
    case SDL_EVENT_TEXT_INPUT:
        {
            if (currentEvent->text.text)
            {
                Nox::TextInputEvent event(currentEvent->text.text);
                applicationState->app->RaiseEvent(event);
            }
            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_DROP_FILE:
        {
            if (currentEvent->drop.data)
            {
                Nox::ExternalFileDropEvent event(currentEvent->drop.data);
                applicationState->app->RaiseEvent(event);
            }
            return SDL_APP_CONTINUE;
        }
    }

    return SDL_APP_CONTINUE; /* carry on with the program! */
}

/* This function runs once per frame, and is the heart of the program. */
SDL_AppResult SDL_AppIterate(void* appstate)
{
    auto applicationState = static_cast<Nox::AppState*>(appstate);
    if (!applicationState || !applicationState->app)
        return SDL_APP_CONTINUE; // still in SDL_AppInit (see SDL_AppEvent)

    if (minimized)
    {
        applicationState->app->ForgetFrameGap(); // (no frames while minimized: not a hitch)
        SDL_Delay(10);
        return SDL_APP_CONTINUE;
    }

    // Not again from inside a frame: a window dragged while a frame pumps events (a file dialog, a progress window) makes SDL
    // iterate from the modal loop.
    static bool s_Iterating = false;
    if (s_Iterating)
        return SDL_APP_CONTINUE;
    s_Iterating = true;
    applicationState->app->Run(*applicationState);
    s_Iterating = false;

    return SDL_APP_CONTINUE; /* carry on with the program! */
}

/* This function runs once at shutdown. */
void SDL_AppQuit(void* appstate, SDL_AppResult result)
{
    /* SDL will clean up the window for us. */

    if (!appstate)
        return;

    auto applicationState = static_cast<Nox::AppState*>(appstate);

    if (applicationState->app)
    {
        delete applicationState->app;
        applicationState->app = nullptr; // prevents double delete ????
    }

    delete applicationState;
}

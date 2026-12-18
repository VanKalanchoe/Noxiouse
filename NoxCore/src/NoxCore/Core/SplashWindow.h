#pragma once
#include <string>

struct SDL_Window;

namespace Nox
{
    // The splash (Unreal's FSplashScreen / the window Unreal shows while the engine starts): a small borderless window in the middle of
    // the screen, drawn on the CPU into SDL's window surface -- no GPU, no font or image file -- from the moment the program starts until
    // the main window can show the start-up screen (Renderer::initRenderer, right before the swapchain). It covers what drew nothing
    // before: the graphics device (Streamline / NGX, Vulkan or D3D12: ~3.6 s on the user's machine). Same font, layout and colours as
    // the start-up screen (StartupScreenLayout), so one hands over to the other. Main thread only. --nosplash turns it off (the
    // editor's multiplayer Play passes it to its players' windows).
    class SplashWindow
    {
    public:
        // `program`: the line under the title ("Starting NoxEditor"); `detail`: the line under that (what is starting). `over`: a window
        // to stand in front of, centred on its display (NoxEditor opening another project: in front of the editor); none: the primary
        // display.
        SplashWindow(const std::string& program, const std::string& detail, SDL_Window* over = nullptr);
        ~SplashWindow();

        SplashWindow(const SplashWindow&) = delete;
        SplashWindow& operator=(const SplashWindow&) = delete;

        bool IsShown() const { return m_Window != nullptr; }
        // What is starting now, under the program's line, drawn now ("The graphics device (Vulkan)").
        void SetDetail(const std::string& detail);
        // Both lines, drawn now ("Reading the assets", "The asset registry ...").
        void SetStep(const std::string& step, const std::string& detail);

    private:
        void Draw();

        SDL_Window* m_Window = nullptr;
        std::string m_Step;
        std::string m_Detail;
        unsigned m_Scale = 2;
    };
}

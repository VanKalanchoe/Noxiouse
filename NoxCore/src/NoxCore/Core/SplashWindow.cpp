#include "SplashWindow.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include <SDL3/SDL.h>

#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/Version.h"
#include "NoxCore/Renderer/StartupScreenLayout.h"

namespace Nox
{
    SplashWindow::SplashWindow(const std::string& program, const std::string& detail, SDL_Window* over) : m_Step(program), m_Detail(detail)
    {
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
        {
            NOX_CORE_WARN("Splash: SDL video did not start ({}): no splash", SDL_GetError());
            return;
        }
        // 600 x 340 at 100 % display scale; a font pixel is 2 window pixels there (the start-up screen's size), more on high-DPI screens.
        SDL_DisplayID display = over ? SDL_GetDisplayForWindow(over) : 0;
        if (display == 0)
            display = SDL_GetPrimaryDisplay();
        const float displayScale = std::clamp(SDL_GetDisplayContentScale(display), 1.0f, 4.0f);
        m_Scale = static_cast<unsigned>(std::lround(2.0f * displayScale));
        const int width = static_cast<int>(600.0f * displayScale);
        const int height = static_cast<int>(340.0f * displayScale);
        // Not resizable, no border, centred (SDL places a new window in the middle of the primary display).
        m_Window = SDL_CreateWindow("Nox", width, height, SDL_WINDOW_BORDERLESS);
        if (!m_Window)
        {
            NOX_CORE_WARN("Splash: the window could not be made ({}): no splash", SDL_GetError());
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return;
        }
        SDL_SetWindowPosition(m_Window, SDL_WINDOWPOS_CENTERED_DISPLAY(display), SDL_WINDOWPOS_CENTERED_DISPLAY(display));
        if (over)
        {
            // Owned by that window: it stays in front of it (a click on the editor while the project opens does not hide it).
            SDL_SetWindowParent(m_Window, over);
            SDL_RaiseWindow(m_Window);
        }
        Draw();
    }

    SplashWindow::~SplashWindow()
    {
        if (!m_Window)
            return;
        SDL_DestroyWindow(m_Window);
        m_Window = nullptr;
        SDL_QuitSubSystem(SDL_INIT_VIDEO); // (one reference of the main window's; video stays up)
    }

    void SplashWindow::SetDetail(const std::string& detail)
    {
        m_Detail = detail;
        Draw();
    }

    void SplashWindow::SetStep(const std::string& step, const std::string& detail)
    {
        m_Step = step;
        m_Detail = detail;
        Draw();
    }

    void SplashWindow::Draw()
    {
        if (!m_Window)
            return;
        SDL_Surface* surface = SDL_GetWindowSurface(m_Window);
        if (!surface)
            return;
        StartupScreenState state;
        state.Step = m_Step;
        state.Detail = m_Detail;
        state.Current = std::string("Version ") + kEngineVersion;
        for (const StartupScreenRect& rect : LayoutStartupScreen(static_cast<uint32_t>(surface->w), static_cast<uint32_t>(surface->h), m_Scale, state))
        {
            const auto& rgb = kStartupScreenColors[static_cast<size_t>(rect.Color)];
            const SDL_Rect area{ rect.X, rect.Y, static_cast<int>(rect.Width), static_cast<int>(rect.Height) };
            SDL_FillSurfaceRect(surface, &area, SDL_MapSurfaceRGB(surface, rgb[0], rgb[1], rgb[2]));
        }
        // An accent strip along the bottom edge (the start-up screen's bar colour): the splash is a window of its own, not a hole.
        const auto& accent = kStartupScreenColors[static_cast<size_t>(StartupScreenColor::BarFill)];
        const SDL_Rect strip{ 0, surface->h - static_cast<int>(2 * m_Scale), surface->w, static_cast<int>(2 * m_Scale) };
        SDL_FillSurfaceRect(surface, &strip, SDL_MapSurfaceRGB(surface, accent[0], accent[1], accent[2]));
        SDL_UpdateWindowSurface(m_Window);
        // The OS shows (and on some systems maps) the window once its events are handled; they stay queued for the frame loop, which
        // only acts on the main window's.
        SDL_PumpEvents();
    }
}

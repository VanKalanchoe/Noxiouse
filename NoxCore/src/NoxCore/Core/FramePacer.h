#pragma once
// When the next frame starts while the display is waited for (VSync). Left alone, frames run in bursts: the swapchain takes some at once and
// then blocks, so two frames start 2 ms apart and the next one 9 ms later although the screen shows them 5.6 ms apart -- everything that
// moves by the time between frames jerks (a 180 Hz display, measured 2026-12-23), and each frame waits finished in the queue. Started one
// refresh apart instead, the steps are even and the input newer. Plain arithmetic, tested offline; Application::Run sleeps until the answer.

#include <algorithm>

namespace Nox
{
    class FramePacer
    {
    public:
        // now: the time the frame's work ended; refresh: the display's seconds per frame (0: not paced); displayWait: how long this frame
        // waited for the swapchain. All in seconds. Returns when the next frame starts (now, or later).
        double NextStart(double now, double refresh, double displayWait)
        {
            if (refresh <= 0.0)
            {
                m_Next = 0.0;
                return now;
            }
            m_Next += refresh;
            // It waited: ahead of the display. A little later from here on, until the queue in front of the display is no longer full.
            if (displayWait > refresh * 0.02)
                m_Next += std::min(displayWait, refresh * 0.25);
            // Behind (a slow frame, or the first): from now on. (Nothing is caught up: frames in a hurry would be the burst again.)
            if (m_Next < now)
                m_Next = now;
            else if (m_Next > now + 2.0 * refresh) // (another display)
                m_Next = now + refresh;
            return m_Next;
        }

    private:
        double m_Next = 0.0;
    };
}

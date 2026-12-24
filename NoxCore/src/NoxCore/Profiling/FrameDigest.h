#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace Nox
{
    struct ProfileCapture;

    // What a recorded stretch of frames (Profiler::SaveTimeline's .noxprof) says about smoothness: averages hide a pass that runs in every
    // fourth frame, so this names the slow frames and what each did that an ordinary frame does not. Pure (tested in NoxToolsTest); used by
    // the MCP tool "profile" and the console command stats.Profile.
    struct FrameDigest
    {
        struct Scope
        {
            std::string Name;
            bool Gpu = false;
            uint32_t Frames = 0;       // the frames it ran in
            double AverageMs = 0.0;    // in those frames
            double MaxMs = 0.0;
            double PerFrameMs = 0.0;   // over all frames
        };

        // A scope that took longer in a slow frame than it does in the median frame (not run: 0).
        struct Extra
        {
            std::string Name;
            bool Gpu = false;
            bool Wait = false; // the main thread waiting (for the GPU, the display)
            double Ms = 0.0;
            double UsualMs = 0.0;
        };

        struct SlowFrame
        {
            uint64_t Number = 0;
            double Seconds = 0.0; // since the recording's first frame
            double WallMs = 0.0;
            double CpuMs = 0.0;
            double GpuMs = -1.0;
            std::vector<Extra> Extras; // the largest first
        };

        uint32_t Frames = 0;
        double Seconds = 0.0;
        double AverageMs = 0.0, MedianMs = 0.0, P95Ms = 0.0, P99Ms = 0.0, MaxMs = 0.0;
        double CpuAverageMs = 0.0, GpuAverageMs = 0.0;
        // Frames the eye notices: at least 1.5 times the median and 3 ms above it.
        uint32_t Stutters = 0;
        std::vector<SlowFrame> Slowest;
        std::vector<Scope> Scopes; // GPU passes, then the main thread's leaf scopes and the workers' tasks; the most time per frame first
    };

    FrameDigest DigestFrames(const ProfileCapture& capture, uint32_t slowFrames = 12, uint32_t extrasPerFrame = 6);
    std::string FormatFrameDigest(const FrameDigest& digest, uint32_t scopes = 40);
}

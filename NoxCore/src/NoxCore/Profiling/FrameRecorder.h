#pragma once
#include <filesystem>
#include <functional>
#include <string>

#include "FrameDigest.h"

namespace Nox
{
    class Renderer;

    // Records every frame for a while and says what made the slow ones slow, without the editor's Profiler window: the MCP tool "profile"
    // and the console command stats.Profile. Main thread; StatsOverlayLayer calls Update once a frame.
    //  - <folder>/profile-<date>-<time>.noxprof: the frames, for the editor's Profiler window (Load) or Profiler::LoadCapture.
    //  - the same name .txt: the digest (FormatFrameDigest) and the last frame's render graph, pass by pass; .dot: that graph for Graphviz.
    class FrameRecorder
    {
    public:
        static constexpr double MaxSeconds = 45.0;

        struct Result
        {
            std::string Error; // empty: it worked
            std::filesystem::path Capture, Report, Graph;
            FrameDigest Digest;
            std::string Text; // what is in the report file
        };

        static FrameRecorder& Get();

        // False (with why) when the build has no profiler data or a recording already runs. `done` comes from Update.
        bool Begin(Renderer& renderer, double seconds, const std::filesystem::path& folder, std::function<void(const Result&)> done, std::string& error);
        bool IsRecording() const { return m_Renderer != nullptr; }
        void Update();

    private:
        FrameRecorder() = default;
        void Finish();

        Renderer* m_Renderer = nullptr;
        double m_Seconds = 0.0, m_Start = 0.0;
        int m_FramesAfter = -1; // the last frames' GPU times are still on their way
        std::filesystem::path m_Folder;
        std::function<void(const Result&)> m_Done;
    };
}

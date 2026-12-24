#include "FrameDigest.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <unordered_map>

#include "Profiler.h"

namespace Nox
{
    namespace
    {
        constexpr double NanosecondsPerMs = 1.0e6;

        double Percentile(const std::vector<double>& sorted, double part)
        {
            return sorted.empty() ? 0.0 : sorted[std::min(sorted.size() - 1, static_cast<size_t>(part * static_cast<double>(sorted.size())))];
        }
    }

    FrameDigest DigestFrames(const ProfileCapture& capture, uint32_t slowFrames, uint32_t extrasPerFrame)
    {
        FrameDigest digest;
        const size_t count = capture.Frames.size();
        digest.Frames = static_cast<uint32_t>(count);
        if (count == 0)
            return digest;

        // Milliseconds of every scope in every frame, itself without what ran inside it (a scope around the slow one is not the cause).
        // Key: the scope id, GPU scopes and CPU scopes apart.
        struct Row
        {
            uint32_t ScopeId = 0;
            bool Gpu = false;
            std::vector<float> Ms;
        };
        std::vector<Row> rows;
        std::unordered_map<uint64_t, size_t> rowOf;
        std::vector<double> wall(count);
        double cpu = 0.0, gpu = 0.0;
        uint32_t gpuFrames = 0;
        for (size_t index = 0; index < count; ++index)
        {
            const TimelineFrame& frame = capture.Frames[index];
            wall[index] = static_cast<double>(frame.EndNs - frame.StartNs) / NanosecondsPerMs;
            digest.AverageMs += wall[index];
            cpu += frame.CpuMs;
            if (frame.GpuMs >= 0.0)
            {
                gpu += frame.GpuMs;
                ++gpuFrames;
            }
            for (const bool onGpu : { true, false })
            {
                // By lane, start and depth: a scope's parent is the last one before it that is one level up.
                std::vector<TimelineScope> scopes = onGpu ? frame.Gpu : frame.Cpu;
                std::sort(scopes.begin(), scopes.end(), [](const TimelineScope& a, const TimelineScope& b)
                {
                    return a.Lane != b.Lane ? a.Lane < b.Lane : a.StartNs != b.StartNs ? a.StartNs < b.StartNs : a.Depth < b.Depth;
                });
                std::vector<double> own(scopes.size());
                std::vector<size_t> open;
                for (size_t i = 0; i < scopes.size(); ++i)
                {
                    const TimelineScope& scope = scopes[i];
                    own[i] = static_cast<double>(scope.EndNs - scope.StartNs) / NanosecondsPerMs;
                    while (!open.empty() && (scopes[open.back()].Lane != scope.Lane || scopes[open.back()].Depth >= scope.Depth || scopes[open.back()].EndNs < scope.EndNs))
                        open.pop_back();
                    if (!open.empty())
                        own[open.back()] -= own[i];
                    open.push_back(i);
                }
                for (size_t i = 0; i < scopes.size(); ++i)
                {
                    const uint64_t key = (static_cast<uint64_t>(onGpu) << 32) | scopes[i].ScopeId;
                    const auto [entry, added] = rowOf.try_emplace(key, rows.size());
                    if (added)
                        rows.push_back({ scopes[i].ScopeId, onGpu, std::vector<float>(count, -1.0f) });
                    float& ms = rows[entry->second].Ms[index];
                    ms = std::max(ms, 0.0f) + static_cast<float>(std::max(own[i], 0.0));
                }
            }
        }
        const auto nameOf = [&](uint32_t scopeId) { return scopeId < capture.Scopes.size() ? capture.Scopes[scopeId].Name : std::format("scope {}", scopeId); };
        const auto isWait = [&](const Row& row) { return !row.Gpu && row.ScopeId < capture.Scopes.size() && capture.Scopes[row.ScopeId].IsWait; };

        digest.AverageMs /= static_cast<double>(count);
        digest.CpuAverageMs = cpu / static_cast<double>(count);
        digest.GpuAverageMs = gpuFrames > 0 ? gpu / gpuFrames : -1.0;
        digest.Seconds = static_cast<double>(capture.Frames.back().EndNs - capture.Frames.front().StartNs) / (NanosecondsPerMs * 1000.0);
        std::vector<double> sorted = wall;
        std::sort(sorted.begin(), sorted.end());
        digest.MedianMs = Percentile(sorted, 0.5);
        digest.P95Ms = Percentile(sorted, 0.95);
        digest.P99Ms = Percentile(sorted, 0.99);
        digest.MaxMs = sorted.back();
        for (const double ms : wall)
            digest.Stutters += ms >= digest.MedianMs * 1.5 && ms >= digest.MedianMs + 3.0 ? 1u : 0u;

        std::vector<double> usual(rows.size());
        for (size_t row = 0; row < rows.size(); ++row)
        {
            FrameDigest::Scope scope{ nameOf(rows[row].ScopeId), rows[row].Gpu };
            std::vector<double> values(count);
            double total = 0.0;
            for (size_t index = 0; index < count; ++index)
            {
                const double ms = rows[row].Ms[index];
                values[index] = std::max(ms, 0.0);
                if (ms < 0.0)
                    continue;
                ++scope.Frames;
                total += ms;
                scope.MaxMs = std::max(scope.MaxMs, ms);
            }
            std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(count / 2), values.end());
            usual[row] = values[count / 2];
            scope.AverageMs = scope.Frames > 0 ? total / scope.Frames : 0.0;
            scope.PerFrameMs = total / static_cast<double>(count);
            if (!isWait(rows[row]))
                digest.Scopes.push_back(std::move(scope));
        }
        std::stable_sort(digest.Scopes.begin(), digest.Scopes.end(), [](const FrameDigest::Scope& a, const FrameDigest::Scope& b)
        {
            return a.Gpu != b.Gpu ? a.Gpu : a.PerFrameMs > b.PerFrameMs;
        });

        std::vector<size_t> order(count);
        for (size_t index = 0; index < count; ++index)
            order[index] = index;
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return wall[a] > wall[b]; });
        order.resize(std::min<size_t>(order.size(), slowFrames));
        for (const size_t index : order)
        {
            const TimelineFrame& frame = capture.Frames[index];
            FrameDigest::SlowFrame slow{ frame.Number, static_cast<double>(frame.StartNs - capture.Frames.front().StartNs) / (NanosecondsPerMs * 1000.0),
                                         wall[index], frame.CpuMs, frame.GpuMs, {} };
            for (size_t row = 0; row < rows.size(); ++row)
            {
                const double ms = std::max(rows[row].Ms[index], 0.0f);
                if (ms - usual[row] >= 0.25)
                    slow.Extras.push_back({ nameOf(rows[row].ScopeId) + (isWait(rows[row]) ? " (waiting)" : ""), rows[row].Gpu, isWait(rows[row]), ms, usual[row] });
            }
            std::stable_sort(slow.Extras.begin(), slow.Extras.end(), [](const FrameDigest::Extra& a, const FrameDigest::Extra& b)
            {
                // (Waiting is what the slow part made the main thread do, not the slow part.)
                return a.Wait != b.Wait ? b.Wait : a.Ms - a.UsualMs > b.Ms - b.UsualMs;
            });
            slow.Extras.resize(std::min<size_t>(slow.Extras.size(), extrasPerFrame));
            digest.Slowest.push_back(std::move(slow));
        }
        return digest;
    }

    std::string FormatFrameDigest(const FrameDigest& digest, uint32_t scopes)
    {
        std::string text;
        auto out = std::back_inserter(text);
        std::format_to(out, "{} frames in {:.2f} s: average {:.2f} ms ({:.0f} fps), median {:.2f}, 95% under {:.2f}, 99% under {:.2f}, longest {:.2f}\n", digest.Frames,
                       digest.Seconds, digest.AverageMs, digest.AverageMs > 0.0 ? 1000.0 / digest.AverageMs : 0.0, digest.MedianMs, digest.P95Ms, digest.P99Ms, digest.MaxMs);
        std::format_to(out, "CPU {:.2f} ms, GPU {:.2f} ms; {} stutters (1.5 times the median and more)\n", digest.CpuAverageMs, digest.GpuAverageMs, digest.Stutters);
        text += "\nSlowest frames, and what took longer in them than usual\n";
        for (const FrameDigest::SlowFrame& frame : digest.Slowest)
        {
            std::format_to(out, "  {:7.3f} s  {:6.2f} ms (CPU {:.2f}, GPU {:.2f}):", frame.Seconds, frame.WallMs, frame.CpuMs, frame.GpuMs);
            for (const FrameDigest::Extra& extra : frame.Extras)
                std::format_to(out, " {}{} {:.2f} ({:.2f});", extra.Gpu ? "GPU " : "", extra.Name, extra.Ms, extra.UsualMs);
            text += '\n';
        }
        for (const bool gpu : { true, false })
        {
            std::format_to(out, "\n{:<52} {:>7} {:>9} {:>9} {:>9}\n", gpu ? "GPU passes (own time, ms)" : "CPU scopes (own time, ms)", "frames", "when run", "longest", "per frame");
            uint32_t listed = 0;
            for (const FrameDigest::Scope& scope : digest.Scopes)
                if (scope.Gpu == gpu && listed++ < scopes)
                    std::format_to(out, "  {:<50} {:>7} {:>9.2f} {:>9.2f} {:>9.2f}\n", scope.Name, scope.Frames, scope.AverageMs, scope.MaxMs, scope.PerFrameMs);
        }
        return text;
    }
}

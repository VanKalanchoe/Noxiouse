#include "StatsReport.h"

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <SDL3/SDL_cpuinfo.h>
#include <SDL3/SDL_time.h>

#include "NoxCore/Audio/AudioEngine.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Renderer/Renderer.h"
#include "Profiler.h"

#if !defined(NOX_BUILD_CONFIG)
    #define NOX_BUILD_CONFIG "Unknown"
#endif

namespace Nox
{
    namespace
    {
        constexpr double BytesPerMegabyte = 1024.0 * 1024.0;
        constexpr size_t DepthIndent = 2;
        constexpr size_t ValueWidth = 9;

        // Per second, short: 12.34M, 1.25B.
        std::string FormatRate(double perSecond)
        {
            if (perSecond >= 1e12)
                return std::format("{:.2f}T", perSecond / 1e12);
            if (perSecond >= 1e9)
                return std::format("{:.2f}B", perSecond / 1e9);
            if (perSecond >= 1e6)
                return std::format("{:.2f}M", perSecond / 1e6);
            if (perSecond >= 1e3)
                return std::format("{:.2f}K", perSecond / 1e3);
            return std::format("{:.0f}", perSecond);
        }

        double ToMegabytes(uint64_t bytes)
        {
            return static_cast<double>(bytes) / BytesPerMegabyte;
        }

        std::string_view UpscaleModeName(nri::UpscalerMode mode, bool metalFX)
        {
            if (mode == NRI_UPSCALER_MODE_DLAA)
                return metalFX ? "Native AA" : "DLAA";
            constexpr std::array<std::string_view, 6> Names = { "Off", "DLAA", "Quality", "Balanced", "Performance", "UltraPerformance" };
            const size_t index = static_cast<size_t>(mode);
            return index < Names.size() ? Names[index] : "Unknown";
        }

        const char* OnOff(bool value)
        {
            return value ? "ON" : "OFF";
        }

        std::string_view DenoiserName(uint8_t denoiser)
        {
            // Nox::NRDDiffuseDenoiser and Nox::NRDReflectionDenoiser share these values.
            constexpr std::array<std::string_view, 3> Names = { "Off", "NRD REBLUR", "NRD RELAX" };
            return denoiser < Names.size() ? Names[denoiser] : "Unknown";
        }

        template <typename... Args>
        void AppendSetting(std::string& out, std::format_string<Args...> format, Args&&... args)
        {
            out += "  ";
            std::format_to(std::back_inserter(out), format, std::forward<Args>(args)...);
            out += '\n';
        }

        // Only the settings that are active for the current pipeline, mirroring the editor's Settings panel.
        void AppendRendererSettings(std::string& out, Renderer& renderer)
        {
            const bool upscalerActive = renderer.isUpscalerActive();
            const bool upscalerDenoiser = renderer.isUpscalerDenoiserActive();
            const bool nrdAvailable = renderer.isNRDAvailable();
            const char* upscalerName = renderer.getUpscalerName();
            const char* denoiserShortName = renderer.getUpscalerDenoiserShortName();

            out += "Renderer\n";
            if (upscalerActive)
            {
                AppendSetting(out, "{}: {}{} | {} {}", upscalerName,
                              UpscaleModeName(renderer.getUpscaleMode(), renderer.isUsingMetalFX()),
                              renderer.getUpscaleModel() == NRI_UPSCALER_MODEL_FAST ? " (fast model)" : "",
                              renderer.getUpscalerDenoiserToggleName(), OnOff(upscalerDenoiser));
            }
            else if (renderer.isDLSSSupported())
            {
                AppendSetting(out, "{}: OFF", upscalerName);
            }
            else
            {
                AppendSetting(out, "Upscaler: Unavailable");
            }

            if (renderer.isPathTracingEnabled())
            {
                AppendSetting(out, "Pipeline: Path Tracing | accumulation {}", OnOff(renderer.isPathTracingAccumulation()));
                if (renderer.getReSTIRPTEnabled())
                {
                    AppendSetting(out, "ReSTIR PT: ON | initial samples {} | max bounces {} | NEE light samples {} | temporal {}",
                                  renderer.getReSTIRPTNumInitialSamples(), renderer.getReSTIRPTMaxBounceDepth(),
                                  renderer.getReSTIRPTNumNeeSamples(), OnOff(renderer.getReSTIRPTTemporalEnabled()));
                }
                else
                {
                    AppendSetting(out, "ReSTIR PT: OFF");
                }

                if (renderer.getPathTracerUsesRTXDI())
                {
                    AppendSetting(out, "ReSTIR DI/GI with path tracer: ON | direct {} | diffuse GI {}",
                                  renderer.getDirectLightingMode() == 1 ? "ReSTIR DI" : "Path Tracer NEE",
                                  renderer.getDiffuseGIMode() == 2 ? "ReSTIR GI" : "Off");
                }
                else
                {
                    AppendSetting(out, "ReSTIR DI/GI with path tracer: OFF");
                }

                AppendSetting(out, "Denoiser: {}", upscalerDenoiser ? std::string_view(denoiserShortName)
                                                                    : (nrdAvailable ? DenoiserName(static_cast<uint8_t>(renderer.getNRDPTDenoiser())) : std::string_view("Off")));
            }
            else if (renderer.getRayTracingEnabled())
            {
                AppendSetting(out, "Pipeline: Hybrid Ray Tracing");

                if (renderer.getRayTracingShadows())
                {
                    if (nrdAvailable)
                        AppendSetting(out, "RT shadows: ON | NRD SIGMA {}", OnOff(renderer.getNRDShadowsEnabled()));
                    else
                        AppendSetting(out, "RT shadows: ON");
                }
                else
                {
                    AppendSetting(out, "RT shadows: OFF");
                }

                if (renderer.getRayTracingReflections())
                {
                    AppendSetting(out, "RT reflections: ON | denoiser {}", upscalerDenoiser ? std::string_view(denoiserShortName)
                                                                                            : (nrdAvailable ? DenoiserName(static_cast<uint8_t>(renderer.getNRDReflectionDenoiser())) : std::string_view("Off")));
                }
                else
                {
                    AppendSetting(out, "RT reflections: OFF");
                }

                switch (renderer.getDiffuseGIMode())
                {
                case 1:
                    AppendSetting(out, "Diffuse GI: DDGI | probes {}x{}x{} | rays per probe {}", renderer.getDDGIProbeCountX(),
                                  renderer.getDDGIProbeCountY(), renderer.getDDGIProbeCountZ(), renderer.getDDGIRaysPerProbe());
                    break;
                case 3:
                    AppendSetting(out, "Diffuse GI: Screen Probes | {} px per probe | filter passes {} | max history {} | DDGI cascades {}",
                                  renderer.getScreenProbeTileSize(), renderer.getScreenProbeFilterPasses(), renderer.getScreenProbeMaxHistory(),
                                  renderer.getDDGICascadeCount());
                    break;
                case 2:
                    AppendSetting(out, "Diffuse GI: ReSTIR GI | spatial samples {} | max history {} | denoiser {}",
                                  renderer.getReSTIRGINumSpatialSamples(), renderer.getReSTIRGIMaxHistoryLength(),
                                  nrdAvailable ? DenoiserName(static_cast<uint8_t>(renderer.getNRDGIDenoiser())) : std::string_view("Off"));
                    break;
                case 4:
                    AppendSetting(out, "Diffuse GI: Raster Probe Volume ({}) | {} probes, {} captured, {} waiting | captures {} / relights {} per frame",
                                  renderer.isIrradianceVolumeAutomatic() ? "automatic" : "entity", renderer.getIrradianceProbeCount(),
                                  renderer.getIrradianceProbesCaptured(), renderer.getIrradianceProbesQueued(),
                                  renderer.getIrradianceProbesPerFrame(), renderer.getIrradianceRelightsPerFrame());
                    break;
                default:
                    AppendSetting(out, "Diffuse GI: Off (IBL ambient)");
                    break;
                }

                if (renderer.getDirectLightingMode() == 1)
                {
                    AppendSetting(out, "Direct lighting: ReSTIR DI | local light samples {} | infinite light samples {} | spatial samples {} | max history {} | ReGIR {} | denoiser {}",
                                  renderer.getReSTIRDINumLocalLightSamples(), renderer.getReSTIRDINumInfiniteLightSamples(),
                                  renderer.getReSTIRDINumSpatialSamples(), renderer.getReSTIRDIMaxHistoryLength(),
                                  OnOff(renderer.getReGIREnabled()),
                                  nrdAvailable ? DenoiserName(static_cast<uint8_t>(renderer.getNRDDIDenoiser())) : std::string_view("Off"));
                }
                else
                {
                    AppendSetting(out, "Direct lighting: Brute-force analytic loop");
                }
            }
            else
            {
                AppendSetting(out, "Pipeline: Raster");
                if (renderer.getDiffuseGIMode() == 4)
                    AppendSetting(out, "Diffuse GI: Raster Probe Volume ({}) | {} probes, {} captured, {} waiting | captures {} / relights {} per frame",
                                  renderer.isIrradianceVolumeAutomatic() ? "automatic" : "entity", renderer.getIrradianceProbeCount(),
                                  renderer.getIrradianceProbesCaptured(), renderer.getIrradianceProbesQueued(),
                                  renderer.getIrradianceProbesPerFrame(), renderer.getIrradianceRelightsPerFrame());
                else
                    AppendSetting(out, "Diffuse GI: Off (IBL ambient)");
            }

            // The sun's shadows (deferred and forward lighting, both pipelines above but the path tracer): the RT mask or the cascades.
            if (!renderer.isPathTracingEnabled())
            {
                if (renderer.getSunShadowMode() == Renderer::SunShadowMode::ShadowMaps)
                    AppendSetting(out, "Sun shadows: Shadow Maps | {} cascades of {} | {:.0f} m | {} | filter {:.1f} - {:.0f} texels | cached {} ({} drawn this frame)",
                                  renderer.getShadowCascadeCount(), renderer.getShadowMapResolution(),
                                  WorldUnits::ToMeters(renderer.getShadowDistance()),
                                  renderer.getShadowFilter() == 1 ? "PCSS" : "PCF", renderer.getShadowFilterTexels(),
                                  renderer.getShadowMaxFilterTexels(), OnOff(renderer.getShadowCascadeCaching()),
                                  renderer.getShadowCascadesDrawn());
                else
                    AppendSetting(out, "Sun shadows: Ray Traced{}", renderer.getRayTracingEnabled() && renderer.getRayTracingShadows() ? "" : " (off: Ray Tracing Shadows is off)");
                if (const Renderer::SceneChange& change = renderer.getLastSceneChange(); change.Count > 0)
                    AppendSetting(out, "Last scene change: {} frames ago | {} regions | first at {:.2f}, {:.2f}, {:.2f} m, radius {:.2f} m", change.FramesAgo, change.Count,
                                  WorldUnits::ToMeters(change.Position.x), WorldUnits::ToMeters(change.Position.y), WorldUnits::ToMeters(change.Position.z),
                                  WorldUnits::ToMeters(change.Radius));
                if (renderer.getLocalShadowMode() == Renderer::LocalShadowMode::ShadowMaps)
                    AppendSetting(out, "Local light shadows: Shadow Maps | {} lights, {} views, {} drawn this frame ({} of them only where something moved) | at most {} lights | atlas {} | max tile {}",
                                  renderer.getLocalShadowLightCount(), renderer.getLocalShadowViewCount(), renderer.getLocalShadowViewsDrawn(), renderer.getLocalShadowViewsMoving(), renderer.getLocalShadowMaxLights(),
                                  renderer.getLocalShadowAtlasSize(), renderer.getLocalShadowMaxResolution());
                else
                    AppendSetting(out, "Local light shadows: Ray Traced");
                // Ambient occlusion: which one runs (they are exclusive; the same radius / power).
                if (renderer.getRTAOEnabled() && renderer.getRayTracingEnabled())
                    AppendSetting(out, "Ambient occlusion: RTAO | radius {:.0f} cm", WorldUnits::ToCentimeters(renderer.getSSAORadius()));
                else if (renderer.getSSAOEnabled() && renderer.getSSAOMethod() == Renderer::SSAOMethod::GTAO)
                    AppendSetting(out, "Ambient occlusion: GTAO | {} slices x {} steps per side | radius {:.0f} cm", renderer.getGTAOSlices(),
                                  renderer.getGTAOSteps(), WorldUnits::ToCentimeters(renderer.getSSAORadius()));
                else if (renderer.getSSAOEnabled())
                    AppendSetting(out, "Ambient occlusion: SSAO | radius {:.0f} cm", WorldUnits::ToCentimeters(renderer.getSSAORadius()));
                else
                    AppendSetting(out, "Ambient occlusion: off");
                if (renderer.getSSREnabled())
                    AppendSetting(out, "Screen-space reflections: ON{} | {:.0f} m | {} iterations (Hi-Z) | roughness < {:.2f}",
                                  renderer.getRayTracingEnabled() && renderer.getRayTracingReflections() ? " (RT reflections take precedence)" : "",
                                  WorldUnits::ToMeters(renderer.getSSRMaxDistance()), renderer.getSSRMaxSteps(), renderer.getSSRMaxRoughness());
                if (renderer.getSSGIEnabled())
                    AppendSetting(out, "Screen-space GI: ON | {} rays x {} steps | {:.1f} m{}", renderer.getSSGIRays(), renderer.getSSGISteps(),
                                  WorldUnits::ToMeters(renderer.getSSGIDistance()),
                                  (renderer.getDiffuseGIMode() == 0 || renderer.getDiffuseGIMode() == 4) ? "" : " (not with this Diffuse GI mode)");
                if (renderer.getVolumetricFogEnabled())
                    AppendSetting(out, "Volumetric fog: ON | {:.0f} m | {} slices | g {:.2f}{}", WorldUnits::ToMeters(renderer.getVolumetricFogDistance()),
                                  renderer.getVolumetricFogSlices(), renderer.getVolumetricFogAnisotropy(),
                                  renderer.getVolumetricFogLocalLights() ? " | point / spot lights" : "");
                if (renderer.getReflectionProbesEnabled() && renderer.getReflectionProbeCount() > 0)
                    AppendSetting(out, "Reflection probes: {} in use", renderer.getReflectionProbeCount());
                if (renderer.getContactShadowsEnabled())
                    AppendSetting(out, "Contact shadows: ON | {:.2f} m | {} steps (on shadow-mapped lights)",
                                  WorldUnits::ToMeters(renderer.getContactShadowLength()), renderer.getContactShadowSamples());
            }

            // Post effects that cost passes (bloom, depth of field, motion blur) and the per-pixel ones.
            {
                const Renderer::PostEffectSettings& post = renderer.getPostEffects();
                if (post.Bloom || post.DepthOfField || post.MotionBlur || post.Sharpen > 0.0f || post.Vignette > 0.0f || post.FilmGrain > 0.0f ||
                    post.ChromaticAberration > 0.0f || !post.LutPath.empty())
                    AppendSetting(out, "Post effects:{}{}{}{}{}{}{}{}", post.Bloom ? " bloom" : "", post.Bloom && post.LensFlares > 0.0f ? " flares" : "",
                                  post.DepthOfField ? " DOF" : "", post.MotionBlur ? " motion-blur" : "", post.Sharpen > 0.0f ? " CAS" : "",
                                  post.Vignette > 0.0f ? " vignette" : "", post.FilmGrain > 0.0f ? " grain" : "", !post.LutPath.empty() ? " LUT" : "");
            }

            // Debug views replace the lit output and change what runs, so a report taken with one is not comparable.
            if (renderer.getDebugMode() != 0)
                AppendSetting(out, "Debug view: {} (not a normal lit frame)", renderer.getDebugMode());
        }

        size_t NameColumnWidth(const std::vector<ProfileScopeStats>& scopes, size_t minimum)
        {
            size_t width = minimum;
            for (const ProfileScopeStats& scope : scopes)
                width = std::max(width, scope.Depth * DepthIndent + std::string_view(scope.Name).size());
            return width + 2;
        }

        void AppendTimingHeader(std::string& out, std::string_view title, size_t nameWidth)
        {
            std::format_to(std::back_inserter(out), "{:<{}}{:>{}}{:>{}}{:>{}}{:>{}}{:>{}}\n", title, nameWidth,
                           "last", ValueWidth, "avg", ValueWidth, "min", ValueWidth, "max", ValueWidth, "peak", ValueWidth);
        }

        void AppendTimingRow(std::string& out, std::string_view name, uint32_t depth, const ProfileTiming& timing, size_t nameWidth)
        {
            const size_t indent = depth * DepthIndent;
            std::format_to(std::back_inserter(out), "{:{}}{:<{}}{:>{}.2f}{:>{}.2f}{:>{}.2f}{:>{}.2f}{:>{}.2f}\n", "", indent, name, nameWidth - indent,
                           timing.Last, ValueWidth, timing.Avg, ValueWidth, timing.Min, ValueWidth, timing.Max, ValueWidth, timing.Peak, ValueWidth);
        }

        void AppendScopeTable(std::string& out, std::string_view title, const std::vector<ProfileScopeStats>& scopes)
        {
            const size_t nameWidth = NameColumnWidth(scopes, title.size());
            AppendTimingHeader(out, title, nameWidth);
            for (const ProfileScopeStats& scope : scopes)
                AppendTimingRow(out, scope.Name, scope.Depth, scope.Timing, nameWidth);
        }
    }

    std::string DescribeMemory()
    {
        const Profiler& profiler = Profiler::Get();
        std::string report;
        const ProfileMemoryStats& memory = profiler.GetMemoryStats();
        std::format_to(std::back_inserter(report), "\nRAM process: working set {:.0f} MB, private {:.0f} MB / installed {} MB\n",
                       ToMegabytes(memory.Process.WorkingSetBytes), ToMegabytes(memory.Process.PrivateBytes), SDL_GetSystemRAM());
        for (size_t heapIndex = 0; heapIndex < memory.Heaps.size(); ++heapIndex)
        {
            const nri::MemoryHeapStats& heap = memory.Heaps[heapIndex];
            // usage is what the process holds of the heap (driver, swapchain and Streamline included); blocks are what
            // the allocator took from the driver, of which allocations are what it handed to our resources.
            std::format_to(std::back_inserter(report), "{} heap {}: {:.0f} / {:.0f} MB, {} allocations ({:.0f} MB in {:.0f} MB of blocks)\n",
                           heap.deviceLocal ? "VRAM" : "Host", heapIndex, ToMegabytes(heap.usage), ToMegabytes(heap.budget),
                           heap.allocationCount, ToMegabytes(heap.allocationBytes), ToMegabytes(heap.blockBytes));
            // (Over it, Windows moves memory in and out of the card: single frames then take tens to hundreds of ms.)
            if (heap.deviceLocal && heap.budget > 0 && heap.usage * 100 >= heap.budget * 95)
                report += "  NEARLY FULL: expect stutters -- lower view distances, texture sizes or the render resolution, or close other programs\n";
        }
        if (!memory.Heaps.empty() && !memory.BudgetFromDriver)
            report += "VK_EXT_memory_budget unavailable: usage and budget are estimated\n";

        // What the engine itself holds, by category: committed is what the category occupies, used what is live in
        // it (a geometry stream keeps capacity beyond its ranges). Soft budgets: over budget is reported, not enforced.
        if (!memory.Categories.empty())
        {
            report += "\nVRAM by category (committed / used / budget MB)\n";
            for (const MemoryCategoryStats& category : memory.Categories)
            {
                std::format_to(std::back_inserter(report), "  {:<12} {:8.0f} {:8.0f} {:8.0f}{}\n", category.Name,
                               ToMegabytes(category.Committed), ToMegabytes(category.Used), ToMegabytes(category.Budget),
                               category.Budget > 0 && category.Committed > category.Budget ? "  OVER BUDGET" : "");
            }
        }
        return report;
    }

    std::filesystem::path SaveStatsReport(Renderer& renderer)
    {
        const Profiler& profiler = Profiler::Get();
        std::string report;

        SDL_DateTime now{};
        SDL_Time ticks = 0;
        if (!SDL_GetCurrentTime(&ticks) || !SDL_TimeToDateTime(ticks, &now, true))
            NOX_CORE_WARN("SaveStatsReport: could not read the local time: {}", SDL_GetError());

        // Header: everything that changes the numbers below, so a report is comparable without extra context.
        const nri::Extent2D outputSize = renderer.getOutputSize();
        const nri::Extent2D renderSize = renderer.getRenderSize();
        std::format_to(std::back_inserter(report), "Nox Stats report {:04}-{:02}-{:02} {:02}:{:02}:{:02}\n", now.year, now.month, now.day, now.hour, now.minute, now.second);
        std::format_to(std::back_inserter(report), "Build {} | VSync {} | Parallel recording {} | Sync {} | Output {}x{} | Render {}x{}\n", NOX_BUILD_CONFIG,
                       OnOff(renderer.getVSync()), OnOff(renderer.isParallelCommandRecording()),
                       renderer.getRenderGraph().GetSynchronization() == RGSynchronization::Precise ? "Precise" : "Blanket",
                       outputSize.width, outputSize.height, renderSize.width, renderSize.height);
        if (std::string_view(NOX_BUILD_CONFIG) == "Debug")
            report += "Debug build: not for performance numbers\n";
        std::format_to(std::back_inserter(report), "Times in ms over the last {} frames; peak = maximum since the last stats reset\n\n", Profiler::WindowFrames);
        AppendRendererSettings(report, renderer);

        const ProfileTiming frame = profiler.GetFrameTime();
        std::format_to(std::back_inserter(report), "\nFPS {:.0f}\n", frame.Avg > 0.0 ? 1000.0 / frame.Avg : 0.0);
        constexpr size_t FrameNameWidth = 12;
        AppendTimingHeader(report, "Frame", FrameNameWidth);
        AppendTimingRow(report, "Wall", 0, frame, FrameNameWidth);
        AppendTimingRow(report, "CPU", 0, profiler.GetCpuFrameTime(), FrameNameWidth);
        if (profiler.IsGpuTimingAvailable())
            AppendTimingRow(report, "GPU", 0, profiler.GetGpuFrameTime(), FrameNameWidth);

        report += DescribeMemory();

        std::vector<ProfileScopeStats> scopes;
        report += '\n';
        if (profiler.IsGpuTimingAvailable())
        {
            profiler.GetGpuScopes(scopes);
            AppendScopeTable(report, "GPU passes", scopes);
        }
        else
        {
            report += "GPU timestamp queries are not supported on this queue\n";
        }

        std::vector<ProfilePipelineStatistics> statistics;
        profiler.GetPipelineStatistics(statistics);
        if (!statistics.empty())
        {

            report += "\nGPU pipeline statistics (last frame)       fragments  task invocations  mesh invocations\n";
            for (const ProfilePipelineStatistics& pass : statistics)
                std::format_to(std::back_inserter(report), "  {:<34} {:>13} {:>17} {:>17}\n", pass.Name, pass.Fragments,
                               pass.TaskInvocations, pass.MeshInvocations);
        }

        report += '\n';
        profiler.GetCpuScopes(scopes);
        AppendScopeTable(report, "CPU scopes", scopes);

        std::vector<ProfileCounterStats> counters;
        profiler.GetCounters(counters);
        {
            // Draws/s: the indirect draws the GPU executed for the camera view (phase 1 plus the phase 2 candidates).
            const double frameMs = profiler.GetFrameTime().Avg;
            double draws = 0.0;
            double triangles = 0.0;
            for (const ProfileCounterStats& counter : counters)
            {
                if (std::string_view(counter.Name) == "Visible Instances" || std::string_view(counter.Name) == "Phase 2 Drawn")
                    draws += counter.Value;
                else if (std::string_view(counter.Name) == "Visible Triangles")
                    triangles = counter.Value;
            }
            if (frameMs > 0.0 && draws > 0.0)
            {
                std::format_to(std::back_inserter(report), "\nDraws/s: {}\n", FormatRate(draws * 1000.0 / frameMs));
                std::format_to(std::back_inserter(report), "Triangles/s: {}\n", FormatRate(triangles * 1000.0 / frameMs));
            }
        }
        if (!counters.empty())
        {
            report += "\nCounters\n";
            for (const ProfileCounterStats& counter : counters)
                std::format_to(std::back_inserter(report), "{}: {:.0f}\n", counter.Name, counter.Value);
        }

        if (AudioEngine::IsAvailable())
        {
            const AudioStats audio = AudioEngine::GetStats();
            const AudioEngine::ReflectionStats reflections = AudioEngine::GetReflectionStats();
            std::format_to(std::back_inserter(report), "\nAudio\n{} ({} Hz, {}-frame device period)\n", audio.DeviceName, audio.SampleRate, audio.PeriodFrames);
            std::format_to(std::back_inserter(report), "Voices: {} ({} real, {} virtual, budget {}), {} streaming\n", audio.Voices, audio.RealVoices,
                           audio.VirtualVoices, audio.MaxRealVoices, audio.StreamingVoices);
            std::format_to(std::back_inserter(report), "Mixer block: {:.3f} ms avg, {:.3f} ms max of {:.3f} ms; {} underruns, {} stream starvations\n",
                           audio.MixBlockMilliseconds, audio.MixBlockMaxMilliseconds, audio.BlockMilliseconds, audio.Underruns, audio.StreamStarvations);
            std::format_to(std::back_inserter(report), "Acoustics: {} reflection voices, {} pathing voices, listener reverb {}, {:.2f} ms per run\n",
                           reflections.Voices, reflections.PathingVoices, reflections.ListenerReverb ? "on" : "off", reflections.Milliseconds);
        }

        // Nox.log is opened relative to the working directory, so this lands next to it.
        std::error_code ec;
        const std::filesystem::path path = std::filesystem::absolute(
            std::format("NoxStats_{:04}-{:02}-{:02}_{:02}-{:02}-{:02}.txt", now.year, now.month, now.day, now.hour, now.minute, now.second), ec);

        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(report.data(), static_cast<std::streamsize>(report.size()));
        if (ec || !file)
        {
            NOX_CORE_ERROR("SaveStatsReport: could not write {}", path.string());
            return {};
        }

        NOX_CORE_INFO("Nox Stats report saved: {}", path.string());
        return path;
    }
}

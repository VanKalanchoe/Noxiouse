#include "StatsOverlayLayer.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <string>

#include <SDL3/SDL_keyboard.h>

#include "NoxCore/Core/core.h"
#include "NoxCore/Renderer/Renderer.h"
#include "FrameRecorder.h"
#include "StatsReport.h"

namespace Nox
{
    StatsOverlayLayer::StatsOverlayLayer(Renderer& renderer)
        : Layer("StatsOverlayLayer"), m_Renderer(renderer)
    {
        Console& console = Console::Get();
        m_ConsoleCommands.push_back(console.RegisterCommand({ "stats.Show", "stats.Show", "Shows or hides Nox Stats (F3)", ConsoleAccess::Write,
            [this](const std::vector<std::string>&, ConsoleOutput&) { m_Visible = !m_Visible; } }));
        m_ConsoleCommands.push_back(console.RegisterCommand({ "stats.FPS", "stats.FPS", "Shows or hides the small FPS counter (Alt+F3)", ConsoleAccess::Write,
            [this](const std::vector<std::string>&, ConsoleOutput&) { m_FpsVisible = !m_FpsVisible; } }));
        m_ConsoleCommands.push_back(console.RegisterCommand({ "stats.Reset", "stats.Reset", "Starts the averages of Nox Stats again (Shift+F3)", ConsoleAccess::Write,
            [](const std::vector<std::string>&, ConsoleOutput&) { Profiler::Get().ResetStats(); } }));
        m_ConsoleCommands.push_back(console.RegisterCommand({ "stats.Save", "stats.Save", "Writes Nox Stats into a text file next to Nox.log (Ctrl+F3)", ConsoleAccess::Write,
            [this](const std::vector<std::string>&, ConsoleOutput& output) { output.Info(SaveStatsReport(m_Renderer).string()); } }));
        m_ConsoleCommands.push_back(console.RegisterCommand({ "stats.Profile", "stats.Profile [seconds]",
            "Records every frame (5 seconds, at most 45) and writes which frames were slow and why into Profiles, next to Nox.log", ConsoleAccess::Write,
            [this](const std::vector<std::string>& arguments, ConsoleOutput& output)
            {
                double seconds = 5.0;
                if (!arguments.empty())
                {
                    const std::string& text = arguments.front();
                    const auto [end, code] = std::from_chars(text.data(), text.data() + text.size(), seconds);
                    if (code != std::errc() || end != text.data() + text.size() || !(seconds > 0.0))
                    {
                        output.Error("stats.Profile [seconds]: a number above 0");
                        return;
                    }
                }
                std::string error;
                if (FrameRecorder::Get().Begin(m_Renderer, seconds, "Profiles", {}, error))
                    output.Info(std::format("Recording {:.1f} s; the log says where the report is.", std::min(seconds, FrameRecorder::MaxSeconds)));
                else
                    output.Error(error);
            } }));
        // To compare on the spot what a setting costs (stats.Save names both); neither is saved.
        m_ConsoleCommands.push_back(console.RegisterCommand({ "render.Quality", "render.Quality [preset]",
            "Shows or sets the render quality for this run: \"Raster High\", \"Ray Traced Medium\", ... (Project Settings > Rendering)", ConsoleAccess::Write,
            [this](const std::vector<std::string>& arguments, ConsoleOutput& output)
            {
                if (!arguments.empty())
                {
                    std::string name = arguments.front(); // (with or without quotes)
                    for (size_t index = 1; index < arguments.size(); ++index)
                        name += " " + arguments[index];
                    const Renderer::RenderQuality quality = Renderer::ParseQualityName(name, Renderer::RenderQuality::Custom);
                    if (quality == Renderer::RenderQuality::Custom)
                    {
                        std::string names;
                        for (Renderer::RenderQuality preset : Renderer::QualityPresets)
                            names += (names.empty() ? "" : ", ") + std::string(Renderer::GetQualityName(preset));
                        output.Error("render.Quality: one of " + names);
                        return;
                    }
                    m_Renderer.ApplyQualityPreset(quality);
                    if (m_Renderer.isRayTracingAvailable() && Renderer::IsRayTracedQuality(quality) && m_Renderer.GetCurrentQuality() != quality)
                        output.Info("Ray tracing is being prepared; the picture changes when it is ready");
                }
                output.Info(std::string("Render quality: ") + Renderer::GetQualityName(m_Renderer.GetCurrentQuality()));
            } }));
        m_ConsoleCommands.push_back(console.RegisterCommand({ "render.Upscaler", "render.Upscaler [off|native|quality|balanced|performance|ultra] [best|fast]",
            "Shows or sets the upscaler (DLSS, MetalFX) for this run; off: every pixel drawn, native: only its anti-aliasing. best or fast: DLSS' model", ConsoleAccess::Write,
            [this](const std::vector<std::string>& arguments, ConsoleOutput& output)
            {
                static constexpr std::array<const char*, 6> Names = { "off", "native", "quality", "balanced", "performance", "ultra" }; // (as nri::UpscalerMode)
                if (!m_Renderer.isDLSSSupported())
                {
                    output.Error("render.Upscaler: this graphics card has none");
                    return;
                }
                if (!arguments.empty())
                {
                    const auto found = std::ranges::find_if(Names, [&](const char* name) { return arguments.front() == name; });
                    if (found == Names.end())
                    {
                        output.Error("render.Upscaler: one of off, native, quality, balanced, performance, ultra");
                        return;
                    }
                    if (arguments.size() > 1 && arguments[1] != "best" && arguments[1] != "fast")
                    {
                        output.Error("render.Upscaler: the model is best or fast");
                        return;
                    }
                    const auto mode = static_cast<size_t>(found - Names.begin());
                    if (arguments.size() > 1)
                        m_Renderer.setUpscaleModel(arguments[1] == "fast" ? NRI_UPSCALER_MODEL_FAST : NRI_UPSCALER_MODEL_BEST);
                    m_Renderer.setDLSSEnabled(mode != 0);
                    if (mode != 0)
                        m_Renderer.setUpscaleMode(static_cast<nri::UpscalerMode>(mode));
                }
                output.Info(std::string("Upscaler: ") + (m_Renderer.isDLSSEnabled() ? Names[std::min<size_t>(static_cast<size_t>(m_Renderer.getUpscaleMode()), Names.size() - 1)] : "off") +
                            (m_Renderer.isDLSSEnabled() && m_Renderer.getUpscaleModel() == NRI_UPSCALER_MODEL_FAST ? ", fast model" : ""));
            } }));
        m_ConsoleCommands.push_back(console.RegisterCommand({ "render.Feature", "render.Feature [name] [on|off]",
            "Lists the renderer's features, or switches one for this run: what each of them costs, one at a time", ConsoleAccess::Write,
            [this](const std::vector<std::string>& arguments, ConsoleOutput& output)
            {
                struct Feature
                {
                    const char* Name;
                    std::function<bool()> Get;
                    std::function<void(bool)> Set;
                };
                Renderer& r = m_Renderer;
                const std::array<Feature, 19> features = { {
                    { "ao", [&r] { return r.getSSAOEnabled(); }, [&r](bool on) { r.setSSAOEnabled(on); } },
                    { "raytracing", [&r] { return r.getRayTracingEnabled(); }, [&r](bool on) { r.setRayTracingEnabled(on); } }, // (each effect keeps its own choice)
                    { "rtao", [&r] { return r.getRTAOEnabled(); }, [&r](bool on) { if (on) r.setRTAOEnabled(true); else r.setSSAOEnabled(true); } }, // (needs raytracing; off: the screen-space one)
                    { "ssr", [&r] { return r.getSSREnabled(); }, [&r](bool on) { r.setSSREnabled(on); } },
                    { "ssgi", [&r] { return r.getSSGIEnabled(); }, [&r](bool on) { r.setSSGIEnabled(on); } },
                    { "probes", [&r] { return r.getDiffuseGIMode() == 4; }, [&r](bool on) { r.setDiffuseGIMode(on ? 4u : 0u); } }, // (the raster probe volume; off: the sky alone)
                    { "contactshadows", [&r] { return r.getContactShadowsEnabled(); }, [&r](bool on) { r.setContactShadowsEnabled(on); } },
                    { "shadows", [&r] { return r.getShadowsEnabled(); }, [&r](bool on) { r.setShadowsEnabled(on); } },
                    { "softshadows", [&r] { return r.getShadowFilter() == shaderio::SHADOW_FILTER_PCSS; },
                      [&r](bool on) { r.setShadowFilter(on ? shaderio::SHADOW_FILTER_PCSS : shaderio::SHADOW_FILTER_PCF); } },
                    { "fog", [&r] { return r.getVolumetricFogEnabled(); }, [&r](bool on) { r.setVolumetricFogEnabled(on); } },
                    { "parallelrecording", [&r] { return r.isParallelCommandRecording(); }, [&r](bool on) { r.setParallelCommandRecording(on); } },
                    { "asynccompute", [&r] { return r.getAsyncComputeEnabled(); }, [&r](bool on) { r.setAsyncComputeEnabled(on); } },
                    { "taa", [&r] { return r.getTAAEnabled(); }, [&r](bool on) { r.setTAAEnabled(on); } },
                    { "refraction", [&r] { return r.getRefractionEnabled(); }, [&r](bool on) { r.setRefractionEnabled(on); } },
                    { "oit", [&r] { return r.getOITEnabled(); }, [&r](bool on) { r.setOITEnabled(on); } },
                    { "halfresolution", [&r] { return r.getHalfResolutionEffects(); }, [&r](bool on) { r.setHalfResolutionEffects(on); } },
                    { "variableratelighting", [&r] { return r.getVariableRateLighting(); }, [&r](bool on) { r.setVariableRateLighting(on); } },
                    { "rayreconstruction", [&r] { return r.isDLSSRayReconstructionEnabled(); }, [&r](bool on) { r.setDLSSRayReconstructionEnabled(on && r.isDLSSRayReconstructionSupported()); } },
                    { "pathtracer", [&r] { return r.isPathTracingEnabled(); }, [&r](bool on) { r.setPathTracingEnabled(on); } },
                } };
                if (arguments.empty())
                {
                    for (const Feature& feature : features)
                        output.Info(std::format("{} {}", feature.Name, feature.Get() ? "on" : "off"));
                    return;
                }
                const auto found = std::ranges::find_if(features, [&](const Feature& feature) { return arguments.front() == feature.Name; });
                if (found == features.end() || (arguments.size() > 1 && arguments[1] != "on" && arguments[1] != "off"))
                {
                    output.Error("render.Feature: a name from the list (render.Feature alone), then on or off");
                    return;
                }
                if (arguments.size() > 1)
                    found->Set(arguments[1] == "on");
                output.Info(std::format("{} {}", found->Name, found->Get() ? "on" : "off"));
            } }));
    }

    void StatsOverlayLayer::OnEvent(Event& event)
    {
        EventDispatcher dispatcher(event);
        dispatcher.Dispatch<KeyPressedEvent>(Nox_BIND_EVENT_FN(StatsOverlayLayer::OnKeyPressed));
    }

    void StatsOverlayLayer::OnUpdate(Timestep)
    {
        FrameRecorder::Get().Update();
    }

    void StatsOverlayLayer::OnRender()
    {
        if (!m_Visible && !m_FpsVisible)
            return;

        // The overlay measures its own CPU cost with this row (GPU cost is part of the "2D Overlay" pass).
        NOX_PROFILE_SCOPE("Stats Overlay");
        if (m_FpsVisible)
            m_Overlay.DrawFps(m_Renderer);
        if (m_Visible)
            m_Overlay.Draw(m_Renderer);
    }

    bool StatsOverlayLayer::OnKeyPressed(KeyPressedEvent& event)
    {
        if (event.IsRepeat() || event.GetKey() != Key::F3)
            return false;

        const uint16_t modifiers = event.GetModifiers(); // held when F3 went down (see KeyPressedEvent::GetModifiers)
        if (modifiers & SDL_KMOD_CTRL)
            SaveStatsReport(m_Renderer);
        else if (modifiers & SDL_KMOD_SHIFT)
            Profiler::Get().ResetStats();
        else if (modifiers & SDL_KMOD_ALT)
            m_FpsVisible = !m_FpsVisible;
        else
            m_Visible = !m_Visible;

        return true;
    }
}

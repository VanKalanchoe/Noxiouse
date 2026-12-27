// Custom Lit (CustomLitShaders.h; docs/plans/Stylized_Rendering_And_Material_Graph_Plan_2026-11.md step 3): the project's Material Shaders as the
// renderer's pipelines -- the Custom Lit pass (DeferredLighting.slang with NOX_CUSTOM_LIT, added by addDeferredLightingPass after the
// deferred lighting) and the forward shader's Custom Lit variant (forwardLitPipeline: transparent surfaces, the editor's other viewports,
// the Material Editor's preview). The slots materials are packed with (GpuMaterial::customLitSlot) come from here. So do the material
// graphs' (MaterialGraph.h; GpuMaterial::graphSlot): the same generated file, with the G-buffer resolve's variant (GBufferMaterial.slang
// with NOX_MATERIAL_GRAPH, used by addGBufferPass while a material has a graph) and the same forward variant.
#include "NoxCore/Renderer/ShaderCook.h"
#include "NoxCore/Renderer/Renderer.h"

#include <algorithm>

#include <SDL3/SDL_thread.h>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/NodeGraph/NodeGraphAsset.h"
#include "NoxCore/Core/VirtualFileSystem.h"
#include "NoxCore/Renderer/CustomLitShaders.h"
#include "NoxCore/Voxel/VoxelSceneWorld.h"
#include <semaphore>

namespace Nox
{
    namespace
    {
        // A build thread above the editor's own (its render and job threads run flat out): the user's log had the forward variant compile
        // in 6 s at the start but 35 s while the editor drew -- the compile thread was starved, not slow.
        // For the task's duration only (MSVC's std::async runs tasks on pooled threads: the priority must not stay with the thread).
        struct BuildThreadPriority
        {
            BuildThreadPriority() { SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_HIGH); }
            ~BuildThreadPriority() { SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_NORMAL); }
        };
    }

    nri::Pipeline Renderer::createBuiltPipeline(const nri::PipelineDesc& desc)
    {
        nri::Pipeline pipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
        pipeline.requireBuilt(); // (built now: its result is final)
        return pipeline;
    }

    nri::Pipeline Renderer::buildCustomLitDeferredPipeline(bool forceCompile, bool rays, bool voxels)
    {
        return createBuiltPipeline(customLitDeferredDesc(forceCompile, rays, voxels));
    }

    nri::PipelineDesc Renderer::customLitDeferredDesc(bool forceCompile, bool rays, bool voxels)
    {
        // Built on the calling thread, a compile error thrown at once (nri::PipelineDesc::buildNow): a Material Shader is the project's
        // code and may not compile, and nothing may bind a pipeline that failed.
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.buildNow = true;
        desc.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT };
        const std::string plain = (rays ? CustomLitShaders::DeferredSourcePath() : CustomLitShaders::DeferredRasterSourcePath()).generic_string();
        const std::string source = rays && voxels ? CustomLitShaders::VoxelRayVariant(plain) : plain;
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = source });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = source });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = source });
        return desc;
    }

    nri::Pipeline Renderer::buildCustomLitForwardPipeline(bool forceCompile, bool withGraphs, const char* fragEntry, bool rays, bool voxels)
    {
        return createBuiltPipeline(customLitForwardDesc(forceCompile, withGraphs, fragEntry, rays, voxels));
    }

    nri::PipelineDesc Renderer::customLitForwardDesc(bool forceCompile, bool withGraphs, const char* fragEntry, bool rays, bool voxels)
    {
        // The forward shader's variant: as createTransparentLitPipeline's plain one (the meshlet stages are the same files).
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.buildNow = true;
        desc.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R32_SINT };
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = "assets/shaders/Material_PBR_MeshTask.slang" });
        // With graphs, the mesh stage moves the vertices by a graph's World Position Offset (a game packaged before it has no such file: the
        // plain mesh stage).
        const std::filesystem::path graphMesh = CustomLitShaders::ForwardMeshSourcePath();
        const std::string meshSource = withGraphs && ShaderSourceAvailable(graphMesh) ? graphMesh.generic_string() : std::string("assets/shaders/Material_PBR_Mesh.slang");
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = meshSource });
        const std::string plain = (rays ? CustomLitShaders::ForwardSourcePath() : CustomLitShaders::ForwardRasterSourcePath()).generic_string();
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = fragEntry, .sourcePath = rays && voxels ? CustomLitShaders::VoxelRayVariant(plain) : plain });
        return desc;
    }

    nri::Pipeline Renderer::buildMaterialGraphGBufferPipeline(bool forceCompile, bool writeVelocity, bool virtualTextures)
    {
        nri::PipelineDesc desc = gbufferPipelineDesc(CustomLitShaders::GBufferSourcePath().generic_string(), writeVelocity, virtualTextures, false);
        desc.forceCompile = forceCompile;
        desc.buildNow = true;
        return createBuiltPipeline(desc);
    }

    nri::Pipeline Renderer::buildMaterialGraphMipFeedbackPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc = mipFeedbackPipelineDesc(CustomLitShaders::GBufferSourcePath().generic_string());
        desc.forceCompile = forceCompile;
        desc.buildNow = true;
        return createBuiltPipeline(desc);
    }

    nri::Pipeline Renderer::buildMaterialGraphVisibilityPipeline(bool forceCompile, bool shadowDepth)
    {
        // As createVisibilityPipeline / createShadowMapPipelines' mask pipeline, from the generated source with the graphs.
        const std::string source = CustomLitShaders::VisibilitySourcePath().generic_string();
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.buildNow = true;
        if (!shadowDepth)
            desc.colorFormats = { NRI_FORMAT_R32G32_UINT };
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = "assets/shaders/Material_PBR_MeshTask.slang" });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = source });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = shadowDepth ? "depthMaskFragMain" : "fragMain", .sourcePath = source });
        return createBuiltPipeline(desc);
    }

    nri::Pipeline Renderer::buildMaterialGraphRayTracingOffsetPipeline(bool forceCompile)
    {
        // The ray tracing scene's World Position Offset (RayTracingOffset.slang with the graphs): built now, as the others.
        nri::PipelineDesc desc{};
        desc.type = NRI_PIPELINE_COMPUTE;
        desc.forceCompile = forceCompile;
        desc.buildNow = true;
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "computeMain",
                                 .sourcePath = CustomLitShaders::RayTracingOffsetSourcePath().generic_string() });
        return createBuiltPipeline(desc);
    }

    nri::Pipeline Renderer::buildMaterialGraphEditorPipeline(bool selection)
    {
        // As createStableEntityDepthPipeline / createSelectionMaskPipeline, from the generated sources with the graphs.
        const std::string source = (selection ? CustomLitShaders::SelectionMaskSourcePath() : CustomLitShaders::StableDepthSourcePath()).generic_string();
        nri::PipelineDesc desc{};
        desc.buildNow = true;
        desc.colorFormats = { selection ? NRI_FORMAT_R16_SFLOAT : NRI_FORMAT_R32_SINT };
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = "assets/shaders/Material_PBR_MeshTask.slang" });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = source });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = source });
        return createBuiltPipeline(desc);
    }

    bool Renderer::createCustomLitPipelines(bool forceCompile)
    {
        // All here and now (a packaged game's start from the shipped binaries, an engine shader's hot reload), those the project needs:
        // the Custom Lit pass with Material Shaders, the G-buffer resolve's variant with material graphs, the forward variant with
        // either. A hot reload's failure keeps the last working binary (PipelineVK); a first compile's failure leaves the pipelines null,
        // every Custom Lit material packed as Default Lit and every graph material with its own values.
        const bool shaders = m_customLitStatus.ShaderCount > 0;
        const bool graphs = m_customLitStatus.GraphCount > 0;
        // Build all needed Custom Lit / Material Graph pipelines concurrently (same std::async pattern as buildRayTracingPassPipelines):
        // on a packaged game's first launch, compiling the G-buffer, visibility, forward and offset variants in parallel avoids
        // waiting sequentially for each GPU driver compile.
        auto launch = [](bool enabled, auto&& fn) -> std::future<nri::Pipeline>
        {
            if (!enabled)
                return {};
            return std::async(std::launch::async, [fn = std::forward<decltype(fn)>(fn)]()
            {
                const BuildThreadPriority priority;
                return fn();
            });
        };

        const bool rays = m_rayTracingReady; // (prepared later, they come with it: createRayTracingPipelines)
        std::array<std::future<nri::Pipeline>, 16> tasks = {
            launch(shaders, [this, forceCompile]() { return buildCustomLitDeferredPipeline(forceCompile, false, false); }),
            launch(graphs, [this, forceCompile]() { return buildMaterialGraphGBufferPipeline(forceCompile, true, true); }),
            launch(graphs, [this, forceCompile]() { return buildMaterialGraphGBufferPipeline(forceCompile, false, true); }),
            launch(graphs, [this, forceCompile]() { return buildMaterialGraphGBufferPipeline(forceCompile, true, false); }),
            launch(graphs, [this, forceCompile]() { return buildMaterialGraphGBufferPipeline(forceCompile, false, false); }),
            launch(graphs, [this, forceCompile]() { return buildMaterialGraphMipFeedbackPipeline(forceCompile); }),
            launch(graphs, [this, forceCompile]() { return buildMaterialGraphVisibilityPipeline(forceCompile, false); }),
            launch(graphs, [this, forceCompile]() { return buildMaterialGraphVisibilityPipeline(forceCompile, true); }),
            launch(graphs && m_isEditor, [this]() { return buildMaterialGraphEditorPipeline(false); }),
            launch(graphs && m_isEditor, [this]() { return buildMaterialGraphEditorPipeline(true); }),
            launch(graphs, [this, forceCompile]() { return buildMaterialGraphRayTracingOffsetPipeline(forceCompile); }),
            launch(shaders || graphs, [this, forceCompile, graphs]() { return buildCustomLitForwardPipeline(forceCompile, graphs, "fragMain", false, false); }),
            launch(shaders || graphs, [this, forceCompile, graphs]() { return buildCustomLitForwardPipeline(forceCompile, graphs, "fragMainNoRT", false, false); }),
            launch(shaders || graphs, [this, forceCompile, graphs]() { return buildCustomLitForwardPipeline(forceCompile, graphs, "fragMainRasterLean", false, false); }),
            launch(rays && shaders, [this, forceCompile]() { return buildCustomLitDeferredPipeline(forceCompile, true, m_rayTracingVoxels); }),
            launch(rays && (shaders || graphs), [this, forceCompile, graphs]() { return buildCustomLitForwardPipeline(forceCompile, graphs, "fragMain", true, m_rayTracingVoxels); })
        };

        std::array<nri::Pipeline, 16> built;
        std::exception_ptr firstError;
        for (size_t i = 0; i < tasks.size(); ++i)
        {
            if (!tasks[i].valid())
                continue;
            try
            {
                built[i] = tasks[i].get();
            }
            catch (...)
            {
                if (!firstError)
                    firstError = std::current_exception();
            }
        }

        try
        {
            if (firstError)
                std::rethrow_exception(firstError);
            m_customLitPipeline = std::move(built[0]);
            for (size_t i = 0; i < 4; ++i) // (as GBufferResolvePipelines::Index orders them)
                m_gbufferGraphPipelines.Rest[i] = std::move(built[1 + i]);
            m_gbufferGraphPipelines.MipFeedback = std::move(built[5]);
            m_visibilityGraphPipeline = std::move(built[6]);
            m_shadowDepthMaskGraphPipeline = std::move(built[7]);
            m_stableEntityDepthGraphPipeline = std::move(built[8]);
            m_selectionMaskGraphPipeline = std::move(built[9]);
            m_rayTracingOffsetGraphPipeline = std::move(built[10]);
            m_transparentLitCustomPipeline = std::move(built[11]);
            m_transparentLitCustomNoRTPipeline = std::move(built[12]);
            m_transparentLitCustomRasterLeanPipeline = std::move(built[13]);
            m_customLitTracedPipeline = std::move(built[14]);
            m_transparentLitCustomTracedPipeline = std::move(built[15]);
        }
        catch (const std::exception& error)
        {
            NOX_CORE_ERROR("Custom Lit: the Material Shaders did not compile ({}); the log above has the compiler's message with the file and line. "
                           "Custom Lit materials are lit as Default Lit until they do.", error.what());
            m_customLitStatus.Message = std::string("The Material Shaders did not compile: ") + error.what() +
                                        " (the Console / Nox.log has the compiler's message with the file and line).";
            m_customLitPipeline.reset();
            m_gbufferGraphPipelines.reset();
            m_visibilityGraphPipeline.reset();
            m_shadowDepthMaskGraphPipeline.reset();
            m_stableEntityDepthGraphPipeline.reset();
            m_selectionMaskGraphPipeline.reset();
            m_rayTracingOffsetGraphPipeline.reset();
            m_transparentLitCustomPipeline.reset();
            m_transparentLitCustomNoRTPipeline.reset();
            m_transparentLitCustomRasterLeanPipeline.reset();
            m_customLitTracedPipeline.reset();
            m_transparentLitCustomTracedPipeline.reset();
            m_customLitStatus.Ready = false;
            m_customLitStatus.GraphsReady = false;
            return false;
        }
        m_customLitStatus.Ready = shaders;
        m_customLitStatus.GraphsReady = graphs;
        m_customLitStatus.Message.clear();
        return true;
    }

    void Renderer::SetCustomLitShaders(const std::vector<CustomLitSource>& sources, const std::vector<ProjectMaterialGraph>& graphs)
    {
        // One build at a time (it reads the generated files, which a new request writes): a request while one runs waits for it, the
        // newest replacing an older waiting one.
        if (m_customLitBuild)
        {
            // The running build is for older text: told to stop at its next stage (it finishes the compile it is in), then this one runs.
            m_customLitPending = CustomLitRequest{ sources, graphs };
            m_customLitBuild->Cancel = true;
            m_customLitStatus.Building = true;
            return;
        }
        startCustomLitBuild(sources, graphs);
    }

    void Renderer::startCustomLitBuild(const std::vector<CustomLitSource>& shaderSources, const std::vector<ProjectMaterialGraph>& graphs)
    {
        ProjectShaderSet set = BuildProjectShaderSet(shaderSources, graphs, m_customLitRequestedPaths, m_materialGraphRequestedPaths);
        const std::vector<CustomLitSource>& sources = set.ShaderSources;
        const std::vector<std::string>& paths = set.ShaderPaths;
        const std::vector<MaterialGraphSource>& graphSources = set.GraphSources;
        const std::vector<std::string>& graphPaths = set.GraphPaths;
        std::unordered_map<std::string, MaterialGraphProgram>& programs = set.Programs;
        const size_t shaderCount = set.ShaderCount();
        const size_t graphCount = programs.size();
        const bool slotsChanged = paths != m_customLitRequestedPaths || graphPaths != m_materialGraphRequestedPaths;
        m_customLitRequestedPaths = paths;
        m_materialGraphRequestedPaths = graphPaths;
        m_customLitStatus.GraphErrors = std::move(set.GraphErrors);
        if (shaderCount == 0 && graphCount == 0)
        {
            // No Material Shader and no material graph that compiles: no pipeline of theirs (nothing to compile, no pass); materials
            // naming one are Default Lit / keep their own values.
            if (m_customLitPipeline || m_transparentLitCustomPipeline || m_gbufferGraphPipelines)
            {
                m_device.waitIdle();
                m_customLitPipeline.reset();
                m_transparentLitCustomPipeline.reset();
                m_transparentLitCustomNoRTPipeline.reset();
                m_transparentLitCustomRasterLeanPipeline.reset();
                m_customLitTracedPipeline.reset();
                m_transparentLitCustomTracedPipeline.reset();
                m_gbufferGraphPipelines.reset();
                m_visibilityGraphPipeline.reset();
                m_shadowDepthMaskGraphPipeline.reset();
                m_stableEntityDepthGraphPipeline.reset();
                m_selectionMaskGraphPipeline.reset();
                m_rayTracingOffsetGraphPipeline.reset();
            }
            updateRayTracingGraphMasks(false);
            m_customLitPaths = paths;
            m_materialGraphPaths = graphPaths;
            m_materialGraphPrograms.clear();
            CustomLitStatus empty;
            empty.GraphErrors = std::move(m_customLitStatus.GraphErrors);
            empty.Version = m_customLitStatus.Version + 1;
            m_customLitStatus = std::move(empty);
            m_gpuMaterialsDirty = true;
            return;
        }

        const bool written = CustomLitShaders::WriteGenerated(paths, sources, graphPaths, graphSources);
        if (!written && !slotsChanged && (m_customLitPipeline || m_gbufferGraphPipelines || !m_customLitStatus.Message.empty()))
        {
            // The same shader text as the last build (or its failure): nothing to compile. A graph's parameter defaults may have changed
            // (they are not in its code, so its layout is the same): the materials packed again with them.
            if (m_materialGraphPaths == graphPaths)
                m_materialGraphPrograms = std::move(programs);
            NOX_CORE_INFO("Custom Lit / material graphs: no shader code changed (a parameter's default, or a layout change): nothing to compile");
            updateRayTracingGraphMasks(m_gbufferGraphPipelines && GraphsUseRayTracing(m_materialGraphPrograms));
            ++m_customLitStatus.Version;
            m_gpuMaterialsDirty = true;
            return;
        }

        // On a worker thread (UE's background shader compiles): the editor keeps drawing, the materials lit by the last working build
        // (or Default Lit) until each pipeline is done (pollCustomLitBuild swaps it in). First the Material Shaders alone
        // (CustomLitShaders::CheckSourcePath, about a second: an error is reported as one, the pipelines stay as they were), then the
        // Custom Lit pass's pipeline (a few seconds), then the forward variant (the slowest: transparent surfaces and the previews).
        // Each pipeline is compiled only when its sources changed: the binaries are cached by the hash of the source and everything it
        // includes, so a graph's edit compiles the G-buffer resolve's variant and the forward variant and loads the Custom Lit pass's
        // binary, a Material Shader's edit the other way round (every pipeline used to be compiled again: the user's test). With
        // material graphs, the G-buffer resolve's variant comes first (opaque surfaces: most of what a graph is on).
        const bool compile = written && m_shaderCompiler.canCompile();
        auto build = std::make_shared<CustomLitBuild>();
        build->Paths = paths;
        build->ShaderCount = shaderCount;
        build->GraphPaths = graphPaths;
        build->GraphPrograms = std::move(programs);
        build->GraphCount = graphCount;
        build->RayMasksOn = GraphsUseRayTracing(build->GraphPrograms);
        if (build->RayMasksOn && m_rayTracingReady)
        {
            // (the generated files are written: the masks' text this build compiles)
            build->RayMasksHash = rayTracingGraphsHash();
            build->RayPipelinesNeeded = !m_rayTracingGraphMasks || build->RayMasksHash != m_rayTracingGraphMasksHash;
        }
        // The forward variant (the slowest) compiles on a thread of its own beside the others; both above the editor's priority.
        const bool rays = m_rayTracingReady; // (prepared meanwhile: prepareRayTracing builds the traced ones for what this build makes)
        build->Task = std::async(std::launch::async, [this, build, compile, shaderCount, graphCount, rays]()
        {
            // The renderer's shutdown (or a newer request) stops the build between its stages: it waits for one compile, not all of them.
            auto cancelled = [&]()
            {
                if (!build->Cancel.load())
                    return false;
                std::lock_guard lock(build->Mutex);
                build->Cancelled = true;
                return true;
            };
            const BuildThreadPriority priority;
            std::future<bool> rayMaskTask;
            auto phase = [&]() -> bool
            {
                struct ForwardPipelines { nri::Pipeline full, noRT, rasterLean, traced; };
                std::future<ForwardPipelines> forwardTask = std::async(std::launch::async, [this, graphCount, rays]()
                {
                    const BuildThreadPriority priority;
                    return ForwardPipelines{
                        buildCustomLitForwardPipeline(false, graphCount > 0, "fragMain", false, false),
                        buildCustomLitForwardPipeline(false, graphCount > 0, "fragMainNoRT", false, false),
                        buildCustomLitForwardPipeline(false, graphCount > 0, "fragMainRasterLean", false, false),
                        rays ? buildCustomLitForwardPipeline(false, graphCount > 0, "fragMain", true, m_rayTracingVoxels) : nri::Pipeline{}
                    };
                });
                // The graph variants' shaders at once, one thread each (they were compiled one after another as their pipelines were
                // built: ~4 s before the G-buffer resolve's could be swapped in); the pipelines below then come from them.
                if (graphCount > 0 && !cancelled())
                {
                    std::vector<std::string> graphVariants = { CustomLitShaders::GBufferSourcePath().generic_string(),
                                                               CustomLitShaders::VisibilitySourcePath().generic_string() };
                    if (m_isEditor)
                    {
                        graphVariants.push_back(CustomLitShaders::StableDepthSourcePath().generic_string());
                        graphVariants.push_back(CustomLitShaders::SelectionMaskSourcePath().generic_string());
                    }
                    graphVariants.push_back(CustomLitShaders::RayTracingOffsetSourcePath().generic_string());
                    std::vector<std::string_view> graphViews(graphVariants.begin(), graphVariants.end());
                    m_device.compileShaderModules(graphViews, m_shaderCompiler.handle()); // (an error is thrown again by the pipeline below)
                }
                // The ray tracing passes' variants with the graphs' masks: compiled beside the forward variant once the graph variants
                // (what makes the graph visible) are done (those whose binary is not cached: only after a mask changed), then their
                // pipelines built here, GPU driver compile included, and handed over ready (pollCustomLitBuild swaps them in).
                if (build->RayPipelinesNeeded && !cancelled())
                    rayMaskTask = std::async(std::launch::async, [this, build]()
                    {
                        const BuildThreadPriority priority;
                        std::vector<std::string> variants;
                        for (const CustomLitShaders::RayTracingMaskVariant& variant : CustomLitShaders::RayTracingMaskVariants())
                            variants.push_back(variant.Variant);
                        std::vector<std::string_view> variantViews(variants.begin(), variants.end());
                        if (!m_device.compileShaderModules(variantViews, m_shaderCompiler.handle()))
                            return false;
                        try
                        {
                            RayTracingPassPipelines pipelines = buildRayTracingPassPipelines(true, m_rayTracingVoxels, false);
                            std::lock_guard lock(build->Mutex);
                            build->RayPipelines = std::move(pipelines);
                            build->RayPipelinesDone = true;
                            return true;
                        }
                        catch (const std::exception& error)
                        {
                            NOX_CORE_ERROR("Material graphs: a ray tracing pass's Opacity Mask variant does not build: {}", error.what());
                            return false;
                        }
                    });
                if (graphCount > 0 && !cancelled())
                {
                    GBufferResolvePipelines gbuffer;
                    for (const bool writeVelocity : { true, false })
                    {
                        for (const bool virtualTextures : { true, false })
                            gbuffer.Rest[GBufferResolvePipelines::Index(writeVelocity, virtualTextures)] =
                                buildMaterialGraphGBufferPipeline(false, writeVelocity, virtualTextures);
                    }
                    gbuffer.MipFeedback = buildMaterialGraphMipFeedbackPipeline(false);
                    // The Masked pipelines with the graphs' Opacity Mask, swapped in with the G-buffer resolve's (one set of slots).
                    nri::Pipeline visibility = buildMaterialGraphVisibilityPipeline(false, false);
                    nri::Pipeline shadowDepthMask = buildMaterialGraphVisibilityPipeline(false, true);
                    // The editor's overlays (entity IDs / depth, selection outline) cut the mask too.
                    nri::Pipeline stableDepth = m_isEditor ? buildMaterialGraphEditorPipeline(false) : nri::Pipeline{};
                    nri::Pipeline selectionMask = m_isEditor ? buildMaterialGraphEditorPipeline(true) : nri::Pipeline{};
                    // The ray tracing scene's World Position Offset (its moved vertices), with the same slots.
                    nri::Pipeline rayTracingOffset = buildMaterialGraphRayTracingOffsetPipeline(false);
                    std::lock_guard lock(build->Mutex);
                    build->RayTracingOffset = std::move(rayTracingOffset);
                    build->StableDepth = std::move(stableDepth);
                    build->SelectionMask = std::move(selectionMask);
                    build->GBuffer = std::move(gbuffer);
                    build->Visibility = std::move(visibility);
                    build->ShadowDepthMask = std::move(shadowDepthMask);
                    build->GBufferDone = true;
                }
                if (shaderCount > 0 && !cancelled())
                {
                    nri::Pipeline deferred = buildCustomLitDeferredPipeline(false, false, false);
                    nri::Pipeline deferredTraced = rays ? buildCustomLitDeferredPipeline(false, true, m_rayTracingVoxels) : nri::Pipeline{};
                    std::lock_guard lock(build->Mutex);
                    build->Deferred = std::move(deferred);
                    build->DeferredTraced = std::move(deferredTraced);
                    build->DeferredDone = true;
                }
                auto [forward, forwardNoRT, forwardRasterLean, forwardTraced] = forwardTask.get(); // (rethrows its compile error)
                if (cancelled())
                    return false;
                std::lock_guard lock(build->Mutex);
                build->Forward = std::move(forward);
                build->ForwardNoRT = std::move(forwardNoRT);
                build->ForwardRasterLean = std::move(forwardRasterLean);
                build->ForwardTraced = std::move(forwardTraced);
                return true;
            };
            try
            {
                if (compile)
                    m_shaderCompiler.compile(CustomLitShaders::CheckSourcePath().generic_string());
                const bool phaseDone = phase();
                bool rayMasks = false;
                if (rayMaskTask.valid())
                {
                    rayMasks = rayMaskTask.get(); // (also when the phase stopped: the task uses this build's compiler)
                    if (!rayMasks)
                        NOX_CORE_ERROR("Material graphs: the ray tracing passes' Opacity Mask variants do not build (they test the material's own alpha)");
                }
                if (!phaseDone || cancelled())
                    return;
                std::lock_guard lock(build->Mutex);
                build->ForwardDone = true;
            }
            catch (const std::exception& error)
            {
                std::lock_guard lock(build->Mutex);
                build->Error = error.what();
                build->Failed = true;
            }
        });
        m_customLitBuild = std::move(build);
        m_customLitStatus.Building = true;
        m_customLitStatus.GraphsLive = false;
        ++m_customLitStatus.Version;
    }

    void Renderer::pollCustomLitBuild()
    {
        if (!m_customLitBuild)
            return;
        CustomLitBuild& build = *m_customLitBuild;
        nri::Pipeline deferred, deferredTraced, forward, forwardNoRT, forwardRasterLean, forwardTraced, visibility, shadowDepthMask, stableDepth, selectionMask, rayTracingOffset;
        GBufferResolvePipelines gbuffer;
        bool failed, finished;
        std::string error;
        {
            std::lock_guard lock(build.Mutex);
            deferred = std::move(build.Deferred);
            deferredTraced = std::move(build.DeferredTraced);
            forwardTraced = std::move(build.ForwardTraced);
            forward = std::move(build.Forward);
            forwardNoRT = std::move(build.ForwardNoRT);
            forwardRasterLean = std::move(build.ForwardRasterLean);
            gbuffer = std::exchange(build.GBuffer, {});
            visibility = std::move(build.Visibility);
            shadowDepthMask = std::move(build.ShadowDepthMask);
            stableDepth = std::move(build.StableDepth);
            selectionMask = std::move(build.SelectionMask);
            rayTracingOffset = std::move(build.RayTracingOffset);
            failed = build.Failed;
            finished = build.Failed || build.Cancelled || build.ForwardDone;
            error = build.Error;
        }
        if (deferred || forward || gbuffer)
        {
            m_device.waitIdle(); // (the pipelines replaced may still be in flight)
            if (gbuffer)
            {
                // The slots and parameter layouts go with the G-buffer resolve's variant (the forward variant still running the old one
                // leaves an unknown slot's material with its own values until its own build is done).
                m_gbufferGraphPipelines = std::move(gbuffer);
                m_visibilityGraphPipeline = std::move(visibility);
                m_shadowDepthMaskGraphPipeline = std::move(shadowDepthMask);
                m_stableEntityDepthGraphPipeline = std::move(stableDepth);
                m_selectionMaskGraphPipeline = std::move(selectionMask);
                m_rayTracingOffsetGraphPipeline = std::move(rayTracingOffset);
                m_materialGraphPaths = build.GraphPaths;
                m_materialGraphPrograms = build.GraphPrograms;
                m_customLitStatus.GraphCount = build.GraphCount;
                m_customLitStatus.GraphsReady = true;
                m_customLitStatus.GraphsLive = true;
                m_customLitStatus.Message.clear();
                m_gpuMaterialsDirty = true;
                build.GBufferSwapped = true;
                NOX_CORE_INFO("Material graphs: {} graph(s), the G-buffer resolve is ready (the forward variant follows)", build.GraphCount);
            }
            if (deferred)
            {
                // The slots go with the pass's pipeline (the forward variant still running the old one lights an unknown slot as
                // Default Lit until its own build is done).
                m_customLitPipeline = std::move(deferred);
                m_customLitTracedPipeline = std::move(deferredTraced);
                m_customLitPaths = build.Paths;
                m_customLitStatus.ShaderCount = build.ShaderCount;
                m_customLitStatus.Ready = true;
                m_customLitStatus.Message.clear();
                m_gpuMaterialsDirty = true; // the slots (or whether they are usable) changed: every material packed again
                NOX_CORE_INFO("Custom Lit: {} Material Shader(s), the Custom Lit pass is ready (the forward variant follows)", build.ShaderCount);
            }
            if (forward)
            {
                m_transparentLitCustomPipeline = std::move(forward);
                m_transparentLitCustomNoRTPipeline = std::move(forwardNoRT);
                m_transparentLitCustomRasterLeanPipeline = std::move(forwardRasterLean);
                m_transparentLitCustomTracedPipeline = std::move(forwardTraced);
                NOX_CORE_INFO("Custom Lit: the forward variant is ready (translucent surfaces, previews)");
            }
            ++m_customLitStatus.Version;
        }
        // The ray tracing passes' graph variants, as soon as they are ready (not after the forward variant), after the G-buffer
        // resolve's variant: the masks index the graphs by its slots.
        if (build.GBufferSwapped && !build.RayPipelinesInstalled && !build.Cancelled)
        {
            RayTracingPassPipelines rayPipelines;
            bool ready = false;
            {
                std::lock_guard lock(build.Mutex);
                if (build.RayPipelinesDone)
                {
                    rayPipelines = std::move(build.RayPipelines);
                    ready = true;
                }
            }
            if (ready)
            {
                installRayTracingPassPipelines(std::move(rayPipelines), true, build.RayMasksHash);
                build.RayPipelinesInstalled = true;
                ++m_customLitStatus.Version;
            }
        }
        if (!finished)
            return;
        if (!failed && !build.Cancelled)
        {
            // What this build has none of: its pipelines dropped (a project whose last Material Shader or graph was removed).
            if (build.ShaderCount == 0 && m_customLitPipeline)
            {
                m_device.waitIdle();
                m_customLitPipeline.reset();
                m_customLitTracedPipeline.reset();
                m_customLitPaths = build.Paths;
                m_customLitStatus.ShaderCount = 0;
                m_customLitStatus.Ready = false;
                m_gpuMaterialsDirty = true;
            }
            // The ray tracing passes: their graph variants while a graph connects Opacity Mask (swapped in above when a mask changed);
            // the material's own alpha again when no graph has one, or when the variants did not build (the masks they had index the
            // previous slots).
            if (!build.RayMasksOn || (build.RayPipelinesNeeded && !build.RayPipelinesInstalled))
                updateRayTracingGraphMasks(false);
            if (build.GraphCount == 0 && m_gbufferGraphPipelines)
            {
                m_device.waitIdle();
                m_gbufferGraphPipelines.reset();
                m_visibilityGraphPipeline.reset();
                m_shadowDepthMaskGraphPipeline.reset();
                m_stableEntityDepthGraphPipeline.reset();
                m_selectionMaskGraphPipeline.reset();
                m_rayTracingOffsetGraphPipeline.reset();
                m_materialGraphPaths = build.GraphPaths;
                m_materialGraphPrograms.clear();
                m_customLitStatus.GraphCount = 0;
                m_customLitStatus.GraphsReady = false;
                m_gpuMaterialsDirty = true;
            }
        }
        if (failed)
        {
            // The compiler's first error (SlangCompiler puts it after the module's path) is what the Material Editor shows.
            const size_t newline = error.find('\n');
            const std::string detail = newline != std::string::npos ? error.substr(newline + 1) : error;
            m_customLitStatus.Message = "A Material Shader or material graph does not compile: " + detail +
                                        " (the Output Log / Nox.log has the whole message).";
            NOX_CORE_ERROR("Custom Lit: {} Custom Lit and graph materials keep the last build that compiled (or Default Lit / their own values).",
                           m_customLitStatus.Message);
            ++m_customLitStatus.Version;
        }
        if (build.Cancelled)
            NOX_CORE_INFO("Custom Lit / material graphs: a build stopped for a newer change (or the shutdown)");
        m_customLitBuild.reset(); // (its task has returned: the future's wait is immediate)
        m_customLitStatus.Building = false;
        ++m_customLitStatus.Version;
        if (m_customLitPending)
        {
            const CustomLitRequest pending = std::move(*m_customLitPending);
            m_customLitPending.reset();
            startCustomLitBuild(pending.Sources, pending.Graphs);
        }
    }

    uint64_t Renderer::rayTracingGraphsHash() const
    {
        // What the variants compile from: the masks (every variant) and the surfaces (those that shade their hits) with what they include.
        const uint64_t masks = m_shaderCompiler.sourceHash(CustomLitShaders::GraphMasksSourcePath().generic_string());
        const uint64_t surfaces = m_shaderCompiler.sourceHash(CustomLitShaders::GraphSurfacesSourcePath().generic_string());
        return masks ^ (surfaces + 0x9E3779B97F4A7C15ull + (masks << 6) + (masks >> 2));
    }

    nri::PipelineDesc Renderer::rayTracingPassDesc(RayTracingPass pass, bool graphMasks, bool voxels, bool forceCompile)
    {
        auto graphShader = [graphMasks](const char* source) -> std::string
        {
            if (graphMasks)
                for (const CustomLitShaders::RayTracingMaskVariant& variant : CustomLitShaders::RayTracingMaskVariants())
                    if (variant.Source == source)
                        return variant.Variant;
            return source;
        };
        auto shader = [&](const char* source) { return voxels ? CustomLitShaders::VoxelRayVariant(graphShader(source)) : graphShader(source); };
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        // A full-screen pass: task, mesh and fragment stages of one file, its targets' formats.
        auto screenPass = [&](const char* source, std::initializer_list<nri::ImageFormat> formats)
        {
            desc.colorFormats = formats;
            const std::string path = shader(source);
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = path });
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = path });
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = path });
        };
        constexpr nri::ImageFormat RGBA16F = NRI_FORMAT_R16G16B16A16_SFLOAT;
        // The forward shader's lighting: over the meshes, the particles' own, the voxel bricks'.
        auto forward = [&](const char* task, const char* mesh, const char* source, const char* fragment, std::initializer_list<nri::ImageFormat> formats)
        {
            desc.colorFormats = formats;
            if (task)
                desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = task, .sourcePath = mesh ? "assets/shaders/Material_PBR_MeshTask.slang" : "assets/shaders/Voxel.slang" });
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = mesh ? "meshMain" : "brickMeshMain", .sourcePath = mesh ? mesh : "assets/shaders/Voxel.slang" });
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = fragment, .sourcePath = shader(source) });
        };
        constexpr const char* MeshStage = "assets/shaders/Material_PBR_Mesh.slang";
        constexpr const char* ForwardShader = "assets/shaders/Material_TransparentLit_Mesh.slang";
        switch (pass)
        {
        case RayTracingPass::ShadowMask:
            screenPass("assets/shaders/ShadowMask.slang", { NRI_FORMAT_R16G16_SFLOAT });
            break;
        case RayTracingPass::DeferredLighting:
            screenPass("assets/shaders/DeferredLighting.slang", { RGBA16F });
            break;
        case RayTracingPass::RTAO:
            screenPass("assets/shaders/RTAO.slang", { NRI_FORMAT_R16_SFLOAT });
            break;
        case RayTracingPass::Reflection:
            screenPass("assets/shaders/Reflection.slang", { RGBA16F }); // raw reflection: radiance RGB + hit distance A
            break;
        case RayTracingPass::ScreenProbeTrace:
            // (compute over its own targets: ScreenProbeCommon.slang, so it can run on the async compute queue)
            desc.type = NRI_PIPELINE_COMPUTE;
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "computeMain", .sourcePath = shader("assets/shaders/ScreenProbeTrace.slang") });
            break;
        case RayTracingPass::DDGIRadiance:
            screenPass("assets/shaders/DDGIRadiance.slang", { RGBA16F });
            break;
        case RayTracingPass::ReSTIRDIFinalShading:
            screenPass("assets/shaders/RTXDI/DI/ReSTIRDIFinalShading.slang", { RGBA16F, RGBA16F }); // diffuse, specular
            break;
        case RayTracingPass::ReSTIRGIInitial:
            screenPass("assets/shaders/RTXDI/GI/ReSTIRGIInitial.slang", { RGBA16F });
            break;
        case RayTracingPass::ReSTIRPTInitial:
            // SV_Target0 the debug-only combined radiance preview, SV_Target1 the primary surface's direct lighting for the Final Shading
            // pass (the ReSTIR PT Primary Direct graph texture).
            screenPass("assets/shaders/RTXDI/PT/ReSTIRPTInitial.slang", { RGBA16F, RGBA16F });
            break;
        case RayTracingPass::ReSTIRPTTemporal:
            screenPass("assets/shaders/RTXDI/PT/ReSTIRPTTemporal.slang", { RGBA16F });
            break;
        case RayTracingPass::PathTracer:
            desc.type = NRI_PIPELINE_RAY_TRACING;
            desc.maxRecursionDepth = 1;
            // D3D12's state object needs them (Vulkan reads them from the SPIR-V): PathPayload (PathTracer/PathPayload.slang: uint4
            // packed[8], 128 bytes) and the triangle barycentrics. A larger payload fails the pipeline's creation with D3D12's message.
            desc.maxPayloadSize = 128;
            desc.maxAttributeSize = 8;
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_RAY_GEN, .entryPoint = "rayGenMain", .sourcePath = "assets/shaders/PathTracer/PathTracerRayGen.slang" });   // 0
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MISS, .entryPoint = "missMain", .sourcePath = "assets/shaders/PathTracer/PathTracerMiss.slang" });         // 1
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_CLOSEST_HIT, .entryPoint = "closestHitMain", .sourcePath = shader("assets/shaders/PathTracer/PathTracerHit.slang") }); // 2
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_ANY_HIT, .entryPoint = "anyHitMain", .sourcePath = graphShader("assets/shaders/PathTracer/PathTracerAnyHit.slang") });     // 3 (triangles only)
            desc.hitGroups.push_back({ .closestHitShaderIndex = 2, .anyHitShaderIndex = ~0u, .intersectionShaderIndex = ~0u }); // hit group 0: opaque
            desc.hitGroups.push_back({ .closestHitShaderIndex = 2, .anyHitShaderIndex = 3, .intersectionShaderIndex = ~0u });   // hit group 1: alpha tested
            if (voxels)
            {
                // Hit group 2 (VoxelRayScene::HitGroup): the voxel world's boxes, walked by an intersection shader. Its attributes: the point
                // on the voxel's face and which voxel and face (PathTracerVoxel.slang).
                desc.maxAttributeSize = 12;
                const std::string source = graphMasks ? (CustomLitShaders::GeneratedFolder() / "PathTracerVoxelGraphMask.slang").generic_string()
                                                      : std::string("assets/shaders/PathTracer/PathTracerVoxel.slang");
                desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_CLOSEST_HIT, .entryPoint = "voxelClosestHitMain", .sourcePath = source });    // 4
                desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_INTERSECTION, .entryPoint = "voxelIntersectionMain", .sourcePath = source }); // 5
                desc.hitGroups.push_back({ .closestHitShaderIndex = 4, .anyHitShaderIndex = ~0u, .intersectionShaderIndex = 5 });
            }
            break;
        case RayTracingPass::PathTracerCompute:
            // The same path tracer as one compute shader: inline ray queries instead of TraceRay (8 x 8 pixels per group).
            desc.type = NRI_PIPELINE_COMPUTE;
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "computeMain", .sourcePath = shader("assets/shaders/PathTracer/PathTracerCompute.slang") });
            break;
        case RayTracingPass::ReSTIRGISpatial:
            screenPass("assets/shaders/RTXDI/GI/ReSTIRGISpatial.slang", { RGBA16F });
            break;
        case RayTracingPass::EditorRaycast:
            desc.type = NRI_PIPELINE_COMPUTE;
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "computeMain", .sourcePath = shader("assets/shaders/EditorRaycast.slang") });
            break;
        case RayTracingPass::VolumetricFogLight:
            desc.type = NRI_PIPELINE_COMPUTE;
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "lightMain", .sourcePath = shader("assets/shaders/VolumetricFog.slang") });
            break;
        case RayTracingPass::Particles:
            // (their mesh stage lights them, with the shadow ray)
            desc.colorFormats = { RGBA16F };
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = shader("assets/shaders/Particles.slang") });
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = "assets/shaders/ParticlesRaster.slang" });
            break;
        case RayTracingPass::TransparentLit:
            forward("taskMain", MeshStage, ForwardShader, "fragMain", { RGBA16F, NRI_FORMAT_R32_SINT });
            break;
        case RayTracingPass::VoxelForward:
            forward("brickTaskMain", nullptr, ForwardShader, "voxelForwardFragMain", { RGBA16F, NRI_FORMAT_R32_SINT });
            break;
        case RayTracingPass::VoxelForwardNear:
            forward("brickTaskMain", nullptr, ForwardShader, "voxelForwardNearFragMain", { RGBA16F, NRI_FORMAT_R32_SINT });
            break;
        case RayTracingPass::Count:
            break;
        }
        return desc;
    }

    nri::PipelineDesc Renderer::rasterPassDesc(RayTracingPass pass, bool forceCompile)
    {
        nri::PipelineDesc desc = rayTracingPassDesc(pass, false, false, forceCompile);
        for (nri::ShaderStageDesc& stage : desc.shaders)
            for (const char* name : { "DeferredLighting", "Material_TransparentLit_Mesh", "Particles", "VolumetricFog" })
                if (stage.sourcePath == std::string("assets/shaders/") + name + ".slang")
                    stage.sourcePath = std::string("assets/shaders/") + name + "Raster.slang";
        return desc;
    }

    nri::Pipeline& Renderer::rayTracingPassPipeline(RayTracingPass pass)
    {
        switch (pass)
        {
        case RayTracingPass::ShadowMask: return m_shadowMaskPipeline;
        case RayTracingPass::DeferredLighting: return m_deferredLightingTracedPipeline;
        case RayTracingPass::RTAO: return m_rtaoPipeline;
        case RayTracingPass::Reflection: return m_reflectionPipeline;
        case RayTracingPass::ScreenProbeTrace: return m_screenProbeTracePipeline;
        case RayTracingPass::DDGIRadiance: return m_ddgiRadiancePipeline;
        case RayTracingPass::ReSTIRDIFinalShading: return m_restirDIFinalShadingPipeline;
        case RayTracingPass::ReSTIRGIInitial: return m_restirGIInitialPipeline;
        case RayTracingPass::ReSTIRPTInitial: return m_restirPTInitialPipeline;
        case RayTracingPass::ReSTIRPTTemporal: return m_restirPTTemporalPipeline;
        case RayTracingPass::PathTracerCompute: return m_pathTracerComputePipeline;
        case RayTracingPass::ReSTIRGISpatial: return m_restirGISpatialPipeline;
        case RayTracingPass::EditorRaycast: return m_editorRaycastPipeline;
        case RayTracingPass::VolumetricFogLight: return m_volumetricFogLightTracedPipeline;
        case RayTracingPass::Particles: return m_particleTracedPipeline;
        case RayTracingPass::TransparentLit: return m_transparentLitTracedPipeline;
        case RayTracingPass::VoxelForward: return m_voxelForwardTracedPipeline;
        case RayTracingPass::VoxelForwardNear: return m_voxelForwardNearTracedPipeline;
        case RayTracingPass::PathTracer:
        case RayTracingPass::Count: break;
        }
        return m_pathTracerPipeline;
    }

    Renderer::RayTracingPassPipelines Renderer::buildRayTracingPassPipelines(bool graphMasks, bool voxels, bool all, bool voxelWorld)
    {
        // One thread each (the GPU driver compiles each variant for 0.5 - 2.5 s: the user's log), built now (nri::PipelineDesc::buildNow:
        // a pipeline built later on the pool would make the first frame that binds it wait).
        // (All of them: a few at a time, the voxel versions are built while the scene is played.)
        std::counting_semaphore<64> places(all ? 5 : 64);
        std::array<std::future<nri::Pipeline>, static_cast<size_t>(RayTracingPass::Count)> builds;
        for (size_t i = 0; i < builds.size(); ++i)
            builds[i] = std::async(std::launch::async, [this, i, graphMasks, voxels, all, voxelWorld, &places]()
            {
                const RayTracingPass pass = static_cast<RayTracingPass>(i);
                if (!all && !hasGraphVariant(pass))
                    return nri::Pipeline{};
                // (made with the first voxel world; the editor's own)
                if (((pass == RayTracingPass::VoxelForward || pass == RayTracingPass::VoxelForwardNear) && !voxelWorld) ||
                    (pass == RayTracingPass::EditorRaycast && !m_isEditor))
                    return nri::Pipeline{};
                // (the path tracer only once it is used: preparePathTracerPipeline)
                if ((pass == RayTracingPass::PathTracer && !m_pathTracerBuilds[0].Used) || (pass == RayTracingPass::PathTracerCompute && !m_pathTracerBuilds[1].Used))
                    return nri::Pipeline{};
                const BuildThreadPriority priority;
                places.acquire();
                struct Leave { std::counting_semaphore<64>& Places; ~Leave() { Places.release(); } } const leave{ places };
                nri::PipelineDesc desc = rayTracingPassDesc(pass, graphMasks, voxels, false);
                desc.buildNow = true;
                return createBuiltPipeline(desc);
            });
        RayTracingPassPipelines pipelines;
        std::exception_ptr error;
        for (size_t i = 0; i < builds.size(); ++i)
        {
            try
            {
                pipelines[i] = builds[i].get();
            }
            catch (...)
            {
                if (!error)
                    error = std::current_exception();
            }
        }
        if (error)
            std::rethrow_exception(error);
        return pipelines;
    }

    void Renderer::installRayTracingPassPipelines(RayTracingPassPipelines pipelines, bool graphMasks, uint64_t masksHash)
    {
        m_device.waitIdle(); // (the pipelines replaced may still be in flight)
        for (size_t i = 0; i < pipelines.size(); ++i)
        {
            // (one not built stays; the path tracer's, not built while it was not used, goes: preparePathTracerPipeline makes it again)
            const RayTracingPass pass = static_cast<RayTracingPass>(i);
            if (pipelines[i] || pass == RayTracingPass::PathTracer || pass == RayTracingPass::PathTracerCompute)
                rayTracingPassPipeline(pass) = std::move(pipelines[i]);
        }
        bakePathTracerShaderTable();
        for (PathTracerBuild& build : m_pathTracerBuilds)
            build.Failed = false; // (other shaders now)
        if (m_rayTracingGraphMasks == graphMasks && m_rayTracingGraphMasksHash == masksHash)
            return;
        m_rayTracingGraphMasks = graphMasks;
        m_rayTracingGraphMasksHash = masksHash;
        NOX_CORE_INFO(graphMasks ? "Material graphs: ray tracing uses the graphs (Opacity Mask in shadows, AO, reflections, GI and the path tracer; the surface at reflection, GI and path tracer hits)"
                                 : "Material graphs: the ray tracing passes use the materials' own values again (no graph built)");
    }

    void Renderer::createRayTracingPass(RayTracingPass pass, bool forceCompile)
    {
        if (!m_rayTracingReady)
            return;
        rayTracingPassPipeline(pass) =
            m_device.createPipeline(rayTracingPassDesc(pass, hasGraphVariant(pass) && m_rayTracingGraphMasks, m_rayTracingVoxels, forceCompile), m_shaderCompiler.handle());
    }

    nri::Pipeline Renderer::createRayTracingHelper(nri::PipelineDesc desc)
    {
        if (m_rayTracingReady)
            return m_device.createPipeline(desc, m_shaderCompiler.handle());
        // On prepareRayTracing's thread: built here, so that nothing waits for it once it is used.
        desc.buildNow = true;
        return createBuiltPipeline(desc);
    }

    void Renderer::createRayTracingHelpers()
    {
        createNRDGuidesPipeline(false);
        createPathTracerPipeline(false);
        createDDGIPipelines(false);
        createScreenProbePipelines(false);
        createRTUpsamplePipelines(false);
        createReSTIRGIPipelines(false);
        createReSTIRDIPipelines(false);
        createReSTIRPTPipelines(false);
        createEmissiveGridPipelines();
    }

    void Renderer::prepareRayTracing()
    {
        if (m_rayTracingReady || m_rayTracingFailed || !isRayTracingAvailable())
            return;
        if (m_customLitBuild) // (its pipelines first: the traced versions of what it makes are built below)
            return;
        // What the scene and the project need of it now.
        const bool graphMasks = m_gbufferGraphPipelines && GraphsUseRayTracing(m_materialGraphPrograms) &&
                                std::all_of(CustomLitShaders::RayTracingMaskVariants().begin(), CustomLitShaders::RayTracingMaskVariants().end(),
                                            [](const CustomLitShaders::RayTracingMaskVariant& variant) { return ShaderSourceAvailable(variant.Variant); });
        const uint64_t masksHash = graphMasks ? rayTracingGraphsHash() : 0;
        const bool voxels = m_voxelRayTracing && m_voxelVisibility != VoxelVisibility::ChunkMeshes && m_voxelSubmission.World;
        const bool voxelWorld = m_voxelPipelinesCreated;
        if (m_rayTracingPreparation)
        {
            RayTracingPreparation& done = *m_rayTracingPreparation;
            if (done.Task.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return;
            try
            {
                done.Task.get();
            }
            catch (const std::exception& error)
            {
                NOX_CORE_ERROR("Ray tracing: its shaders could not be built, the picture stays without it ({})", error.what());
                m_rayTracingFailed = true;
                m_rayTracingPreparation.reset();
                m_qualityWhenReady = RenderQuality::Custom;
                applyRayTracingState();
                return;
            }
            // (Another scene or other materials meanwhile: again for those. What is the same comes from the cache.)
            if (done.GraphMasks == graphMasks && done.GraphMasksHash == masksHash && done.Voxels == voxels && done.VoxelWorld == voxelWorld &&
                done.CustomLitVersion == m_customLitStatus.Version)
            {
                m_rayTracingReady = true;
                m_rayTracingVoxels = voxels;
                installRayTracingPassPipelines(std::move(done.Passes), graphMasks, masksHash);
                m_customLitTracedPipeline = std::move(done.CustomLit);
                m_transparentLitCustomTracedPipeline = std::move(done.TransparentLitCustom);
                NOX_CORE_INFO("Ray tracing: ready after {:.1f} s", std::chrono::duration<double>(std::chrono::steady_clock::now() - done.Began).count());
                m_rayTracingPreparation.reset();
                createDenoiser();
                applyRayTracingState();
                if (m_qualityWhenReady != RenderQuality::Custom)
                {
                    const ProjectRendererSettings settings = m_settingsWhenReady;
                    ApplyQualityPreset(std::exchange(m_qualityWhenReady, RenderQuality::Custom));
                    ApplyProjectRendererSettings(settings);
                }
                return;
            }
        }
        auto preparation = std::make_unique<RayTracingPreparation>();
        preparation->Began = m_rayTracingPreparation ? m_rayTracingPreparation->Began : std::chrono::steady_clock::now();
        preparation->GraphMasks = graphMasks;
        preparation->GraphMasksHash = masksHash;
        preparation->Voxels = voxels;
        preparation->VoxelWorld = voxelWorld;
        preparation->CustomLitVersion = m_customLitStatus.Version;
        const bool customLit = static_cast<bool>(m_customLitPipeline);
        const bool customForward = static_cast<bool>(m_transparentLitCustomPipeline);
        const bool forwardGraphs = m_customLitStatus.GraphCount > 0;
        if (voxels && !m_shadersInPack) // (a packaged game's are in its pack)
            CustomLitShaders::WriteVoxelRayVariants();
        if (!m_rayTracingPreparation)
            NOX_CORE_INFO("Ray tracing: preparing it (switched on for the first time); the picture stays as it is until it is ready");
        preparation->Task = std::async(std::launch::async, [this, target = preparation.get(), graphMasks, voxels, voxelWorld, customLit, customForward, forwardGraphs]()
        {
            // (Every member these write is read by the frames only once ray tracing is ready.)
            std::future<void> helpers = std::async(std::launch::async, [this]() { createRayTracingHelpers(); });
            target->Passes = buildRayTracingPassPipelines(graphMasks, voxels, true, voxelWorld);
            if (customLit)
                target->CustomLit = buildCustomLitDeferredPipeline(false, true, voxels);
            if (customForward)
                target->TransparentLitCustom = buildCustomLitForwardPipeline(false, forwardGraphs, "fragMain", true, voxels);
            helpers.get();
        });
        m_rayTracingPreparation = std::move(preparation);
    }

    void Renderer::updateRayTracingGraphMasks(bool wanted)
    {
        if (!m_rayTracingReady) // (prepareRayTracing builds the passes for the graphs there are then)
            return;
        // Created again only when something they compile from changed: whether the masks are on, or the masks' text.
        const uint64_t hash = wanted ? rayTracingGraphsHash() : 0;
        if (wanted == m_rayTracingGraphMasks && hash == m_rayTracingGraphMasksHash)
            return;
        // A variant that cannot be built (a packaged game whose shader cache lacks it -- the user's crash: "No precompiled binary for
        // .../ReSTIRDIFinalShadingGraphMask.slang and slang.dll is not available") must not end the game: the passes keep the variants
        // without the graphs (the materials' own values in ray tracing), or, if those fail too, the pipelines they have.
        try
        {
            installRayTracingPassPipelines(buildRayTracingPassPipelines(wanted, m_rayTracingVoxels, false), wanted, hash);
            return;
        }
        catch (const std::exception& e)
        {
            NOX_CORE_ERROR("Material graphs: the ray tracing passes' {} variants could not be built ({})", wanted ? "graph" : "plain", e.what());
        }
        if (!wanted || !m_rayTracingGraphMasks)
            return;
        try
        {
            installRayTracingPassPipelines(buildRayTracingPassPipelines(false, m_rayTracingVoxels, false), false, 0);
        }
        catch (const std::exception& e)
        {
            NOX_CORE_ERROR("Material graphs: the ray tracing passes' plain variants could not be built either ({}); they keep the pipelines "
                           "they had", e.what());
        }
    }

    bool Renderer::wantVoxelRays() const
    {
        return m_voxelRayTracing && m_voxelVisibility != VoxelVisibility::ChunkMeshes && m_voxelSubmission.World && m_voxelSubmission.World->IsReady() &&
               IsSceneTlasUsed();
    }

    void Renderer::updateVoxelRayVariants()
    {
        // The voxel versions while a voxel world is traced; they stay while one is there (ray tracing switched off and on again), a scene
        // without one runs the plain passes.
        const bool voxelScene = m_voxelRayTracing && m_voxelVisibility != VoxelVisibility::ChunkMeshes && m_voxelSubmission.World;
        const bool wanted = wantVoxelRays() || (m_rayTracingVoxels && voxelScene);
        if (!m_rayTracingReady || m_customLitBuild) // (it builds some of the same passes for the version in use: one after the other)
            return;
        if (m_voxelVariantBuild)
        {
            VoxelVariantBuild& build = *m_voxelVariantBuild;
            if (build.Task.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return;
            try
            {
                VoxelVariantBuild::Result result = build.Task.get();
                // (Material graphs built or removed, or another scene meanwhile: not what is wanted now, begun again below if it still is.)
                const bool current = build.Voxels == wanted && build.GraphMasks == m_rayTracingGraphMasks && build.GraphMasksHash == m_rayTracingGraphMasksHash &&
                                     static_cast<bool>(result.CustomLit) == static_cast<bool>(m_customLitTracedPipeline) &&
                                     static_cast<bool>(result.TransparentLitCustom) == static_cast<bool>(m_transparentLitCustomTracedPipeline);
                if (current)
                {
                    m_rayTracingVoxels = build.Voxels;
                    installRayTracingPassPipelines(std::move(result.Passes), build.GraphMasks, build.GraphMasksHash);
                    if (result.CustomLit)
                        m_customLitTracedPipeline = std::move(result.CustomLit);
                    if (result.TransparentLitCustom)
                        m_transparentLitCustomTracedPipeline = std::move(result.TransparentLitCustom);
                    NOX_CORE_INFO("Voxel World: the ray tracing passes run their {} versions (ready after {:.1f} s)", m_rayTracingVoxels ? "voxel" : "plain",
                                  std::chrono::duration<double>(std::chrono::steady_clock::now() - build.Began).count());
                }
            }
            catch (const std::exception& e)
            {
                m_voxelVariantsFailed = true;
                NOX_CORE_ERROR("Voxel World: the ray tracing passes' {} versions could not be built, {} ({})", build.Voxels ? "voxel" : "plain",
                               build.Voxels ? "rays pass through the voxels" : "they keep the voxel ones", e.what());
            }
            m_voxelVariantBuild.reset();
        }
        if (wanted == m_rayTracingVoxels || m_voxelVariantsFailed)
            return;
        if (wanted && !m_shadersInPack) // (a packaged game's are in its pack)
            CustomLitShaders::WriteVoxelRayVariants();
        VoxelVariantBuild& build = m_voxelVariantBuild.emplace();
        build.Began = std::chrono::steady_clock::now();
        build.Voxels = wanted;
        build.GraphMasks = m_rayTracingGraphMasks;
        build.GraphMasksHash = m_rayTracingGraphMasksHash;
        build.Task = std::async(std::launch::async, [this, voxels = wanted, graphs = m_rayTracingGraphMasks, customLit = static_cast<bool>(m_customLitTracedPipeline),
                                                     customForward = static_cast<bool>(m_transparentLitCustomTracedPipeline), forwardGraphs = m_customLitStatus.GraphCount > 0]()
        {
            const BuildThreadPriority priority;
            VoxelVariantBuild::Result result;
            result.Passes = buildRayTracingPassPipelines(graphs, voxels, true, true);
            if (customLit)
                result.CustomLit = buildCustomLitDeferredPipeline(false, true, voxels);
            if (customForward)
                result.TransparentLitCustom = buildCustomLitForwardPipeline(false, forwardGraphs, "fragMain", true, voxels);
            return result;
        });
    }

    void Renderer::waitForCustomLitBuild()
    {
        // Until no build runs or waits (a game's start: its first frame lit as it should be; the renderer's shutdown).
        while (m_customLitBuild)
        {
            m_customLitBuild->Task.wait();
            pollCustomLitBuild();
        }
    }

    void Renderer::LoadPackagedCustomLitShaders()
    {
        // A packaged game: the generated sources and their binaries came with it (GamePackager copies shaders/ beside the executable),
        // the manifest says which Material Shader each slot is.
        std::vector<std::string> paths = CustomLitShaders::ReadManifest();
        const size_t shaderCount = static_cast<size_t>(std::count_if(paths.begin(), paths.end(), [](const std::string& path) { return !path.empty(); }));
        m_customLitPaths = std::move(paths);
        m_customLitStatus.ShaderCount = shaderCount;
        // The material graphs: their slots from the manifest, their parameter layouts compiled again from the graphs in the pack
        // (CompileMaterialGraph is deterministic: the layout the shipped shader was generated with).
        m_materialGraphPaths = CustomLitShaders::ReadGraphManifest();
        m_materialGraphPrograms.clear();
        for (const std::string& path : m_materialGraphPaths)
        {
            if (path.empty())
                continue;
            const AssetHandle handle = AssetManager::FindHandleByPath(path, AssetType::MaterialGraph);
            const Ref<NodeGraphAsset> asset = handle != 0 ? AssetManager::GetAsset<NodeGraphAsset>(handle) : nullptr;
            if (!asset)
            {
                NOX_CORE_ERROR("Material graph {}: not in the game's assets (its materials keep their own values)", path);
                continue;
            }
            MaterialGraphProgram program = CompileMaterialGraph(asset->Graph);
            if (program.Valid)
                m_materialGraphPrograms.emplace(path, std::move(program));
        }
        m_customLitStatus.GraphCount = m_materialGraphPrograms.size();
        const bool sourcesShipped = ShaderSourceAvailable(CustomLitShaders::ForwardRasterSourcePath()) &&
                                    (shaderCount == 0 || ShaderSourceAvailable(CustomLitShaders::DeferredRasterSourcePath())) &&
                                    (m_customLitStatus.GraphCount == 0 || (ShaderSourceAvailable(CustomLitShaders::GBufferSourcePath()) &&
                                                                           ShaderSourceAvailable(CustomLitShaders::VisibilitySourcePath())));
        if ((shaderCount > 0 || m_customLitStatus.GraphCount > 0) && sourcesShipped)
        {
            m_device.waitIdle();
            // (the ray tracing passes' mask variants shipped with their binaries when the editor had built them)
            const bool variantsShipped = std::all_of(CustomLitShaders::RayTracingMaskVariants().begin(), CustomLitShaders::RayTracingMaskVariants().end(),
                                                     [](const CustomLitShaders::RayTracingMaskVariant& variant) { return ShaderSourceAvailable(variant.Variant); });
            const bool wantsRayMasks = m_customLitStatus.GraphCount > 0 && variantsShipped && GraphsUseRayTracing(m_materialGraphPrograms);
            const uint64_t masksHash = wantsRayMasks ? rayTracingGraphsHash() : 0;
            const bool needRayBuild = m_rayTracingReady && wantsRayMasks && (!m_rayTracingGraphMasks || masksHash != m_rayTracingGraphMasksHash);

            // Overlap the ray-tracing GraphMask builds with createCustomLitPipelines so they compile in parallel on first run.
            std::future<RayTracingPassPipelines> rayTask;
            if (needRayBuild)
                rayTask = std::async(std::launch::async, [this]() { return buildRayTracingPassPipelines(true, m_rayTracingVoxels, false); });

            createCustomLitPipelines(false);

            if (rayTask.valid())
            {
                try
                {
                    RayTracingPassPipelines pipelines = rayTask.get();
                    if (m_gbufferGraphPipelines)
                        installRayTracingPassPipelines(std::move(pipelines), true, masksHash);
                    else
                        updateRayTracingGraphMasks(false);
                }
                catch (const std::exception& e)
                {
                    NOX_CORE_ERROR("Material graphs: the ray tracing passes' graph variants could not be built ({})", e.what());
                    updateRayTracingGraphMasks(false);
                }
            }
            else
            {
                updateRayTracingGraphMasks(m_gbufferGraphPipelines && wantsRayMasks);
            }
        }
        ++m_customLitStatus.Version;
        m_gpuMaterialsDirty = true;
    }

    void Renderer::InitializeCustomLitShaders(bool wait)
    {
        bool complete = true;
        std::vector<CustomLitSource> sources = CustomLitShaders::GatherProjectSources(complete);
        bool graphsComplete = true;
        std::vector<ProjectMaterialGraph> graphs = GatherProjectMaterialGraphs(graphsComplete);
        // A packaged game (its assets in a mounted pack, VirtualFileSystem.h) uses what it shipped: the manifest and the binaries -- its
        // pack holds no Material Shader to compile, and its registry may list none. Else (the editor, a development run with the
        // project's files) every Material Shader readable on disk and a compiler here: generated from the sources.
        const bool packaged = VFS::HasMounts();
        if (!packaged && complete && graphsComplete && m_shaderCompiler.canCompile())
        {
            waitForCustomLitBuild(); // (another project's build)
            m_customLitRequestedPaths.clear(); // (a project opened: its own slots)
            m_materialGraphRequestedPaths.clear();
            m_customLitPending.reset();
            SetCustomLitShaders(sources, graphs);
            if (wait)
                waitForCustomLitBuild();
        }
        else
            LoadPackagedCustomLitShaders();
    }

    uint32_t Renderer::GetCustomLitSlot(const std::string& path) const
    {
        if (path.empty() || !m_customLitPipeline)
            return 0xFFFFFFFFu;
        const auto found = std::find(m_customLitPaths.begin(), m_customLitPaths.end(), path);
        if (found != m_customLitPaths.end())
            return static_cast<uint32_t>(found - m_customLitPaths.begin());
        // A renamed or moved Material Shader: the material still names its old path, which the registry keeps as an alias (FormerPaths).
        const AssetHandle shader = AssetManager::FindHandleByPath(path, AssetType::MaterialShader);
        if (shader == 0)
            return 0xFFFFFFFFu;
        for (size_t slot = 0; slot < m_customLitPaths.size(); ++slot)
        {
            if (!m_customLitPaths[slot].empty() && AssetManager::FindHandleByPath(m_customLitPaths[slot], AssetType::MaterialShader) == shader)
                return static_cast<uint32_t>(slot);
        }
        return 0xFFFFFFFFu;
    }

    uint32_t Renderer::GetMaterialGraphSlot(const std::string& path, const MaterialGraphProgram** program) const
    {
        if (program)
            *program = nullptr;
        if (path.empty() || !m_gbufferGraphPipelines)
            return 0xFFFFFFFFu;
        auto slotOf = [&](const std::string& graphPath) -> uint32_t
        {
            const auto compiled = m_materialGraphPrograms.find(graphPath);
            if (compiled == m_materialGraphPrograms.end())
                return 0xFFFFFFFFu; // (it does not compile: no case in the shader)
            const auto found = std::find(m_materialGraphPaths.begin(), m_materialGraphPaths.end(), graphPath);
            if (found == m_materialGraphPaths.end())
                return 0xFFFFFFFFu;
            if (program)
                *program = &compiled->second;
            return static_cast<uint32_t>(found - m_materialGraphPaths.begin());
        };
        const uint32_t slot = slotOf(path);
        if (slot != 0xFFFFFFFFu)
            return slot;
        // A renamed or moved graph: the material still names its old path, which the registry keeps as an alias (FormerPaths).
        const AssetHandle graph = AssetManager::FindHandleByPath(path, AssetType::MaterialGraph);
        if (graph == 0)
            return 0xFFFFFFFFu;
        for (const std::string& graphPath : m_materialGraphPaths)
        {
            if (!graphPath.empty() && AssetManager::FindHandleByPath(graphPath, AssetType::MaterialGraph) == graph)
                return slotOf(graphPath);
        }
        return 0xFFFFFFFFu;
    }
}

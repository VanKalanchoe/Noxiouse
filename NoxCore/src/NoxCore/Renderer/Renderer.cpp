#include "Renderer.h"
#include "NoxCore/Voxel/VoxelSceneWorld.h"
#include "NoxCore/Renderer/ShaderCook.h"
#include "NoxCore/Renderer/Font.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Math/Math.h"
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_loadso.h>
#include "NoxCore/Project/ProjectRendererSettings.h"
#include <Rtxdi/GI/ReSTIRGI.h>
#include <Rtxdi/PT/ReSTIRPT.h>
#include <Rtxdi/RtxdiUtils.h>

#include <iostream>
#include <algorithm> // Necessary for std::clamp
#include <unordered_set>
#include <cfloat>
#include <chrono>
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Core/EngineFolder.h"
#include <cmath>
#include <fstream>
#include <cctype>
#include <unordered_map>
#include <random>

#define TINYOBJLOADER_IMPLEMENTATION
#include <tiny_obj_loader.h>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/Material.h"
#include "NoxCore/Asset/MeshImporter.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/Hash.h"
#include <NoxUI/Rendering/UIGlyphCache.h>
#include "NoxCore/Profiling/Profiler.h"
#include <NoxTasks/JobSystem.h>
#include "NoxCore/Utils/PlatformUtils.h"
#include "Passes/FrameGraphResources.h"

#include <NoxUI/Backends/noxui_impl_noxrhi.h>
#include <NoxUI/Rendering/UIFont.h>
#include <NoxUI/Rendering/UISvg.h>
#include <NoxUI/Widgets/UILottie.h>
#include <NoxUI/Widgets/UIVideo.h>
#if NOX_HAS_NOXUI_FFMPEG
#include <NoxUI/Backends/noxui_video_ffmpeg.h>
#endif
#include "NoxCore/Core/VirtualFileSystem.h"
#include <stb_image.h>

namespace Nox
{
    namespace
    {
        void NoxRHILogCallback(NriLogLevel level, const char* message, void*)
        {
            if (!message)
                return;
            switch (level)
            {
            case NRI_LOG_INFO:  NOX_CORE_INFO("[NoxRHI] {}", message); break;
            case NRI_LOG_WARN:  NOX_CORE_WARN("[NoxRHI] {}", message); break;
            case NRI_LOG_ERROR: NOX_CORE_ERROR("[NoxRHI] {}", message); break;
            }
        }

        void NoxRGLogCallback(nri::RGLogLevel level, std::string_view message, void*)
        {
            switch (level)
            {
            case nri::RGLogLevel::Info:  NOX_CORE_INFO("[RenderGraph] {}", message); break;
            case nri::RGLogLevel::Warn:  NOX_CORE_WARN("[RenderGraph] {}", message); break;
            case nri::RGLogLevel::Error: NOX_CORE_ERROR("[RenderGraph] {}", message); break;
            }
        }

        class NoxTasksRGDispatcher final : public nri::RGTaskDispatcher
        {
        public:
            uint32_t GetWorkerCount() const override
            {
                return std::max(1u, NoxTasks::JobSystem::Get().GetWorkerCount());
            }

            void RunTasks(std::string_view name, std::span<const uint32_t> exclusiveMasks,
                          const std::function<void(uint32_t index)>& task) override
            {
                (void)name;
                const uint32_t count = static_cast<uint32_t>(exclusiveMasks.size());
                if (count <= 1)
                {
                    if (count == 1)
                        task(0);
                    return;
                }
                // Run non-conflicting chunks in parallel via NoxTasks::JobSystem, serializing only conflicting exclusive masks.
                bool anyExclusive = false;
                for (uint32_t m : exclusiveMasks)
                {
                    if (m != 0) { anyExclusive = true; break; }
                }
                if (!anyExclusive)
                {
                    NoxTasks::JobSystem::Get().Dispatch(count, 1, [&](uint32_t i)
                    {
                        task(i);
                    });
                    return;
                }
                for (uint32_t i = 0; i < count; ++i)
                    task(i);
            }
        };

        NoxTasksRGDispatcher& GetRGTaskDispatcher()
        {
            static NoxTasksRGDispatcher s_Dispatcher;
            return s_Dispatcher;
        }

        nri::RGProfilerHooks MakeRGProfilerHooks()
        {
            nri::RGProfilerHooks hooks{};
#if NOX_PROFILING_ENABLED
            hooks.RegisterNamedScope = [](const char* name, void*) -> uint32_t
            {
                return Profiler::Get().RegisterNamedScope(name ? name : "");
            };
            hooks.BeginGpuFrame = [](uint32_t frameSlot, void*)
            {
                Profiler::Get().BeginGpuFrame(frameSlot);
            };
            hooks.RecordGpuFrameBegin = [](nri::CommandBuffer& cmd, void*)
            {
                Profiler::Get().RecordGpuFrameBegin(cmd);
            };
            hooks.RecordGpuFrameEnd = [](nri::CommandBuffer& cmd, void*)
            {
                Profiler::Get().RecordGpuFrameEnd(cmd);
            };
            hooks.EndGpuFrame = [](std::span<void* const> chunkContexts, void*)
            {
                std::vector<GpuScopeContext> moved;
                moved.reserve(chunkContexts.size());
                for (void* raw : chunkContexts)
                {
                    if (raw)
                        moved.push_back(std::move(*static_cast<GpuScopeContext*>(raw)));
                }
                Profiler::Get().EndGpuFrame(moved);
            };
            hooks.CreateChunkContext = [](void*) -> void*
            {
                return new GpuScopeContext();
            };
            hooks.DestroyChunkContext = [](void* chunkContext, void*)
            {
                delete static_cast<GpuScopeContext*>(chunkContext);
            };
            hooks.SetChunkContextAsyncCompute = [](void* chunkContext, bool asyncCompute, void*)
            {
                if (chunkContext)
                    static_cast<GpuScopeContext*>(chunkContext)->SetAsyncCompute(asyncCompute);
            };
            hooks.BeginCpuZone = [](uint32_t scopeId, const char*, void*)
            {
                Profiler::Get().BeginCpuScope(scopeId);
            };
            hooks.EndCpuZone = [](uint32_t scopeId, void*)
            {
                Profiler::Get().EndCpuScope(scopeId);
            };
            hooks.BeginGpuZone = [](void* chunkContext, nri::CommandBuffer& cmd, uint32_t scopeId, const char*, void*)
            {
                if (chunkContext)
                    Profiler::Get().BeginGpuScope(*static_cast<GpuScopeContext*>(chunkContext), cmd, scopeId);
            };
            hooks.EndGpuZone = [](void* chunkContext, nri::CommandBuffer& cmd, void*)
            {
                if (chunkContext)
                    Profiler::Get().EndGpuScope(*static_cast<GpuScopeContext*>(chunkContext), cmd);
            };
            hooks.BeginGpuStatistics = [](void* chunkContext, nri::CommandBuffer& cmd, uint32_t scopeId, void*)
            {
                if (chunkContext)
                    Profiler::Get().BeginGpuStatistics(*static_cast<GpuScopeContext*>(chunkContext), cmd, scopeId);
            };
            hooks.EndGpuStatistics = [](void* chunkContext, nri::CommandBuffer& cmd, void*)
            {
                if (chunkContext)
                    Profiler::Get().EndGpuStatistics(*static_cast<GpuScopeContext*>(chunkContext), cmd);
            };
#endif
            return hooks;
        }
    }
    AssetHandle FindTextureAsset(const std::string& texturePath)
    {
        if (texturePath.empty())
            return 0;

        static std::unordered_map<std::string, AssetHandle> textureCache;

        // Keyed on the raw material path first: the path conversion below can hit the disk, and this
        // runs for every textured draw whose descriptor slot isn't cached.
        static std::unordered_map<std::string, AssetHandle> rawPathCache;
        if (auto rawCached = rawPathCache.find(texturePath); rawCached != rawPathCache.end())
            return rawCached->second;

        std::filesystem::path sourcePath(texturePath);
        if (sourcePath.is_absolute())
        {
            // Material paths are built from the asset directory string, so the lexical form almost
            // always works; std::filesystem::relative (disk access) is only the fallback.
            std::filesystem::path lexical = sourcePath.lexically_normal().lexically_relative(
                Project::GetActiveAssetDirectory().lexically_normal());
            if (!lexical.empty() && *lexical.begin() != "..")
            {
                sourcePath = lexical;
            }
            else
            {
                std::error_code ec;
                sourcePath = std::filesystem::relative(
                    sourcePath,
                    Project::GetActiveAssetDirectory(),
                    ec
                );



                if (ec)
                    return 0;
            }
        }

        std::string parentFolder = sourcePath.parent_path().filename().string();
        std::transform(parentFolder.begin(), parentFolder.end(), parentFolder.begin(),
                       [](unsigned char character) { return static_cast<char>(std::tolower(character)); });

        std::filesystem::path cookedPath = sourcePath;
        if (parentFolder == "textures")
            cookedPath.replace_extension(".ntex");
        else
            cookedPath = sourcePath.parent_path() / "Textures" /
                (sourcePath.stem().string() + ".ntex");

        const std::string cacheKey = cookedPath.generic_string();
        auto cached = textureCache.find(cacheKey);
        if (cached != textureCache.end())
        {
            rawPathCache.emplace(texturePath, cached->second);
            return cached->second;
        }

        // The registry's path index (the cooked file, else the source it was imported from) instead of a walk over every entry.
        AssetHandle handle = AssetManager::FindHandleByPath(cookedPath, AssetType::Texture2D);
        if (handle == 0)
            handle = AssetManager::FindHandleByPath(sourcePath, AssetType::Texture2D);
        if (handle != 0)
        {
            textureCache.emplace(cacheKey, handle);
            rawPathCache.emplace(texturePath, handle);
        }
        return handle;
    }

    // MaterialData stores source paths, while the renderer needs the bindless descriptor slot.
    // Resolved once per path. When a texture is unloaded its slot is recycled for the next texture,
    // so entries pointing at that slot must be dropped or they'd draw the wrong image.
    static std::unordered_map<std::string, int> s_TextureDescriptorCache;

    // Paths with no texture asset. Without this, every such path re-ran the whole lookup every
    // frame. Only valid while the asset registry hasn't changed size (a new import may resolve it).
    static std::unordered_set<std::string> s_TextureDescriptorMisses;
    // Tail image slots of the registered virtual textures (§5.12.2): their material texture index carries MaterialTextureVirtual.
    static std::unordered_set<uint32_t> s_VirtualTextureSlots;
    static size_t s_TextureDescriptorMissesRegistrySize = 0;
    // RegisterEngineTexture's textures by name (released in ~Renderer, before the device).
    static std::unordered_map<std::string, Ref<Texture2D>> s_EngineTextures;

    void RegisterEngineTexture(const std::string& name, Ref<Texture2D> texture)
    {
        if (texture)
            s_EngineTextures[name] = std::move(texture);
        else
            s_EngineTextures.erase(name);
        // Materials that named it are packed again with its slot (or without it).
        s_TextureDescriptorCache.erase(name);
        s_TextureDescriptorMisses.erase(name);
        Renderer::OnTextureSettingsChanged();
    }

    uint64_t Renderer::GetDeviceLocalAllocatedBytes()
    {
        uint64_t bytes = 0;
        if (s_Instance)
        {
            for (const nri::MemoryHeapStats& heap : s_Instance->m_memoryHeapStats)
            {
                if (heap.deviceLocal)
                    bytes += heap.allocationBytes;
            }
        }
        return bytes;
    }

    uint64_t Renderer::GetDeviceLocalMemoryUsage()
    {
        uint64_t usage = 0;
        if (s_Instance)
        {
            for (const nri::MemoryHeapStats& heap : s_Instance->m_memoryHeapStats)
            {
                if (heap.deviceLocal)
                    usage += heap.usage;
            }
        }
        return usage;
    }

    void Renderer::InvalidateTextureDescriptorSlots(const std::vector<uint32_t>& slots)
    {
        if (slots.empty())
            return;

        std::erase_if(s_TextureDescriptorCache, [&](const auto& entry)
        {
            return std::find(slots.begin(), slots.end(), static_cast<uint32_t>(entry.second) & ~shaderio::MaterialTextureFlags) != slots.end();
        });

        // GPU materials may still point at the freed slots.
        if (s_Instance)
            s_Instance->m_gpuMaterialsDirty = true;
    }

    void Renderer::OnTextureSettingsChanged()
    {
        s_TextureDescriptorCache.clear();
        if (s_Instance)
        {
            s_Instance->m_gpuMaterialsDirty = true;
            s_Instance->m_voxels.TexturesPending = true; // (block textures resolved again: VoxelPasses compares and uploads)
        }
    }

    // The flags a texture asset's settings add to its material texture index (Nearest: its Filter).
    static uint32_t MaterialTextureSettingFlags(AssetHandle handle)
    {
        return handle != 0 && AssetManager::GetMetadata(handle).TextureSpec.filter == TextureFilter::Nearest ? shaderio::MaterialTextureNearest : 0u;
    }

    // Main thread. Returns true when the misses were dropped (the registry changed, a missing texture may exist now).
    static bool RefreshTextureDescriptorMisses()
    {
        const size_t registrySize = AssetManager::GetAssetCount();
        if (registrySize == s_TextureDescriptorMissesRegistrySize)
            return false;

        s_TextureDescriptorMisses.clear();
        s_TextureDescriptorMissesRegistrySize = registrySize;
        return true;
    }

    // Main thread: resolves the texture (requesting its load), filling the caches.
    static int GetTextureIndex(const std::string& path)
    {
        if (path.empty())
            return -1;

        auto& descriptorCache = s_TextureDescriptorCache;
        auto cached = descriptorCache.find(path);
        if (cached != descriptorCache.end())
            return cached->second;

        // The engine's own textures (RegisterEngineTexture): no registry entry.
        if (auto engine = s_EngineTextures.find(path); engine != s_EngineTextures.end())
        {
            const int descriptorIndex = static_cast<int>(engine->second->GetDescriptorIndexSlot());
            descriptorCache.emplace(path, descriptorIndex);
            return descriptorIndex;
        }

        // Misses are refreshed once per frame (Renderer::BindGpuScene), so re-packing follows a registry change.
        if (s_TextureDescriptorMisses.contains(path))
            return -1;

        AssetHandle handle = FindTextureAsset(path);
        if (handle == 0)
        {
            s_TextureDescriptorMisses.insert(path);
            return -1;
        }

        // Loads in the background: the material draws without it until Renderer::MarkTexturesLoaded re-packs it.
        const AssetState state = AssetManager::RequestAsset(handle);
        if (state == AssetState::Loading)
            return -1;
        const Texture2D* texture = state == AssetState::Ready ? AssetManager::FindLoadedAsset<Texture2D>(handle) : nullptr;
        if (!texture)
        {
            s_TextureDescriptorMisses.insert(path);
            return -1;
        }

        const uint32_t slot = texture->GetDescriptorIndexSlot();
        const int descriptorIndex = static_cast<int>((s_VirtualTextureSlots.contains(slot) ? slot | shaderio::MaterialTextureVirtual : slot) |
                                                     MaterialTextureSettingFlags(handle));
        descriptorCache.emplace(path, descriptorIndex);
        return descriptorIndex;
    }

    uint32_t Renderer::GetMaterialTextureIndex(const Texture2D& texture)
    {
        const uint32_t slot = texture.GetDescriptorIndexSlot();
        return s_VirtualTextureSlots.contains(slot) ? slot | shaderio::MaterialTextureVirtual : slot;
    }

    // A texture asset's bindless slot (with the virtual flag), its load requested; 0xFFFFFFFF while it loads or when it is not a texture.
    static uint32_t TextureSlotOfAsset(AssetHandle handle, bool& pending, std::vector<Ref<Asset>>& held)
    {
        if (handle == 0 || !AssetManager::IsAssetHandleValid(handle))
            return 0xFFFFFFFFu;
        const AssetState state = AssetManager::RequestAsset(handle);
        if (state == AssetState::Loading)
        {
            pending = true;
            return 0xFFFFFFFFu;
        }
        Texture2D* texture = state == AssetState::Ready ? AssetManager::FindLoadedAsset<Texture2D>(handle) : nullptr;
        if (!texture)
            return 0xFFFFFFFFu;
        held.push_back(Ref<Asset>(texture)); // (a slot in use is never freed: the asset stays loaded while the materials hold it)
        const uint32_t slot = texture->GetDescriptorIndexSlot();
        return (s_VirtualTextureSlots.contains(slot) ? slot | shaderio::MaterialTextureVirtual : slot) | MaterialTextureSettingFlags(handle);
    }

    void Renderer::CollectAssetReferences(std::unordered_set<AssetHandle>& outHandles) const
    {
        outHandles.insert(m_voxels.WantedTextures.begin(), m_voxels.WantedTextures.end());
    }

    std::vector<Voxel::Gpu::Material> Renderer::resolveVoxelBlockTextures(const Voxel::VoxelSceneWorld& world, bool& pending,
                                                                         std::vector<Ref<Asset>>& held, std::vector<AssetHandle>& wanted)
    {
        pending = false;
        held.clear();
        wanted.clear();
        std::vector<Voxel::Gpu::Material> materials = world.Materials();
        const Voxel::VoxelMaterialTable& table = world.MaterialTable();
        for (size_t id = 0; id < materials.size() && id < table.Size(); ++id)
        {
            const Voxel::VoxelMaterial& source = table.Get(static_cast<Voxel::MaterialId>(id));
            if (source.TopTexture == 0 && source.SideTexture == 0 && source.BottomTexture == 0)
                continue;
            for (const AssetHandle handle : { source.TopTexture, source.SideTexture, source.BottomTexture })
                if (handle != 0)
                    wanted.push_back(handle);
            // Top and Bottom fall back to Side (as the chunk meshes' Voxel::FaceTexture).
            const uint32_t side = TextureSlotOfAsset(source.SideTexture, pending, held);
            const uint32_t top = source.TopTexture != 0 ? TextureSlotOfAsset(source.TopTexture, pending, held) : side;
            const uint32_t bottom = source.BottomTexture != 0 ? TextureSlotOfAsset(source.BottomTexture, pending, held) : side;
            materials[id].TopTexture = top;
            materials[id].SideTexture = side;
            materials[id].BottomTexture = bottom;
        }
        return materials;
    }

    // Whether GetTextureIndex gave none because the texture is still loading (not: no texture, or none there).
    static bool IsTextureStillLoading(const std::string& path, uint32_t textureIndex)
    {
        return textureIndex == 0xFFFFFFFFu && !path.empty() && !s_TextureDescriptorMisses.contains(path);
    }

    // Main thread (resolves textures and requests their loads).
    static shaderio::GpuMaterial PackMaterial(const MaterialData& material)
    {
        shaderio::GpuMaterial packed{};
        packed.workflow = material.Workflow;
        packed.diffuseFactor = material.DiffuseFactor;
        packed.specularFactor = material.SpecularFactor;
        packed.baseColorFactor = (material.Workflow == 1.0f) ? material.DiffuseFactor : material.BaseColorFactor;
        packed.baseColorTextureIndex = GetTextureIndex(material.BaseColorTexturePath);
        packed.baseColorTextureSet = material.BaseColorTextureSet;
        packed.metallicFactor = material.MetallicFactor;
        packed.roughnessFactor = material.RoughnessFactor;
        packed.metallicRoughnessTextureIndex = GetTextureIndex(material.MetallicRoughnessTexturePath);
        packed.physicalDescriptorTextureSet = material.PhysicalDescriptorTextureSet;
        packed.normalTextureIndex = GetTextureIndex(material.NormalTexturePath);
        packed.normalTextureSet = material.NormalTextureSet;
        packed.occlusionTextureIndex = GetTextureIndex(material.OcclusionTexturePath);
        packed.occlusionTextureSet = material.OcclusionTextureSet;
        packed.emissiveFactor = material.EmissiveFactor;
        packed.emissiveTextureIndex = GetTextureIndex(material.EmissiveTexturePath);
        // The glow's texture says where the surface glows, most of it mostly nowhere: dark until it is there, or a whole wall shines for a
        // moment -- and what captures that moment (the light probes) keeps it.
        if (IsTextureStillLoading(material.EmissiveTexturePath, packed.emissiveTextureIndex))
            packed.emissiveFactor = glm::vec3(0.0f);
        // A blended surface's base color texture says where it is see-through: nothing of it until it is there, or a flame's or a glass's
        // whole card stands in the picture as a solid sheet for a moment.
        if (material.Mode == AlphaMode::Blend && IsTextureStillLoading(material.BaseColorTexturePath, packed.baseColorTextureIndex))
            packed.baseColorFactor.a = 0.0f;
        packed.emissiveTextureSet = material.EmissiveTextureSet;
        packed.emissiveStrength = material.emissiveStrength;
        packed.transmissionFactor = material.TransmissionFactor;
        packed.transmissionTextureIndex = GetTextureIndex(material.TransmissionTexturePath);
        packed.transmissionTextureSet = material.TransmissionTextureSet;
        packed.ior = material.IOR;
        packed.thickness = material.Thickness;
        packed.attenuationColor = glm::clamp(material.AttenuationColor, glm::vec3(0.0f), glm::vec3(1.0f));
        packed.attenuationDistance = glm::max(material.AttenuationDistance, 0.0f);
        packed.alphaMode = static_cast<uint32_t>(material.Mode);
        packed.alphaMaskCutoff = material.AlphaMaskCutoff;
        packed.doubleSided = material.DoubleSided ? 1u : 0u;
        packed.shadingModel = static_cast<uint32_t>(material.ShadingModel);
        // The Toon shading model's settings (ToonShading.slang), clamped to what the G-buffer carries (gbuffer_encode_toon).
        packed.toonRampTextureIndex = static_cast<uint32_t>(GetTextureIndex(material.ToonRampTexture.Path));
        packed.toonBands = static_cast<uint32_t>(std::clamp(material.ToonBands, 1, 8));
        packed.toonBandSoftness = std::clamp(material.ToonBandSoftness, 0.0f, 1.0f);
        packed.toonSpecularSize = std::clamp(material.ToonSpecularSize, 0.0f, 1.0f);
        packed.toonSpecularSoftness = std::clamp(material.ToonSpecularSoftness, 0.0f, 1.0f);
        packed.toonSpecularIntensity = std::clamp(material.ToonSpecularIntensity, 0.0f, 8.0f);
        packed.toonRimColor = glm::clamp(material.ToonRimColor, glm::vec3(0.0f), glm::vec3(1.0f));
        packed.toonRimWidth = std::clamp(material.ToonRimWidth, 0.0f, 1.0f);
        packed.toonRimIntensity = std::clamp(material.ToonRimIntensity, 0.0f, 8.0f);
        // The Custom Lit shading model (CustomLitShaders.h): its Material Shader's slot -- none (no such shader, or it did not compile):
        // packed as Default Lit, so the surface is lit rather than black -- and what the material gives the shader.
        packed.customLitSlot = 0xFFFFFFFFu;
        if (material.ShadingModel == MaterialShadingModel::CustomLit)
        {
            // Its Material Shader, else its graph's lighting (Custom Light / Custom Ambient: the graph's slot in the same dispatcher).
            packed.customLitSlot = Renderer::FindCustomLitSlot(material.CustomShader.empty() ? material.SurfaceGraph : material.CustomShader);
            if (packed.customLitSlot == 0xFFFFFFFFu)
                packed.shadingModel = shaderio::ShadingModelDefaultLit;
        }
        packed.customTextureIndex[0] = static_cast<uint32_t>(GetTextureIndex(material.CustomTexture1.Path));
        packed.customTextureIndex[1] = static_cast<uint32_t>(GetTextureIndex(material.CustomTexture2.Path));
        for (int32_t parameter = 0; parameter < MaterialCustomParameterCount; ++parameter)
            packed.customParameters[parameter] = material.CustomParameters[parameter];
        // A material graph (MaterialGraph.h): its slot in the G-buffer resolve's variant in use and its parameters in that build's layout --
        // the material's value by name and kind, else the graph's default (Unreal's material instances). None (no graph, not built
        // yet, or it does not compile): the material's own values.
        packed.graphSlot = 0xFFFFFFFFu;
        packed.graphOutputs = 0;
        packed.graphOutputs2 = 0;
        packed.graphMaxDisplacement = 0.0f;
        packed.subsurfaceColor = glm::clamp(material.SubsurfaceColor, glm::vec3(0.0f), glm::vec3(1.0f));
        packed.subsurfaceOpacity = std::clamp(material.SubsurfaceOpacity, 0.0f, 1.0f);
        packed.subsurfaceRadius = std::clamp(material.SubsurfaceRadius, 0.0f, 2.0f);
        packed.subsurfaceColorTextureIndex = static_cast<uint32_t>(GetTextureIndex(material.SubsurfaceColorTexture.Path));
        packed.subsurfaceColorTextureSet = material.SubsurfaceColorTexture.Set;
        std::fill(std::begin(packed.graphTextureIndex), std::end(packed.graphTextureIndex), 0xFFFFFFFFu);
        const std::string& surfacePath = !material.SurfaceGraph.empty() ? material.SurfaceGraph : material.CustomShader;
        if (!surfacePath.empty())
        {
            const MaterialGraphProgram* program = nullptr;
            const uint32_t slot = Renderer::FindMaterialGraph(surfacePath, &program);
            if (slot != 0xFFFFFFFFu && program)
            {
                packed.graphSlot = slot;
                packed.graphOutputs = program->Outputs;
                packed.graphOutputs2 = program->Outputs2;
                packed.graphMaxDisplacement = program->MaxDisplacement;
                for (const MaterialGraphParameter& parameter : program->Parameters)
                {
                    const bool texture = parameter.Type == MaterialGraphParameter::Kind::Texture;
                    const auto value = std::find_if(material.GraphParameters.begin(), material.GraphParameters.end(), [&](const MaterialGraphParameterValue& v)
                    {
                        return v.Name == parameter.Name && v.IsTexture == texture;
                    });
                    const bool overridden = value != material.GraphParameters.end();
                    if (texture && parameter.Slot < MaterialGraphMaxTextures)
                    {
                        std::string path = overridden ? value->Texture : std::string();
                        if (!overridden && parameter.DefaultTexture != 0 && AssetManager::IsAssetHandleValid(parameter.DefaultTexture))
                            path = AssetManager::GetMetadata(parameter.DefaultTexture).FilePath.generic_string();
                        packed.graphTextureIndex[parameter.Slot] = static_cast<uint32_t>(GetTextureIndex(path));
                    }
                    else if (!texture && parameter.Slot < MaterialGraphMaxParameters)
                        packed.graphParameters[parameter.Slot] = overridden ? value->Value : parameter.Default;
                }
            }
        }
        packed.diffuseTransmission = glm::clamp(material.DiffuseTransmission, 0.0f, 1.0f);
        packed.pathTracerFlags = material.PathTracerFlags;
        packed.depthBias = glm::max(material.DepthBias, 0.0f);

        // The lobes (GpuMaterial::lobes): a lobe is on when its factor is (a texture only scales its factor).
        auto texture = [](const MaterialTexture& source, uint32_t& index, int32_t& set)
        {
            index = static_cast<uint32_t>(GetTextureIndex(source.Path));
            set = source.Set;
        };
        packed.lobes = 0;
        packed.clearcoatFactor = glm::clamp(material.ClearcoatFactor, 0.0f, 1.0f);
        packed.clearcoatRoughnessFactor = glm::clamp(material.ClearcoatRoughnessFactor, 0.0f, 1.0f);
        texture(material.ClearcoatTexture, packed.clearcoatTextureIndex, packed.clearcoatTextureSet);
        texture(material.ClearcoatRoughnessTexture, packed.clearcoatRoughnessTextureIndex, packed.clearcoatRoughnessTextureSet);
        texture(material.ClearcoatNormalTexture, packed.clearcoatNormalTextureIndex, packed.clearcoatNormalTextureSet);
        if (packed.clearcoatFactor > 0.0f)
            packed.lobes |= shaderio::MaterialLobeClearcoat;

        packed.sheenColorFactor = glm::max(material.SheenColorFactor, glm::vec3(0.0f));
        packed.sheenRoughnessFactor = glm::clamp(material.SheenRoughnessFactor, 0.0f, 1.0f);
        texture(material.SheenColorTexture, packed.sheenColorTextureIndex, packed.sheenColorTextureSet);
        texture(material.SheenRoughnessTexture, packed.sheenRoughnessTextureIndex, packed.sheenRoughnessTextureSet);
        if (glm::any(glm::greaterThan(packed.sheenColorFactor, glm::vec3(0.0f))))
            packed.lobes |= shaderio::MaterialLobeSheen;

        // The specular lobe also carries KHR_materials_ior's F0 for the metallic-roughness model (IOR 1.5: the 4% every surface
        // without it has). The specular-glossiness model gives its F0 itself.
        packed.specularStrength = glm::max(material.SpecularStrength, 0.0f);
        packed.specularColorFactor = glm::max(material.SpecularColorFactor, glm::vec3(0.0f));
        texture(material.SpecularStrengthTexture, packed.specularStrengthTextureIndex, packed.specularStrengthTextureSet);
        texture(material.SpecularColorTexture, packed.specularColorTextureIndex, packed.specularColorTextureSet);
        if (material.Workflow == 0.0f &&
            (packed.specularStrength != 1.0f || packed.specularColorFactor != glm::vec3(1.0f) || material.IOR != 1.5f ||
             packed.specularStrengthTextureIndex != 0xFFFFFFFFu || packed.specularColorTextureIndex != 0xFFFFFFFFu))
            packed.lobes |= shaderio::MaterialLobeSpecular;

        packed.iridescenceFactor = glm::clamp(material.IridescenceFactor, 0.0f, 1.0f);
        packed.iridescenceIor = glm::max(material.IridescenceIOR, 1.0f);
        packed.iridescenceThicknessMinimum = glm::max(material.IridescenceThicknessMinimum, 0.0f);
        packed.iridescenceThicknessMaximum = glm::max(material.IridescenceThicknessMaximum, 0.0f);
        texture(material.IridescenceTexture, packed.iridescenceTextureIndex, packed.iridescenceTextureSet);
        texture(material.IridescenceThicknessTexture, packed.iridescenceThicknessTextureIndex, packed.iridescenceThicknessTextureSet);
        if (packed.iridescenceFactor > 0.0f)
            packed.lobes |= shaderio::MaterialLobeIridescence;

        packed.anisotropyStrength = glm::clamp(material.AnisotropyStrength, 0.0f, 1.0f);
        packed.anisotropyDirection = glm::vec2(std::cos(material.AnisotropyRotation), std::sin(material.AnisotropyRotation));
        texture(material.AnisotropyTexture, packed.anisotropyTextureIndex, packed.anisotropyTextureSet);
        if (packed.anisotropyStrength > 0.0f)
            packed.lobes |= shaderio::MaterialLobeAnisotropy;

        // The UV channels (KHR_texture_transform) and the normal / occlusion strengths.
        packed.uvSources = 0;
        for (int32_t channel = 0; channel < MaxMaterialUVChannels; ++channel)
        {
            packed.uvRow0[channel] = material.UVChannels[channel].Row0();
            packed.uvRow1[channel] = material.UVChannels[channel].Row1();
            if (material.UVChannels[channel].Source == 1)
                packed.uvSources |= 1u << channel;
        }
        packed.normalScale = material.NormalScale;
        packed.occlusionStrength = glm::clamp(material.OcclusionStrength, 0.0f, 1.0f);
        packed.clearcoatNormalScale = material.ClearcoatNormalScale;

        // Dispersion only changes refraction: on for a transmissive material.
        packed.dispersion = glm::max(material.Dispersion, 0.0f);
        if (packed.dispersion > 0.0f && material.TransmissionFactor > 0.0f)
            packed.lobes |= shaderio::MaterialLobeDispersion;
        return packed;
    }

    Renderer::Renderer(std::shared_ptr<Window> window, bool isEditor, std::function<void()> onWindowShown)
        : m_window(std::move(window)), m_onWindowShown(std::move(onWindowShown)), m_isEditor(isEditor)
    {
        NOX_CORE_INFO("Renderer Start");

        s_Instance = this;

#ifdef __APPLE__
        nri::GraphicsAPI api = NRI_GRAPHICS_API_METAL;
#else
        nri::GraphicsAPI api = NRI_GRAPHICS_API_VULKAN;
#ifdef _WIN32
        if (Application::Get().GetSpecification().CommandLineArgs.WantsD3D12())
        {
            // (a packaged game has DirectX 12's shaders only when its project says so: ProjectPackagingSettings::DirectX12)
            const char* base = SDL_GetBasePath();
            const std::filesystem::path program(base ? base : "");
            std::error_code error;
            if (IsPackagedGameFolder(program) && !std::filesystem::exists(program / "AgilitySDK", error))
                NOX_CORE_WARN("--dx12: this game was packaged without DirectX 12 (Project Settings); it runs on Vulkan");
            else
                api = NRI_GRAPHICS_API_D3D12;
        }
#endif
#endif
        // The path tracer as a compute shader on D3D12 (its ray tracing pipeline hung the GPU there; docs/archive/Progress_2026.md)
        // and on Metal (inline ray queries in compute rather than Vulkan/DXR ray-tracing pipelines).
        m_pathTracerCompute = (api == NRI_GRAPHICS_API_D3D12 || api == NRI_GRAPHICS_API_METAL);
        // Start-up phases timed for the log (docs/archive/Progress_2026.md R11): the device (Streamline / NGX, Vulkan), then the pipelines.
        const auto startupBegin = std::chrono::steady_clock::now();
        auto millisecondsSince = [](std::chrono::steady_clock::time_point from)
        {
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
        };
        const char* basePath = SDL_GetBasePath();
        const std::filesystem::path exeDir = basePath ? std::filesystem::path(basePath) : std::filesystem::current_path();
        std::filesystem::path shaderCachePath = exeDir / "shader_cache";

        // A packaged game's shaders (Shaders.npak beside the program) are read out of the pack when a pipeline is made (NoxRHI's shader
        // archive); what the graphics driver makes of them goes into the player's folder, as the game's own may be write-protected
        // (Program Files, a macOS app).
        if (!m_isEditor)
        {
            std::error_code packEc;
            const std::filesystem::path shaderPack = exeDir / "Shaders.npak";
            if (std::filesystem::is_regular_file(shaderPack, packEc))
            {
                std::filesystem::path player = Application::Get().GetSpecification().PlayerFolder; // (this game's own, with its saves and log)
                if (player.empty())
                {
                    if (char* prefPath = SDL_GetPrefPath("Nox", "Game"))
                    {
                        player = std::filesystem::path(reinterpret_cast<const char8_t*>(prefPath));
                        SDL_free(prefPath);
                    }
                }
                if (!player.empty())
                    shaderCachePath = m_playerShaderCache = player / "shader_cache";
#ifdef __APPLE__
                // (Metal opens a .nrmtl by its path: they are unpacked once, and again when the pack changes)
                const std::filesystem::path extractedRoot = shaderCachePath;
                const uint64_t packSize = std::filesystem::file_size(shaderPack, packEc);
                const auto packMtime = std::filesystem::last_write_time(shaderPack, packEc).time_since_epoch().count();
                const std::string stamp = std::to_string(packSize) + ":" + std::to_string(packMtime);
                const std::filesystem::path stampFile = extractedRoot / ".shaders_pack_stamp";

                std::string existingStamp;
                if (std::ifstream in(stampFile, std::ios::binary); in)
                    std::getline(in, existingStamp);

                if (existingStamp != stamp)
                {
                    std::string extractErr;
                    size_t extractedFiles = 0;
                    uint64_t extractedBytes = 0;
                    if (VFS::ExtractPack(shaderPack, extractedRoot, extractErr, &extractedFiles, &extractedBytes))
                    {
                        std::ofstream out(stampFile, std::ios::binary | std::ios::trunc);
                        out << stamp;
                        NOX_CORE_INFO("Extracted Shaders.npak ({} files, {:.1f} MB) to {}", extractedFiles,
                                      static_cast<double>(extractedBytes) / (1024.0 * 1024.0), extractedRoot.generic_string());
                    }
                    else
                    {
                        NOX_CORE_ERROR("Failed to extract Shaders.npak: {}", extractErr);
                    }
                }
#else
                m_shadersInPack = MountShaderPack(shaderPack);
                if (!m_shadersInPack)
                    NOX_CORE_ERROR("The game's shaders cannot be read: {}", shaderPack.generic_string());
#endif
            }
        }

        const std::string shaderCacheDir = shaderCachePath.string();
        m_shaderCacheDirectory = shaderCachePath;
        nriSetLogCallback(&NoxRHILogCallback, nullptr);
        nri::DeviceDesc deviceDesc{};
        deviceDesc.api = api;
        deviceDesc.window = m_window->GetNativeWindowHandle();
        deviceDesc.shaderCacheDir = shaderCacheDir;
#ifdef _WIN32
        const bool streamlinePresent = std::filesystem::exists(exeDir / "sl.interposer.dll");
        deviceDesc.enableStreamline = (api != NRI_GRAPHICS_API_METAL) && streamlinePresent;
#else
        deviceDesc.enableStreamline = (api != NRI_GRAPHICS_API_METAL);
#endif
        deviceDesc.logCallback = &NoxRHILogCallback;
        m_device = nri::createDevice(deviceDesc);
        NOX_CORE_ASSERT(m_device, "Failed to create NRI device");
        if (nri::isUpscalerSupported(m_device, NRI_UPSCALER_TYPE_DLSS_SR))
        {
            m_dlssSR = nri::createUpscaler(m_device, NRI_UPSCALER_TYPE_DLSS_SR);
            if (m_dlssSR)
                m_upscalerSRType = NRI_UPSCALER_TYPE_DLSS_SR;
        }
        else if (nri::isUpscalerSupported(m_device, NRI_UPSCALER_TYPE_METALFX_TEMPORAL))
        {
            m_dlssSR = nri::createUpscaler(m_device, NRI_UPSCALER_TYPE_METALFX_TEMPORAL);
            if (m_dlssSR)
                m_upscalerSRType = NRI_UPSCALER_TYPE_METALFX_TEMPORAL;
        }
        else if (nri::isUpscalerSupported(m_device, NRI_UPSCALER_TYPE_METALFX_SPATIAL))
        {
            m_dlssSR = nri::createUpscaler(m_device, NRI_UPSCALER_TYPE_METALFX_SPATIAL);
            if (m_dlssSR)
                m_upscalerSRType = NRI_UPSCALER_TYPE_METALFX_SPATIAL;
        }
        if (nri::isUpscalerSupported(m_device, NRI_UPSCALER_TYPE_DLSS_RR))
        {
            m_dlssRR = nri::createUpscaler(m_device, NRI_UPSCALER_TYPE_DLSS_RR);
            if (m_dlssRR)
                m_upscalerRRType = NRI_UPSCALER_TYPE_DLSS_RR;
        }
        else if (nri::isUpscalerSupported(m_device, NRI_UPSCALER_TYPE_METALFX_DENOISED))
        {
            m_dlssRR = nri::createUpscaler(m_device, NRI_UPSCALER_TYPE_METALFX_DENOISED);
            if (m_dlssRR)
                m_upscalerRRType = NRI_UPSCALER_TYPE_METALFX_DENOISED;
        }
        // Whether this program can trace at all: the graphics card, and the project (its shaders are in a game only when it says so).
        const nri::DeviceFeatures features = m_device.getFeatures();
        m_rayTracingSupported = features.rayQuery;
        m_rayTracingAllowed = Application::Get().GetSpecification().RayTracing;
        if (!features.rayTracingPipelines) // (a card with ray queries only: the compute version of the path tracer)
            m_pathTracerCompute = true;
        if (!isRayTracingAvailable())
            NOX_CORE_INFO("Ray tracing: not available ({})", getRayTracingUnavailableReason());
        if (!isNRDAvailable())
            m_nrdShadowsEnabled = false;
        const double deviceMs = millisecondsSince(startupBegin);

        // Staging for every upload, right after the device: startup already uploads (textures, IBL inputs). A ring on
        // the transfer queue that streamed loads fill over several frames; oversized uploads get their own buffer.
        m_uploads.Init(m_device, 128ull * 1024 * 1024);

#if NOX_PROFILING_ENABLED
        m_gpuProfiler = nri::createGpuProfiler(m_device, MAX_FRAMES_IN_FLIGHT);
        Profiler::Get().SetGpuProfiler(&m_gpuProfiler);
        if (!m_gpuProfiler.isSupported())
            NOX_CORE_WARN("GPU timestamp queries are not supported on the render queue; GPU timings are unavailable");
#endif

        {
            // The start drawn in the main window while the pipelines are created (StartupScreen, made with the swapchain).
            const auto initBegin = std::chrono::steady_clock::now();
            initRenderer();
            if (m_startupScreen)
                m_startupScreen->EndPipelineCount();
            const char* apiName = api == NRI_GRAPHICS_API_D3D12 ? "Streamline / NGX and D3D12"
                                : api == NRI_GRAPHICS_API_METAL ? "Metal"
                                : "Streamline / NGX and Vulkan";
            NOX_CORE_INFO("Renderer start-up: device {:.0f} ms ({}), pipelines and resources {:.0f} ms",
                          deviceMs, apiName, millisecondsSince(initBegin));
        }

        // Outline
        watchShader("assets/shaders/Outline.slang", "Outline", [this]() { createOutlinePipeline(true); });
        watchShader("assets/shaders/SelectionMask.slang", "SelectionMask", [this]() { createSelectionMaskPipeline(true); });
        watchShader("assets/shaders/EditorProxy.slang", "EditorProxy", [this]() { createEditorProxyPipeline(true); });
        watchShader("assets/shaders/EditorStableDepth.slang", "EditorStableDepth", [this]() { createStableEntityDepthPipeline(true); });
        // Skybox
        watchShader("assets/shaders/Skybox.slang", "Skybox", [this]() { createSkyboxPipeline(true); });
        watchShader("assets/shaders/LightShapes.slang", "LightShapes", [this]() { createLightShapesPipeline(true); });
        // Unlit
        watchShader("assets/shaders/Material_Unlit_Mesh.slang", "Unlit", [this]() { createUnlitPipeline(true); createAVBOITPipelines(true); });
        watchShader("assets/shaders/Wireframe.slang", "Wireframe", [this]() { createWireframePipeline(true); });
        watchShader("assets/shaders/Material_TransparentLit_Mesh.slang", "TransparentLit", [this]() { createTransparentLitPipeline(true); createAVBOITPipelines(true); });
        // The Custom Lit and material graph pipelines include the deferred lighting, the forward shader and the G-buffer resolve
        // (CustomLitShaders.h): built again with them.
        for (const char* shader : { "CustomLit", "Material_TransparentLit_Mesh", "DeferredLighting", "PBRLighting", "GBufferMaterial", "MaterialGraph",
                                    "VisibilityBuffer", "EditorStableDepth", "SelectionMask", "Material_PBR_Mesh" })
            watchShader(std::string("assets/shaders/") + shader + ".slang", "CustomLit", [this]()
            {
                if ((m_customLitStatus.ShaderCount > 0 || m_customLitStatus.GraphCount > 0) && m_shaderCompiler.canCompile() &&
                    !m_customLitBuild) // (a running build has the new text)
                {
                    createCustomLitPipelines(true);
                    ++m_customLitStatus.Version;
                    m_gpuMaterialsDirty = true;
                }
            });
        watchShader("assets/shaders/PBRLighting.slang", "TransparentLit", [this]() { createTransparentLitPipeline(true); createAVBOITPipelines(true); });
        watchShader("assets/shaders/PBRLighting.slang", "DeferredLighting", [this]() { createDeferredLightingPipeline(true); });
        // Visibility Buffer
        watchShader("assets/shaders/VisibilityBuffer.slang", "VisBuffer", [this]() { createVisibilityPipeline(true); createShadowMapPipelines(true); });
        watchShader("assets/shaders/ShadowMapResolve.slang", "ShadowMapResolve", [this]() { createShadowMapPipelines(true); });
        watchShader("assets/shaders/ShadowMaps.slang", "ShadowMaps", [this]() { createShadowMapPipelines(true); });
        watchShader("assets/shaders/LampShadows.slang", "ShadowMapResolve", [this]() { createShadowMapPipelines(true); });
        watchShader("assets/shaders/SSR.slang", "SSR", [this]() { createSSRPipeline(true); });
        watchShader("assets/shaders/SSGI.slang", "SSGI", [this]() { createSSRPipeline(true); });
        watchShader("assets/shaders/ReflectionProbe.slang", "ReflectionProbe", [this]() { createReflectionProbePipelines(true); });
        watchShader("assets/shaders/IrradianceProbeSH.slang", "IrradianceProbeSH", [this]() { createIrradianceVolumePipelines(true); });
        watchShader("assets/shaders/LightProbeGather.slang", "IrradianceProbeSH", [this]() { createIrradianceVolumePipelines(true); });
        watchShader("assets/shaders/VolumetricFog.slang", "VolumetricFog", [this]() { createVolumetricFogPipelines(true); });
        watchShader("assets/shaders/PostEffects.slang", "PostEffects", [this]() { createPostEffectPipelines(true); });
        watchShader("assets/shaders/SceneOutline.slang", "SceneOutline", [this]() { createSceneOutlinePipeline(true); });
        watchShader("assets/shaders/UIScreenEffect.slang", "UIScreenEffect", [this]() { createUIScreenEffectPipelines(true); });
        watchShader("assets/shaders/ComputeSkinning.slang", "ComputeSkinning", [this]() { createComputeSkinningPipeline(true); });
        // G-Buffer (Fix watcher to recompile m_gbufferPipelines)
        watchShader("assets/shaders/GBufferMaterial.slang", "GBuffer", [this]() { createGBufferPipeline(true); });
        // Deferred PBR Lighting
        watchShader("assets/shaders/DeferredLighting.slang", "DeferredLighting", [this]() { createDeferredLightingPipeline(true); });
        watchShader("assets/shaders/LightingRate.slang", "LightingRate", [this]() { if (m_variableRateLighting) createVariableRateLightingPipelines(true); });
        // SSAO
        watchShader("assets/shaders/SSAO.slang", "SSAO", [this]() { createSSAOPipeline(true); });
        watchShader("assets/shaders/GTAO.slang", "GTAO", [this]() { createSSAOPipeline(true); });
        watchShader("assets/shaders/SSAOBlur.slang", "SSAOBlur", [this]() { createSSAOBlurPipeline(true); });
        watchRayTracingShader("assets/shaders/RTAO.slang", "RTAO", [this]() { createRTAOPipeline(true); });
        // Post Process
        watchShader("assets/shaders/PostProcess.slang", "PostProcess", [this]() { createPostProcessPipeline(true); });
        watchShader("assets/shaders/AutoExposure.slang", "AutoExposure", [this]() { createAutoExposurePipelines(true); });
        watchShader("assets/shaders/ColorPyramid.slang", "ColorPyramid", [this]() { createColorPyramidPipelines(true); });
        watchShader("assets/shaders/Particles.slang", "Particles", [this]() { createParticlePipeline(true); createAVBOITPipelines(true); });
        watchShader("assets/shaders/VfxSimulate.slang", "VFX Simulate", [this]() { createVfxComputePipelines(true); });
        watchShader("assets/shaders/VfxModules.slang", "VFX Modules", [this]() { createVfxComputePipelines(true); });
        watchShader("assets/shaders/VfxRibbonBeam.slang", "VFX Ribbon/Beam", [this]() { createVfxGraphicsPipelines(true); });
        watchShader("assets/shaders/VfxDecal.slang", "VFX Decal", [this]() { createVfxGraphicsPipelines(true); });
        watchShader("assets/shaders/VfxMeshParticle.slang", "VFX Mesh Particle", [this]() { createVfxGraphicsPipelines(true); });
        watchShader("assets/shaders/VfxDistortion.slang", "VFX Distortion", [this]() { createVfxGraphicsPipelines(true); });
        watchShader("assets/shaders/HeterogeneousVolume.slang", "Heterogeneous Volume", [this]() { createVfxGraphicsPipelines(true); });
        watchShader("assets/shaders/OITComposite.slang", "OITComposite", [this]() { createOITCompositePipeline(true); });
        watchShader("assets/shaders/AVBOITBuild.slang", "AVBOITBuild", [this]() { createAVBOITPipelines(true); });
        // What every transparent shader includes (both OIT methods): those and AVBOIT's prepasses again.
        watchShader("assets/shaders/OITShared.slang", "OITShared", [this]()
        {
            createUnlitPipeline(true);
            createTransparentLitPipeline(true);
            createParticlePipeline(true);
            createAVBOITPipelines(true);
        });
        watchShader("assets/shaders/TextureInspect.slang", "TextureInspect", [this]() { createTextureInspectPipeline(true); });
        watchShader("assets/shaders/InstanceCulling.slang", "InstanceCulling", [this]() { createInstanceCullingPipelines(true); });
        watchShader("assets/shaders/HiZBuild.slang", "HiZBuild", [this]() { createHiZBuildPipeline(true); });
        // The voxel world (VX2): its pipelines are made with the first world (a project without voxels compiles none of them).
        watchShader("assets/shaders/Voxel.slang", "Voxel", [this]() { if (m_voxelPipelinesCreated) createVoxelPipelines(true); });
        watchShader("assets/shaders/VoxelCommon.slang", "VoxelCommon", [this]()
        {
            if (m_voxelPipelinesCreated)
                createVoxelPipelines(true);
            createGBufferPipeline(true); // (the resolve reads voxel pixels through it)
        });
        watchShader("assets/shaders/RRGuides.slang", "RRGuides", [this]() { createRRGuidesPipeline(true); });
        watchShader("assets/shaders/TAA.slang", "TAA", [this]() { createTAAPipeline(true); });
        watchRayTracingShader("assets/shaders/EditorRaycast.slang", "EditorRaycast", [this]() { createEditorRaycastPipeline(true); });
        // NRD
        watchRayTracingShader("assets/shaders/ShadowMask.slang", "ShadowMask", [this]() { createShadowMaskPipeline(true); });
        watchRayTracingShader("assets/shaders/NRDGuides.slang", "NRDGuides", [this]() { createNRDGuidesPipeline(true); });
        watchRayTracingShader("assets/shaders/Reflection.slang", "Reflection", [this]() { createReflectionPipeline(true); });
        // Path Tracer
        watchRayTracingShader("assets/shaders/PathTracer/PathTracerRayGen.slang", "PathTracer", [this]() { createPathTracerPipeline(true); });
        watchRayTracingShader("assets/shaders/PathTracer/PathTracerMiss.slang", "PathTracer", [this]() { createPathTracerPipeline(true); });
        watchRayTracingShader("assets/shaders/PathTracer/PathTracerHit.slang", "PathTracer", [this]() { createPathTracerPipeline(true); });
        watchRayTracingShader("assets/shaders/PathTracer/PathTracerAnyHit.slang", "PathTracer", [this]() { createPathTracerPipeline(true); });
        watchRayTracingShader("assets/shaders/PathTracer/PathTracerCompute.slang", "PathTracer", [this]() { createPathTracerPipeline(true); });
        watchRayTracingShader("assets/shaders/PathTracer.slang", "PathTracer", [this]() { createPathTracerPipeline(true); });
        watchRayTracingShader("assets/shaders/YCoCgDecodeInPlace.slang", "YCoCgDecodeInPlace", [this]() { createPathTracerPipeline(true); });
        watchRayTracingShader("assets/shaders/PTComposite.slang", "PTComposite", [this]() { createPathTracerPipeline(true); });
        // DDGI
        watchRayTracingShader("assets/shaders/DDGIRadiance.slang", "DDGIRadiance", [this]() { createDDGIPipelines(true); });
        watchRayTracingShader("assets/shaders/DDGIBlendIrradiance.slang", "DDGIBlendIrradiance", [this]() { createDDGIPipelines(true); });
        watchRayTracingShader("assets/shaders/DDGIBlendDistance.slang", "DDGIBlendDistance", [this]() { createDDGIPipelines(true); });
        watchRayTracingShader("assets/shaders/DDGIProbeSpheres.slang", "DDGIProbeSpheres", [this]() { createDDGIPipelines(true); });
        watchRayTracingShader("assets/shaders/DDGIRelocation.slang", "DDGIRelocation", [this]() { createDDGIPipelines(true); });
        // Screen-probe GI
        for (const char* shader : { "ScreenProbeCommon", "ScreenProbePlace", "ScreenProbeTrace", "ScreenProbeIrradiance", "ScreenProbeFilter",
                                    "ScreenProbeIntegrate" })
            watchRayTracingShader(std::string("assets/shaders/") + shader + ".slang", "ScreenProbeGI", [this]() { createScreenProbePipelines(true); });
        watchRayTracingShader("assets/shaders/RTUpsample.slang", "RTUpsample", [this]() { createRTUpsamplePipelines(true); });
        // ReSTIR GI
        watchRayTracingShader("assets/shaders/RTXDI/GI/ReSTIRGIInitial.slang", "ReSTIRGIInitial", [this]() { createReSTIRGIPipelines(true); });
        watchRayTracingShader("assets/shaders/RTXDI/GI/ReSTIRGITemporal.slang", "ReSTIRGITemporal", [this]() { createReSTIRGIPipelines(true); });
        watchRayTracingShader("assets/shaders/RTXDI/GI/ReSTIRGISpatial.slang", "ReSTIRGISpatial", [this]() { createReSTIRGIPipelines(true); });
        watchRayTracingShader("assets/shaders/RTXDI/Presampling/ReSTIRDIWriteLightPDF.slang", "ReSTIRDIWriteLightPDF", [this]() { createReSTIRDIPipelines(true); });
        watchRayTracingShader("assets/shaders/RTXDI/Presampling/ReSTIRDIReduceLightPDFMip.slang", "ReSTIRDIReduceLightPDFMip", [this]() { createReSTIRDIPipelines(true); });
        watchRayTracingShader("assets/shaders/RTXDI/Presampling/ReSTIRDIPresample.slang", "ReSTIRDIPresample", [this]() { createReSTIRDIPipelines(true); });
        watchRayTracingShader("assets/shaders/RTXDI/Presampling/ReSTIRDIPresampleReGIR.slang", "ReSTIRDIPresampleReGIR", [this]() { createReSTIRDIPipelines(true); });
        watchRayTracingShader("assets/shaders/RTXDI/DI/ReSTIRDIInitial.slang", "ReSTIRDIInitial", [this]() { createReSTIRDIPipelines(true); });
        watchRayTracingShader("assets/shaders/RTXDI/DI/ReSTIRDITemporal.slang", "ReSTIRDITemporal", [this]() { createReSTIRDIPipelines(true); });
        watchRayTracingShader("assets/shaders/RTXDI/DI/ReSTIRDISpatial.slang", "ReSTIRDISpatial", [this]() { createReSTIRDIPipelines(true); });
        watchRayTracingShader("assets/shaders/RTXDI/DI/ReSTIRDIFinalShading.slang", "ReSTIRDIFinalShading", [this]() { createReSTIRDIPipelines(true); });
        watchRayTracingShader("assets/shaders/RTXDI/PT/ReSTIRPTInitial.slang", "ReSTIRPTInitial", [this]() { createReSTIRPTPipelines(true); });
        watchRayTracingShader("assets/shaders/RTXDI/PT/ReSTIRPTTemporal.slang", "ReSTIRPTTemporal", [this]() { createReSTIRPTPipelines(true); });
        watchRayTracingShader("assets/shaders/RTXDI/PT/ReSTIRPTFinalShading.slang", "ReSTIRPTFinalShading", [this]() { createReSTIRPTPipelines(true); });

        m_whiteTexture = createSolidColorTexture(255, 255, 255, 255);

        // Allow buffer to hold up to 4K resolution entity pixels (3840 x 2160 * 4 bytes ≈ 33 MB)
        const uint32_t maxPickerBufferSize = 3840 * 2160 * sizeof(int32_t);

        m_pickerStagingBuffers.reserve(MAX_FRAMES_IN_FLIGHT);
        for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i)
        {
            m_pickerStagingBuffers.emplace_back(m_device.createBuffer(nri::BufferDesc{
                .size = maxPickerBufferSize,
                .usage = NRI_BUFFER_USAGE_READBACK
            }));
        }
        m_raycastUploadBuffers.reserve(MAX_FRAMES_IN_FLIGHT);
        m_raycastGpuBuffers.reserve(MAX_FRAMES_IN_FLIGHT);
        m_raycastBuffers.reserve(MAX_FRAMES_IN_FLIGHT);
        m_raycastsInFlight.resize(MAX_FRAMES_IN_FLIGHT);
        for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i)
        {
            const uint64_t raycastBytes = sizeof(shaderio::EditorRay) * shaderio::EDITOR_RAYCAST_MAX;
            m_raycastUploadBuffers.emplace_back(m_device.createBuffer(nri::BufferDesc{
                .size = raycastBytes,
                .usage = NRI_BUFFER_USAGE_STAGING
            }));
            m_raycastGpuBuffers.emplace_back(m_device.createBuffer(nri::BufferDesc{
                .size = raycastBytes,
                .usage = NRI_BUFFER_USAGE_STORAGE_STATIC
            }));
            m_raycastBuffers.emplace_back(m_device.createBuffer(nri::BufferDesc{
                .size = raycastBytes,
                .usage = NRI_BUFFER_USAGE_READBACK
            }));
        }
        m_pickerDepthStagingBuffers.reserve(MAX_FRAMES_IN_FLIGHT);
        for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i)
        {
            m_pickerDepthStagingBuffers.emplace_back(m_device.createBuffer(nri::BufferDesc{
                .size = 1024, // up to a 9 x 9 block of floats
                .usage = NRI_BUFFER_USAGE_READBACK
            }));
        }
        m_pickerReadbackRequests.resize(MAX_FRAMES_IN_FLIGHT);

        for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i)
        {
            m_inspectionProbeBuffers.emplace_back(m_device.createBuffer(nri::BufferDesc{
                .size = sizeof(float) * 4,
                .usage = NRI_BUFFER_USAGE_READBACK
            }));
        }
        m_inspectionProbePending.resize(MAX_FRAMES_IN_FLIGHT, 0);

        for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i)
        {
            m_cullViewBuffers.emplace_back(m_device.createBuffer(nri::BufferDesc{
                .size = sizeof(shaderio::CullView),
                .usage = NRI_BUFFER_USAGE_UNIFORM
            }));
            m_cullStatsBuffers.emplace_back(m_device.createBuffer(nri::BufferDesc{
                .size = sizeof(shaderio::CullCounts),
                .usage = NRI_BUFFER_USAGE_READBACK
            }));
            m_mipFeedbackReadback.emplace_back(m_device.createBuffer(nri::BufferDesc{
                .size = MipFeedbackBytes,
                .usage = NRI_BUFFER_USAGE_READBACK
            }));
            m_clusterStatsReadback.emplace_back(m_device.createBuffer(nri::BufferDesc{
                .size = sizeof(shaderio::ClusterStats),
                .usage = NRI_BUFFER_USAGE_READBACK
            }));
            if (m_rayTracingSupported)
                m_blasCompactionQueryPools.emplace_back(m_device.createQueryPool(nri::QueryPoolDesc{
                    .type = NRI_QUERY_TYPE_AS_COMPACTED_SIZE,
                    .capacity = BlasCompactionQueriesPerFrame
                }));
        }
        m_mipFeedbackBuffer = m_device.createBuffer(nri::BufferDesc{
            .size = MipFeedbackBytes,
            .usage = NRI_BUFFER_USAGE_STORAGE_STATIC
        });
        m_clusterStatsBuffer = m_device.createBuffer(nri::BufferDesc{
            .size = sizeof(shaderio::ClusterStats),
            .usage = NRI_BUFFER_USAGE_STORAGE_STATIC
        });
        m_geometryFeedbackBuffer = m_device.createBuffer(nri::BufferDesc{
            .size = sizeof(shaderio::GeometryStreamingFeedback),
            .usage = NRI_BUFFER_USAGE_STORAGE_STATIC
        });
        for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i)
        {
            m_geometryFeedbackReadback.emplace_back(m_device.createBuffer(nri::BufferDesc{
                .size = sizeof(shaderio::GeometryStreamingFeedback),
                .usage = NRI_BUFFER_USAGE_READBACK
            }));
        }

        m_renderer2D = std::make_unique<Renderer2D>(isEditor, RendererContext
                                                    {
                                                        m_device,
                                                        m_shaderCompiler,
                                                        m_fileWatcher,
                                                        m_whiteTexture,
                                                        [this]()
                                                        {
                                                            return beginSingleTimeCommands();
                                                        },

                                                        [this](nri::CommandBuffer&& commandBuffer)
                                                        {
                                                            endSingleTimeCommands(std::move(commandBuffer));
                                                        },
                                                        [this](const nri::Buffer& b)
                                                        {
                                                            return bufferReadRef(b);
                                                        },
                                                        [this](const nri::Buffer& b)
                                                        {
                                                            return bufferWriteRef(b);
                                                        },
                                                        [this](const nri::Buffer& b)
                                                        {
                                                            releaseBufferRefs(b.handle());
                                                        }
                                                    }
        );



    }

    Renderer::~Renderer()
    {
        NOX_CORE_INFO("Renderer Shutdown");
        m_startupScreen.reset(); // (a start that never reached its first frame)
        // A Material Shader / material graph build still compiling on its worker thread (it uses the device and the compiler): told to
        // stop before its next stage, then waited for (the compile it is in finishes first; a closing editor waited for every stage).
        if (m_customLitBuild)
        {
            m_customLitBuild->Cancel = true;
            m_customLitBuild->Task.wait();
        }
        for (PathTracerBuild& build : m_pathTracerBuilds)
            build.Task = {}; // (waits for it)
        m_voxelVariantBuild.reset(); // (as well)
        m_rayTracingPreparation.reset();

        // Release queued assets while the instance is still reachable: a Mesh destructor calls Renderer::UnloadMesh,
        // which asserts on s_Instance and queues its geometry, so this drains in rounds -- clearing the vector in place
        // would push into it while its elements are being destroyed.
        m_device.waitIdle();
        m_voxelRayScene.Release(false);
        s_EngineTextures.clear(); // (RegisterEngineTexture's: before the device and its heaps go)
        // Wait for any async volume frame prefetch and release all VFX GPU pools/textures before device & heap teardown.
        m_vfxVolumeStreams.clear();
        m_gpuVfxPools.clear();
        m_vfxVolumeBuffers.clear();
        m_vfxVolumeBuffersMapped.clear();
        m_localFogVolumeBuffers.clear();
        m_localFogVolumeBuffersMapped.clear();
        m_vfxRibbonBuffers.clear();
        m_vfxRibbonBuffersMapped.clear();
        m_vfxDecalBuffers.clear();
        m_vfxDecalBuffersMapped.clear();
        m_vfxDistortionBuffers.clear();
        m_vfxDistortionBuffersMapped.clear();
        // Page and tile reads write into staging: done before anything goes.
        m_geometryStreamer.Shutdown();
        m_virtualTextures.Shutdown();
        s_VirtualTextureSlots.clear();
        while (!m_deferredReleases.empty())
        {
            std::vector<DeferredRelease> releasing;
            {
                std::scoped_lock lock(m_deferredReleasesMutex);
                releasing.swap(m_deferredReleases);
            }
        }

#if NOX_PROFILING_ENABLED
        Profiler::Get().SetGpuProfiler(nullptr);
#endif

        if (s_Instance == this) s_Instance = nullptr;

        m_device.waitIdle();
        // Before the descriptor heap and device go away.
        m_renderGraph.ReleaseResources();


        ShutdownNoxUI();
        NoxUI::UIGlyphCache::Get().SetTextureID(NoxUI::kInvalidTextureID);
        NoxUI::UIGlyphCache::Get().Reset();
        m_glyphAtlas = nullptr;
        Font::ReleaseDefault();
        m_denoiser.reset();
        m_dlssRR.reset();
        m_dlssSR.reset();
        m_renderer2D.reset();
        // Cleanup Vulkan resources here
    }

    void Renderer::resizeWindow()
    {
        framebufferResized = true;
        m_lastWindowResizeRequestTime = std::chrono::steady_clock::now();
    }

    void Renderer::showStartupStep(const std::string& step, const std::string& detail)
    {
        if (m_startupScreen)
            m_startupScreen->SetStep(step, detail);
    }

    void Renderer::programLayersStart()
    {
        if (m_startupScreen)
            m_startupScreen->SetOnClose({});
    }

    bool Renderer::finishStartup()
    {
        if (!m_startupScreen)
            return true;
        const auto started = std::chrono::steady_clock::now();
        // A game closed now ends the usual way (its scripts and layers get their end), without the pipelines nobody will see. The editor
        // decides about a close itself, once it runs (EditorLayer: unsaved changes).
        bool closed = false;
        if (!m_isEditor)
            m_startupScreen->SetOnClose([this, &closed]()
            {
                if (!std::exchange(closed, true))
                    m_device.cancelPipelineBuilds();
            });
        m_startupScreen->SetStep("Finishing the pipelines", "The last ones were built while the project loaded.");
        m_device.finishPipelineBuilds();
        m_startupScreen.reset(); // (waits for its last frames on the GPU)
        NOX_CORE_INFO("Start-up: waited {:.0f} ms for the last pipelines before the first frame{}",
                      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(),
                      closed ? "; the window was closed meanwhile" : "");
        return !closed;
    }

    void Renderer::initRenderer()
    {
        // A main window made hidden while the splash covered the device's creation (Application, SplashWindow) shows now: the
        // swapchain is made for a shown window, and the start-up screen below draws in it at once.
        if (SDL_Window* handle = m_window ? m_window->getHandle() : nullptr; handle && (SDL_GetWindowFlags(handle) & SDL_WINDOW_HIDDEN))
        {
            SDL_ShowWindow(handle);
            SDL_RaiseWindow(handle);
        }
        if (m_onWindowShown)
            std::exchange(m_onWindowShown, {})();
        createSwapChain();
        {
            // The start-up screen in the main window from its first moment (the window was white until the first frame), drawn while
            // the pipelines below build (the old separate shader compile window is gone).
            const char* basePath = SDL_GetBasePath();
            m_startupScreen = std::make_unique<StartupScreen>(
                m_device, m_swapChain, frameIndex, MAX_FRAMES_IN_FLIGHT, m_window ? m_window->getHandle() : nullptr,
                [this]()
                {
                    // Resized during the start: only the swapchain (no scene resources exist yet; recreateSwapChain makes them).
                    m_device.waitIdle();
                    m_swapChain.reset();
                    createSwapChain();
                },
                (m_playerShaderCache.empty() ? std::filesystem::path(basePath ? basePath : "") / "shaders" : m_playerShaderCache) /
                    (m_isEditor ? "pipeline_count_editor.txt" : "pipeline_count.txt"));
            // (until programLayersStart)
            m_startupScreen->SetOnClose([this]() { StartupScreen::EndProgram(m_window ? m_window->getHandle() : nullptr); });
            m_startupScreen->Draw(true);
        }
        createCompiler();
        // Every change of a shader leaves its former binaries in the cache: those not loaded for two weeks go, beside the start. A packaged
        // game's too when its own are in its pack (the folder then holds the driver's only); never one with loose shaders: they are all it has.
        if (m_shadersInPack || (m_shaderCompiler.canCompile() && !VFS::HasMounts()))
        {
            m_shaderCachePrune = std::async(std::launch::async, [cache = m_shaderCacheDirectory.string()]()
            {
                uint64_t bytes = 0;
                if (const uint32_t files = nriPruneShaderCache(cache.c_str(), 14, 2, &bytes))
                    NOX_CORE_INFO("Shader cache: {} old files deleted ({:.0f} MB)", files, static_cast<double>(bytes) / (1024.0 * 1024.0));
            });
        }
        // Ray tracing's pipelines with the others when it runs from the start: in the editor, and in a game whose player has a ray traced
        // quality. Else only once it is switched on (prepareRayTracing): a game played without it does not wait for them, nor hold their memory.
        if (isRayTracingAvailable())
        {
            const std::string& setting = Application::Get().GetSpecification().RenderQuality;
            const RenderQuality quality = setting == "Auto" ? GetRecommendedQuality() : ParseQualityName(setting, RenderQuality::Custom);
            m_rayTracingReady = m_isEditor || IsRayTracedQuality(quality);
            NOX_CORE_INFO("Ray tracing: available, {}", m_rayTracingReady ? "prepared with the start" : "not used at the start (prepared when it is switched on)");
        }
        // The forward shader is the slowest module by far (~13 s) and many pipelines use it (transparent lit, AVBOIT, probe
        // captures, extra views): it starts compiling first, so it is done by the time they need it instead of being picked at random.
        std::vector<std::string_view> precompileSources = { "assets/shaders/Material_TransparentLit_MeshRaster.slang" };
        if (m_rayTracingReady)
            precompileSources.push_back("assets/shaders/Material_TransparentLit_Mesh.slang");
        m_device.precompileShaderModules(precompileSources, m_shaderCompiler.handle());
        createUnlitPipeline(false);
        createTransparentLitPipeline(false);
        if (m_isEditor) createWireframePipeline(false);
        // The runtime's only (the editor presents through ImGui), created in the editor too: its shaders then are in the cache a
        // packaged game without the shader compiler reads (File > Package Game, precompiled shaders only).
        createPresentPipeline(false);
        createComputePipeline();
        createSkyboxPipeline(false);
        createLightShapesPipeline(false);
        createOutlinePipeline(false);
        if (m_isEditor)
        {
            createSelectionMaskPipeline(false);
            createEditorProxyPipeline(false);
        }
        // The editor's jitter-free display depth, and everyone's for transparent surfaces drawn after DLSS-RR.
        createStableEntityDepthPipeline(false);

        // Visability
        createVisibilityPipeline(false); // <--- ADD THIS
        createComputeSkinningPipeline(false);
        // G-Buffer
        createGBufferPipeline();
        // Post Process
        createPostProcessPipeline(false);
        createAutoExposurePipelines(false);
        createColorPyramidPipelines(false);
        createParticlePipeline(false);
        createVfxComputePipelines(false);
        createVfxGraphicsPipelines(false);
        createOITCompositePipeline(false);
        createAVBOITPipelines(false);
        createTextureInspectPipeline(false);
        createInstanceCullingPipelines(false);
        createHiZBuildPipeline(false);
        if (isRayTracingAvailable())
            createRRGuidesPipeline(false); // (DLSS Ray Reconstruction)
        createTAAPipeline(false);
        createShadowMapPipelines();
        createSSRPipeline();
        createReflectionProbePipelines();
        createIrradianceVolumePipelines();
        createVolumetricFogPipelines();
        createPostEffectPipelines();
        createSceneOutlinePipeline();
        createUIScreenEffectPipelines();
        if (m_rayTracingReady)
        {
            if (m_isEditor)
                createEditorRaycastPipeline(false);
            createShadowMaskPipeline(false);
            createReflectionPipeline(false);
            createRTAOPipeline(false);
            createRayTracingHelpers(); // (and the passes among them that trace)
        }
        // The pipelines above were handed to worker threads where their shaders were cached (PipelineVK): all done before anything
        // draws, those that need the shader compiler built here (with the start-up screen drawn while it waits).
        m_device.finishPipelineBuilds();
        m_startupScreen->SetStep("Preparing the renderer", "Buffers, render targets and the scene's GPU data.");

        createCommandPool();
        createUniformBuffers();
        createSelectedEntityIDBuffers();
        createDescriptorHeaps();
        m_renderGraph.Initialize(m_device, m_resourceHeap, MAX_FRAMES_IN_FLIGHT);
        m_renderGraph.SetLogCallback(&NoxRGLogCallback, nullptr);
        m_renderGraph.SetTaskDispatcher(&GetRGTaskDispatcher());
        m_renderGraph.SetProfilerHooks(MakeRGProfilerHooks());
        // A compute queue's command buffer binds the heaps only (no raster state on that queue).
        m_renderGraph.SetCommandBufferSetup([this](nri::CommandBuffer& cmd, nri::QueueType queue)
        {
            if (queue == NRI_QUEUE_COMPUTE)
                cmd.bindDescriptorHeaps(&m_resourceHeap, &m_samplerHeap);
            else
                applyCommandBufferBaseline(cmd);
        });
        m_renderGraph.SetAsyncCompute(m_asyncComputeEnabled);
        createTextureImage();
        createSceneResources();
        // PBR
        createDeferredLightingPipeline(false);
        createSSAOPipeline(false);
        createSSAOBlurPipeline(false);
        createSSAOKernel();
        createDenoiser();
        // ReSTIR GI/DI static data, ReSTIR PT context
        m_lightPDFMipLevels = static_cast<uint32_t>(log2(static_cast<double>(m_lightPDFTextureSize)));
        createRTXDINeighborOffsets();
        createReSTIRPTContext();


        // Allocate baseline capacities for dynamic GPU buffers so vectors are NEVER empty
        m_gpuScene.Initialize(m_device, MAX_FRAMES_IN_FLIGHT);

        m_DrawListBufferCapacity = sizeof(uint32_t) * 1024;
        createDrawListBuffers(m_DrawListBufferCapacity);

        m_BoneBufferCapacity = sizeof(glm::mat4) * 64;
        createBoneBuffer(m_BoneBufferCapacity);
        m_morphWeightBufferCapacity = sizeof(float) * 256;
        createMorphWeightBuffers(m_morphWeightBufferCapacity);

        initGeometryBuffers();

        // The procedural sky's pipelines with the others, behind the start-up screen: made when a sky was first selected, they took
        // ~5 s of compiling there (on every start after a shader change).
        createProceduralSkyPipelines();
        createGeometryStreamingPipelines();

        // Create every resource needed for PBR
    }

    void Renderer::cleanupSwapChain()
    {
        m_swapChain.reset();
    }

    void Renderer::recreateSwapChain()
    {
        /*
        int width = 0, height = 0;
        SDL_GetWindowSizeInPixels(m_window, &width, &height);
        while (width == 0 || height == 0)
        {
            SDL_Event event;
            SDL_WaitEvent(&event);
    
            SDL_GetWindowSizeInPixels(m_window, &width, &height);
        }
        */

        m_device.waitIdle();

        cleanupSwapChain();
        createSwapChain();

        // The game renders at the window's size: a new swapchain size (a resize, fullscreen, Alt+Enter) is a new output size, so the
        // render size (DLSS's optimal one for it), every render target, NRD and the DLSS feature follow it. Without this the render
        // size stayed the first window's and DLSS rejected every frame ("RenderSubrect outside of Min / Max dynamic res").
        if (!m_isEditor)
        {
            applyRenderResolution();
            return;
        }
        createSceneResources();

        // Output-resolution graph targets follow the new swapchain size by themselves.
        if (m_renderSize.width > 0 && m_renderSize.height > 0)
        {
            createDenoiser();
        }
        m_renderGraph.ResetHistory(NRDHistoryKey);
        m_pathTracerSampleCount = 0;
    }

    void Renderer::createSwapChain()
    {
        int width = 0, height = 0;
        m_window->getSizeInPixels(width, height);
        nri::SwapchainDesc scDesc{};
        scDesc.width = static_cast<uint32_t>(width);
        scDesc.height = static_cast<uint32_t>(height);
        scDesc.vsync = m_vSync;
        scDesc.window = m_window->GetNativeWindowHandle();
        m_swapChain = nri::createSwapchain(m_device, scDesc);
        m_swapChainExtent = m_swapChain.getExtent();
    }

    void Renderer::setVSync(bool enabled)
    {
        if (m_vSync != enabled)
        {
            m_vSync = enabled;
            recreateSwapChain(); // Rebuild swapchain with the new Present Mode
        }
    }

    void Renderer::onViewportSizeChange(nri::Extent2D size)
    {
        // Debounced -- see m_viewportResizePending's declaration in Renderer.h for why this no longer
        // calls applyRenderResolution() synchronously. EditorLayer.cpp calls this every frame the ImGui
        // viewport panel's size differs from ours, which during a live drag is every frame; the actual
        // (expensive) rebuild is deferred to applyPendingRenderResolutionIfNeeded() and only happens once
        // the size has been stable for a short settle window.
        //
        // EditorLayer compares against the APPLIED size (getViewPortSize), so it keeps calling this
        // every frame with the same value until the apply happens - restarting the timer on those
        // repeats meant the settle window never elapsed and the render targets never resized, leaving
        // them at the startup size and offsetting mouse picking toward the top-left.
        // Nothing to do when it is the size already in use and no other resize is waiting.
        if (!m_viewportResizePending && size.width == m_viewportSize.width && size.height == m_viewportSize.height)
            return;

        if (m_viewportResizePending &&
            size.width == m_pendingViewportSize.width && size.height == m_pendingViewportSize.height)
            return;

        m_pendingViewportSize = size;
        m_viewportResizePending = true;
        m_lastViewportResizeRequestTime = std::chrono::steady_clock::now();
    }

    namespace
    {
        // A preset sets every renderer feature it covers, on or off (what it does not name is left as it is).
        struct QualityPresetSettings
        {
            bool RayTracing = true;   // the hybrid RT master switch (off: nothing traced, the TLAS not built)
            bool RTShadows = true;
            bool RTReflections = true;
            bool RTAO = false;        // else SSAO (SSAOMethod)
            uint32_t DiffuseGI = 3;   // 0 IBL, 1 DDGI, 2 ReSTIR GI, 3 screen probes (DDGI underneath), 4 raster probe volume
            uint32_t ScreenProbeTile = 16; // pixels per screen probe
            uint32_t DirectLighting = 0; // 0 the loop (a shadow ray per light in range), 1 ReSTIR DI (one resampled light per pixel)
            nri::UpscalerMode Upscale = NRI_UPSCALER_MODE_QUALITY;
            bool RTRefraction = false; // smooth glass traced (H3); else the screen-space refraction only
            uint32_t RTDivisor = 1;    // ray tracing resolution: 1 every pixel, 2 one of each 2 x 2 block
            uint32_t ShadowRayLights = 0; // the shadow-ray budget a pixel (strongest lights); 0 every light
            Renderer::SunShadowMode SunShadows = Renderer::SunShadowMode::RayTraced;
            Renderer::LocalShadowMode LocalShadows = Renderer::LocalShadowMode::RayTraced;
            // The raster versions (RS1-RS5): off on the RT rungs.
            bool ContactShadows = false;
            Renderer::SSAOMethod AmbientOcclusion = Renderer::SSAOMethod::Classic;
            bool SSR = true; // where the RT reflections do not run (ray tracing off, its reflections off): SSR stands in, as in Unreal
            bool SSGI = false;
            bool HalfResolutionEffects = false; // GTAO, SSR and the SSGI's denoiser at half the width and height
            bool VariableRateLighting = false;  // neighbouring pixels of a smooth surface share their light (not with ray traced shadows)
            uint32_t FogCellPixels = 8;         // volumetric fog: pixels a froxel is wide
            bool RayReconstruction = true; // DLSS Ray Reconstruction denoises the RT effects (where the GPU has it)
            int OIT = -1;                  // order-independent transparency: 0 off, 1 weighted blended, 2 AVBOIT, -1 left as it is
        };

        QualityPresetSettings GetQualityPresetSettings(Renderer::RenderQuality quality)
        {
            QualityPresetSettings preset;
            // The raster rungs: no ray tracing at all -- the TLAS is not built, every effect has its raster version.
            auto raster = [&preset]()
            {
                preset.RayTracing = false;
                preset.RTShadows = false;
                preset.RTReflections = false;
                preset.RTAO = false;
                preset.DiffuseGI = 4; // the raster probe volume (an Irradiance Volume component over the area; IBL elsewhere)
                preset.SunShadows = Renderer::SunShadowMode::ShadowMaps;
                preset.LocalShadows = Renderer::LocalShadowMode::ShadowMaps;
                preset.SSR = true; // screen-space reflections (reflection probes off screen)
                preset.RayReconstruction = false;
                preset.HalfResolutionEffects = true;
                preset.VariableRateLighting = true;
                preset.FogCellPixels = 16;
            };
            switch (quality)
            {
            case Renderer::RenderQuality::RasterLow:
                raster();
                preset.AmbientOcclusion = Renderer::SSAOMethod::Classic;
                preset.Upscale = NRI_UPSCALER_MODE_PERFORMANCE;
                break;
            case Renderer::RenderQuality::RasterMedium:
                raster();
                preset.ContactShadows = true;
                preset.AmbientOcclusion = Renderer::SSAOMethod::GTAO;
                preset.Upscale = NRI_UPSCALER_MODE_BALANCED;
                break;
            case Renderer::RenderQuality::RasterHigh:
                // (The old Raster (All) without its ray traced reflections: a raster rung traces nothing. Turning Ray Traced
                // Reflections on in Renderer Settings brings them back, as Custom.)
                raster();
                preset.ContactShadows = true;
                preset.AmbientOcclusion = Renderer::SSAOMethod::GTAO;
                preset.SSGI = true;
                preset.OIT = 2; // AVBOIT
                break;
            // Direct light: the loop on every rung (ReSTIR DI stays selectable; the user found it broken, 2026-10-19).
            case Renderer::RenderQuality::RayTracedLow:
                preset.RTReflections = false;
                preset.ScreenProbeTile = 24;
                preset.Upscale = NRI_UPSCALER_MODE_PERFORMANCE;
                preset.RTDivisor = 2;
                preset.ShadowRayLights = 4;
                break;
            case Renderer::RenderQuality::RayTracedMedium:
                preset.Upscale = NRI_UPSCALER_MODE_BALANCED;
                preset.ShadowRayLights = 8;
                break;
            case Renderer::RenderQuality::RayTracedHigh:
                preset.RTAO = true;
                preset.RTRefraction = true;
                break;
            case Renderer::RenderQuality::RayTracedUltra:
                // Everything traced at full resolution, DLSS Ray Reconstruction (High's features, every light shadowed).
                preset.RTAO = true;
                preset.RTRefraction = true;
                preset.OIT = 2; // AVBOIT
                break;
            default:
                break;
            }
            return preset;
        }

    }

    void Renderer::setRayTracingEnabled(bool enabled)
    {
        if (enabled && !isRayTracingAvailable())
        {
            NOX_CORE_WARN("Ray tracing stays off: {}", getRayTracingUnavailableReason());
            enabled = false;
        }
        m_rayTracingWanted = enabled;
        applyRayTracingState();
    }

    void Renderer::setPathTracingEnabled(bool enabled)
    {
        if (enabled && !isRayTracingAvailable())
        {
            NOX_CORE_WARN("Path tracing stays off: {}", getRayTracingUnavailableReason());
            enabled = false;
        }
        m_pathTracingWanted = enabled;
        applyRayTracingState();
    }

    void Renderer::setDebugMode(uint32_t mode)
    {
        if (mode >= 16 && mode <= 19 && !isRayTracingAvailable())
            mode = 0;
        m_debugModeWanted = mode;
        applyRayTracingState();
    }

    void Renderer::setRayTracingAllowed(bool allowed)
    {
        if (m_rayTracingAllowed == allowed)
            return;
        m_rayTracingAllowed = allowed;
        if (!isRayTracingAvailable())
        {
            m_rayTracingWanted = false;
            m_pathTracingWanted = false;
            m_qualityWhenReady = RenderQuality::Custom;
            if (m_debugModeWanted >= 16 && m_debugModeWanted <= 19)
                m_debugModeWanted = 0;
        }
        applyRayTracingState();
    }

    void Renderer::applyRayTracingState()
    {
        const bool usable = m_rayTracingReady && isRayTracingAvailable();
        const bool enabled = m_rayTracingWanted && usable;
        if (m_rayTracingEnabled != enabled)
        {
            m_rayTracingEnabled = enabled;
            m_renderGraph.ResetHistory(NRDHistoryKey);
        }
        m_pathTracingEnabled = m_pathTracingWanted && usable;
        m_debugMode = m_debugModeWanted >= 16 && m_debugModeWanted <= 19 && !usable ? 0 : m_debugModeWanted;
    }

    const char* Renderer::getRayTracingUnavailableReason() const
    {
        return !m_rayTracingSupported ? "this graphics card or its driver has no ray tracing"
             : !m_rayTracingAllowed   ? "the project does not use it (Project Settings > Rendering > Ray Tracing)"
             : m_rayTracingFailed     ? "its shaders could not be built (the log says why)"
                                      : "";
    }

    void Renderer::createDenoiser()
    {
        // NRD keeps size-dependent internal state; its textures are render graph resources.
        if (m_renderSize.width == 0 || m_renderSize.height == 0)
            return;
        if (m_denoiser)
            m_denoiser.resize(m_renderSize.width, m_renderSize.height);
        else if (m_rayTracingReady && isNRDAvailable())
            m_denoiser = nri::createDenoiser(m_device, { .width = m_renderSize.width, .height = m_renderSize.height });
    }

    Renderer::RenderQuality Renderer::GetAvailableQuality(RenderQuality quality) const
    {
        if (!IsRayTracedQuality(quality) || isRayTracingAvailable())
            return quality;
        return quality == RenderQuality::RayTracedLow ? RenderQuality::RasterLow
             : quality == RenderQuality::RayTracedMedium ? RenderQuality::RasterMedium : RenderQuality::RasterHigh;
    }

    void Renderer::ApplyQualityPreset(RenderQuality quality)
    {
        if (const RenderQuality available = GetAvailableQuality(quality); available != quality)
        {
            NOX_CORE_INFO("Render quality: {} instead of {} ({})", GetQualityName(available), GetQualityName(quality), getRayTracingUnavailableReason());
            quality = available;
        }
        if (quality == RenderQuality::Custom)
            return;
        m_qualityWhenReady = RenderQuality::Custom;
        if (IsRayTracedQuality(quality) && !m_rayTracingReady)
        {
            // Switched on in a program that runs without it: the picture keeps its quality until ray tracing is prepared, then changes once.
            m_qualityWhenReady = quality;
            m_settingsWhenReady = {};
            return;
        }

        m_appliedQuality = quality;
        const QualityPresetSettings preset = GetQualityPresetSettings(quality);
        setPathTracingEnabled(false);
        setRayTracingEnabled(preset.RayTracing);
        setRayTracingShadows(preset.RTShadows);
        setNRDShadowsEnabled(isNRDAvailable());
        setRayTracingReflections(preset.RTReflections);
        if (preset.RTReflections && isNRDAvailable())
            setNRDReflectionDenoiser(Nox::NRDReflectionDenoiser::REBLUR);
        if (preset.RTAO)
            setRTAOEnabled(true);
        else
            setSSAOEnabled(true);
        setSSAOMethod(preset.AmbientOcclusion);
        setDiffuseGIMode(preset.DiffuseGI);
        setDDGIEnabled(preset.DiffuseGI == 1 || preset.DiffuseGI == 3);
        m_screenProbeTileSize = preset.ScreenProbeTile;
        if (preset.DiffuseGI == 2 && isNRDAvailable())
            setNRDGIDenoiser(Nox::NRDDiffuseDenoiser::REBLUR);
        setDirectLightingMode(preset.DirectLighting);
        if (preset.DirectLighting == 1 && isNRDAvailable())
            setNRDDIDenoiser(Nox::NRDDiffuseDenoiser::REBLUR);
        if (isDLSSSupported())
        {
            setDLSSEnabled(true);
            setUpscaleMode(preset.Upscale);
            if (isDLSSRayReconstructionSupported())
                setDLSSRayReconstructionEnabled(preset.RayReconstruction);
        }
        setRefractionEnabled(true);
        setRTRefractionEnabled(preset.RTRefraction);
        setRayTracingResolutionDivisor(preset.RTDivisor);
        setShadowRayLightLimit(preset.ShadowRayLights);
        setSunShadowMode(preset.SunShadows);
        setShadowsEnabled(true); // every rung has shadows
        setLocalShadowMode(preset.LocalShadows);
        setContactShadowsEnabled(preset.ContactShadows);
        setSSREnabled(preset.SSR);
        setSSGIEnabled(preset.SSGI);
        setHalfResolutionEffects(preset.HalfResolutionEffects);
        setVariableRateLighting(preset.VariableRateLighting);
        setVolumetricFogCellPixels(preset.FogCellPixels);
        // (never the exposure: the camera's, the same picture on every rung)
        if (preset.OIT >= 0)
        {
            setOITEnabled(preset.OIT != 0);
            if (preset.OIT != 0)
                setOITMethod(preset.OIT == 2 ? OITMethod::AVBOIT : OITMethod::WeightedBlended);
        }
        // DDGI's probes trace in turn: a quarter a frame on the fallback rung, half on the others; two cascades on the fallback rung.
        // Under the screen probes DDGI is only the second bounce: a quarter of its probes a frame is plenty.
        m_ddgiUpdateStride = (quality == RenderQuality::RayTracedLow || preset.DiffuseGI == 3) ? 4u : 2u;
        m_ddgiCascadeCount = quality == RenderQuality::RayTracedLow ? 2u : 3u;
        NOX_CORE_INFO("Render quality: {}", GetQualityName(quality));
    }

    Renderer::RenderQuality Renderer::GetCurrentQuality() const
    {
        // The one that was picked while its settings hold: a preset leaves some settings as they were, so two can match (Ray Traced High after
        // Raster High keeps order-independent transparency on, which is all that Ray Traced Ultra adds). Then the most specific first.
        for (RenderQuality quality : { m_appliedQuality, RenderQuality::RayTracedUltra, RenderQuality::RasterHigh, RenderQuality::RasterMedium, RenderQuality::RasterLow,
                                       RenderQuality::RayTracedLow, RenderQuality::RayTracedMedium, RenderQuality::RayTracedHigh })
        {
            if (quality == RenderQuality::Custom)
                continue;
            const QualityPresetSettings preset = GetQualityPresetSettings(quality);
            const bool upscaleMatches = !isDLSSSupported() || (m_dlssEnabled && m_dlssMode == preset.Upscale);
            const bool rrMatches = !isDLSSSupported() || !isDLSSRayReconstructionSupported() || m_dlssRayReconstructionEnabled == preset.RayReconstruction;
            const bool ssaoMatches = preset.RTAO ? m_rtaoEnabled : (m_ssaoEnabled && m_ssaoMethod == preset.AmbientOcclusion);
            const bool oitMatches = preset.OIT < 0 || (m_oitEnabled == (preset.OIT != 0) &&
                                                               (preset.OIT == 0 || (m_oitMethod == OITMethod::AVBOIT) == (preset.OIT == 2)));
            if (!m_pathTracingWanted && m_shadowsEnabled && m_rayTracingWanted == preset.RayTracing && m_rayTracingShadows == preset.RTShadows &&
                m_rayTracingReflections == preset.RTReflections && ssaoMatches && m_diffuseGIMode == preset.DiffuseGI &&
                m_directLightingMode == preset.DirectLighting && m_rtRefractionEnabled == preset.RTRefraction && upscaleMatches &&
                m_rtSubsample == preset.RTDivisor && m_shadowRayLightLimit == preset.ShadowRayLights &&
                m_sunShadowMode == preset.SunShadows && m_localShadowMode == preset.LocalShadows && m_contactShadows == preset.ContactShadows &&
                m_ssrEnabled == preset.SSR && m_ssgiEnabled == preset.SSGI && rrMatches && oitMatches)
                return quality;
        }
        return RenderQuality::Custom;
    }

    Renderer::RenderQuality Renderer::GetRecommendedQuality() const
    {
        // The device's memory budget (most of its VRAM): ReSTIR GI / DI, RT reflections and their denoisers need the room and the
        // speed that come with the bigger cards. Asked from the device: the frame's budget is only measured once frames run.
        uint64_t budget = m_memoryBudget.GetDeviceBudget();
        if (budget == 0 && m_device)
        {
            std::vector<nri::MemoryHeapStats> heaps = m_device.getMemoryStats();
            for (const nri::MemoryHeapStats& heap : heaps)
            {
                if (heap.deviceLocal)
                    budget = std::max(budget, heap.budget);
            }
        }
        const double gigabytes = static_cast<double>(budget) / (1024.0 * 1024.0 * 1024.0);
        int rung = gigabytes <= 0.0 ? 1 : gigabytes < 6.5 ? 0 : gigabytes < 10.0 ? 1 : 2;
        // The cost grows with the pixels: without DLSS every ray traced effect runs at the output's size, so a rung lower; above
        // 1440p (4K) the same, unless the card has the memory of the top rung's twice over.
        const nri::Extent2D output = getOutputSize();
        const uint64_t pixels = static_cast<uint64_t>(output.width) * output.height;
        if (!isRayTracingAvailable())
        {
            // A raster rung: by memory alone, shadow maps and the screen-space effects cost far less than rays.
            rung = gigabytes <= 0.0 ? 1 : gigabytes < 3.5 ? 0 : gigabytes < 6.5 ? 1 : 2;
            if (pixels > 2560ull * 1440ull * 3 / 2 && gigabytes < 10.0)
                --rung;
            return rung <= 0 ? RenderQuality::RasterLow : rung == 1 ? RenderQuality::RasterMedium : RenderQuality::RasterHigh;
        }
        if (!isDLSSSupported())
            --rung;
        if (pixels > 2560ull * 1440ull * 3 / 2 && gigabytes < 20.0)
            --rung;
        return rung <= 0 ? RenderQuality::RayTracedLow : rung == 1 ? RenderQuality::RayTracedMedium : RenderQuality::RayTracedHigh;
    }

    const char* Renderer::GetQualityName(RenderQuality quality)
    {
        switch (quality)
        {
        case RenderQuality::RasterLow: return "Raster Low";
        case RenderQuality::RasterMedium: return "Raster Medium";
        case RenderQuality::RasterHigh: return "Raster High";
        case RenderQuality::RayTracedLow: return "Ray Traced Low";
        case RenderQuality::RayTracedMedium: return "Ray Traced Medium";
        case RenderQuality::RayTracedHigh: return "Ray Traced High";
        case RenderQuality::RayTracedUltra: return "Ray Traced Ultra";
        default: return "Custom";
        }
    }

    Renderer::RenderQuality Renderer::ParseQualityName(const std::string& name, RenderQuality fallback)
    {
        for (RenderQuality quality : QualityPresets)
        {
            if (name == GetQualityName(quality))
                return quality;
        }
        if (name == GetQualityName(RenderQuality::Custom))
            return RenderQuality::Custom;
        // The names projects saved before 2026-12-03 (the first three rungs were ray traced).
        if (name == "Low")
            return RenderQuality::RayTracedLow;
        if (name == "Medium")
            return RenderQuality::RayTracedMedium;
        if (name == "High")
            return RenderQuality::RayTracedHigh;
        if (name == "Ray Traced (All)")
            return RenderQuality::RayTracedUltra;
        if (name == "Raster (All)")
            return RenderQuality::RasterHigh;
        return fallback;
    }

    void Renderer::ApplyQualitySetting(const std::string& setting)
    {
        if (setting == "Auto")
            ApplyQualityPreset(GetRecommendedQuality());
        else
            ApplyQualityPreset(ParseQualityName(setting, RenderQuality::Custom));
    }

    void Renderer::ApplyProjectRendererSettings(const ProjectRendererSettings& settings)
    {
        if (m_qualityWhenReady != RenderQuality::Custom) // (they go on top of that preset)
        {
            m_settingsWhenReady = settings;
            return;
        }
        if (settings.RayTracingResolution >= 1)
            setRayTracingResolutionDivisor(static_cast<uint32_t>(settings.RayTracingResolution));
        // (what needs ray tracing stays the preset's where there is none)
        const bool traced = isRayTracingAvailable();
        if (settings.DiffuseGI >= 0 && settings.DiffuseGI <= 4 && (traced || settings.DiffuseGI == 0 || settings.DiffuseGI == 4))
        {
            setDiffuseGIMode(static_cast<uint32_t>(settings.DiffuseGI));
            setDDGIEnabled(settings.DiffuseGI == 1 || settings.DiffuseGI == 3); // screen probes keep DDGI underneath
        }
        if (settings.ShadowedLights >= 0)
            setShadowRayLightLimit(static_cast<uint32_t>(settings.ShadowedLights));
        if (settings.OIT >= 0)
        {
            setOITEnabled(settings.OIT != 0);
            if (settings.OIT != 0)
                setOITMethod(settings.OIT == 2 ? OITMethod::AVBOIT : OITMethod::WeightedBlended);
        }
        if (settings.Upscaler >= 0 && settings.Upscaler <= 5 && isDLSSSupported()) // (as nri::UpscalerMode)
        {
            setDLSSEnabled(settings.Upscaler != 0);
            if (settings.Upscaler != 0)
                setUpscaleMode(static_cast<nri::UpscalerMode>(settings.Upscaler));
        }
        if (settings.TAA >= 0)
            setTAAEnabled(settings.TAA != 0);
        if (settings.Shadows >= 0)
            setShadowsEnabled(settings.Shadows != 0);
        if (settings.SunShadows >= 0 && settings.SunShadows <= 1)
            setSunShadowMode(static_cast<SunShadowMode>(settings.SunShadows));
        if (settings.LocalShadows >= (traced ? 0 : 1) && settings.LocalShadows <= 1)
            setLocalShadowMode(static_cast<LocalShadowMode>(settings.LocalShadows));
        if (settings.ContactShadows >= 0)
            setContactShadowsEnabled(settings.ContactShadows != 0);
        if (settings.SSAOMethod >= 0 && settings.SSAOMethod <= 1)
            setSSAOMethod(static_cast<SSAOMethod>(settings.SSAOMethod));
        if (settings.SSR >= 0)
            setSSREnabled(settings.SSR != 0);
        if (settings.SSGI >= 0)
            setSSGIEnabled(settings.SSGI != 0);
        if (settings.VariableRateLighting >= 0)
            setVariableRateLighting(settings.VariableRateLighting != 0);
        if (settings.VolumetricFog >= 0)
            setVolumetricFogEnabled(settings.VolumetricFog != 0);
        if (settings.Bloom >= 0)
            m_postEffects.Bloom = settings.Bloom != 0;
        if (settings.DepthOfField >= 0)
            m_postEffects.DepthOfField = settings.DepthOfField != 0;
        if (settings.MotionBlur >= 0)
            m_postEffects.MotionBlur = settings.MotionBlur != 0;
    }

    void Renderer::setDLSSEnabled(bool enabled)
    {
        if (m_dlssEnabled == enabled) return;
        m_dlssEnabled = enabled;
        m_pendingRenderResolutionUpdate = true;
    }

    void Renderer::setUpscaleMode(nri::UpscalerMode mode)
    {
        if (m_dlssMode == mode) return;
        m_dlssMode = mode;
        if (m_dlssEnabled)
            m_pendingRenderResolutionUpdate = true;
    }

    void Renderer::setUpscaleModel(nri::UpscalerModel model)
    {
        if (m_dlssModel == model) return;
        m_dlssModel = model;
        m_renderGraph.ResetHistory(DLSSHistoryKey); // another network: its history starts again
    }

    void Renderer::setDLSSRayReconstructionEnabled(bool enabled)
    {
        if (m_dlssRayReconstructionEnabled != enabled)
        {
            m_dlssRayReconstructionEnabled = enabled;
            m_renderGraph.ResetHistory(DLSSHistoryKey); // Streamline flushes its history without destroying contexts
            // RR has its own optimal-settings query and can select a different input extent than DLSS-SR.
            if (m_dlssEnabled)
                m_pendingRenderResolutionUpdate = true;

            // Mutual Exclusion: DLSS-RR replaces every downstream NRD denoiser (reflections/GI/DI in the
            // hybrid path, or the whole image in the path tracer) -- running both would double-filter.
            if (enabled)
            {
                bool anyDisabled = false;
                if (m_nrdReflectionDenoiser != Nox::NRDReflectionDenoiser::Off)
                {
                    m_nrdReflectionDenoiser = Nox::NRDReflectionDenoiser::Off;
                    anyDisabled = true;
                }
                if (m_nrdGIDenoiser != Nox::NRDDiffuseDenoiser::Off)
                {
                    m_nrdGIDenoiser = Nox::NRDDiffuseDenoiser::Off;
                    anyDisabled = true;
                }
                if (m_nrdDIDenoiser != Nox::NRDDiffuseDenoiser::Off)
                {
                    m_nrdDIDenoiser = Nox::NRDDiffuseDenoiser::Off;
                    anyDisabled = true;
                }
                if (m_nrdPTDenoiser != Nox::NRDDiffuseDenoiser::Off)
                {
                    m_nrdPTDenoiser = Nox::NRDDiffuseDenoiser::Off;
                    anyDisabled = true;
                }
                if (anyDisabled)
                {
                    m_renderGraph.ResetHistory(NRDHistoryKey);
                    NOX_CORE_INFO("[Denoising] {} activated: NRD REBLUR/RELAX automatically disabled (mutually exclusive).", getUpscalerDenoiserName());
                }
            }
        }
    }

    bool Renderer::isNRDAvailable() const
    {
        if (!isRayTracingAvailable())
            return false;
        static const bool binariesPresent = []()
        {
#ifdef _WIN32
            auto hasDll = [](const char* dllName) -> bool
            {
                const char* base = SDL_GetBasePath();
                std::error_code ec;
                if (base && std::filesystem::exists(std::filesystem::path(base) / dllName, ec))
                    return true;
                if (SDL_SharedObject* handle = SDL_LoadObject(dllName))
                {
                    SDL_UnloadObject(handle);
                    return true;
                }
                return false;
            };
            return hasDll("NRD.dll") && hasDll("NRI.dll");
#else
            return true;
#endif
        }();
        return binariesPresent && m_device && nri::isDenoiserAvailable(m_device);
    }

    uint64_t Renderer::ComputeShaderSourceHash(const std::filesystem::path& sourcePath) const
    {
        if (!m_shaderCompiler)
            return 0;
        return m_shaderCompiler.sourceHash(sourcePath.generic_string());
    }

    void Renderer::setNRDReflectionDenoiser(Nox::NRDReflectionDenoiser mode)
    {
        if (!isNRDAvailable())
            mode = Nox::NRDReflectionDenoiser::Off;
        if (m_nrdReflectionDenoiser != mode)
        {
            m_nrdReflectionDenoiser = mode;
            m_renderGraph.ResetHistory(NRDHistoryKey);

            // Mutual Exclusion: NRD REBLUR/RELAX conflicts with upscaler denoising (DLSS-RR / MetalFX Denoised)
            if (mode != Nox::NRDReflectionDenoiser::Off && m_dlssRayReconstructionEnabled)
            {
                m_dlssRayReconstructionEnabled = false;
                m_renderGraph.ResetHistory(DLSSHistoryKey);
                if (m_dlssEnabled)
                    m_pendingRenderResolutionUpdate = true;
                NOX_CORE_INFO("[Denoising] NRD Reflection Denoiser activated: {} automatically disabled (mutually exclusive).", getUpscalerDenoiserName());
            }
        }
    }

    void Renderer::setNRDGIDenoiser(Nox::NRDDiffuseDenoiser mode)
    {
        if (!isNRDAvailable())
            mode = Nox::NRDDiffuseDenoiser::Off;
        if (m_nrdGIDenoiser != mode)
        {
            m_nrdGIDenoiser = mode;
            m_renderGraph.ResetHistory(NRDHistoryKey);

            if (mode != Nox::NRDDiffuseDenoiser::Off && m_dlssRayReconstructionEnabled)
            {
                m_dlssRayReconstructionEnabled = false;
                m_renderGraph.ResetHistory(DLSSHistoryKey);
                if (m_dlssEnabled)
                    m_pendingRenderResolutionUpdate = true;
                NOX_CORE_INFO("[Denoising] NRD GI Denoiser activated: {} automatically disabled (mutually exclusive).", getUpscalerDenoiserName());
            }
        }
    }

    void Renderer::setNRDDIDenoiser(Nox::NRDDiffuseDenoiser mode)
    {
        if (!isNRDAvailable())
            mode = Nox::NRDDiffuseDenoiser::Off;
        if (m_nrdDIDenoiser != mode)
        {
            m_nrdDIDenoiser = mode;
            m_renderGraph.ResetHistory(NRDHistoryKey);

            if (mode != Nox::NRDDiffuseDenoiser::Off && m_dlssRayReconstructionEnabled)
            {
                m_dlssRayReconstructionEnabled = false;
                m_renderGraph.ResetHistory(DLSSHistoryKey);
                if (m_dlssEnabled)
                    m_pendingRenderResolutionUpdate = true;
                NOX_CORE_INFO("[Denoising] NRD DI Denoiser activated: {} automatically disabled (mutually exclusive).", getUpscalerDenoiserName());
            }
        }
    }

    void Renderer::setNRDPTDenoiser(Nox::NRDDiffuseDenoiser mode)
    {
        if (!isNRDAvailable())
            mode = Nox::NRDDiffuseDenoiser::Off;
        if (m_nrdPTDenoiser != mode)
        {
            m_nrdPTDenoiser = mode;
            m_renderGraph.ResetHistory(NRDHistoryKey);

            if (mode != Nox::NRDDiffuseDenoiser::Off && m_dlssRayReconstructionEnabled)
            {
                m_dlssRayReconstructionEnabled = false;
                m_renderGraph.ResetHistory(DLSSHistoryKey);
                if (m_dlssEnabled)
                    m_pendingRenderResolutionUpdate = true;
                NOX_CORE_INFO("[Denoising] NRD Path Tracer Denoiser activated: {} automatically disabled (mutually exclusive).", getUpscalerDenoiserName());
            }
        }
    }

    void Renderer::applyRenderResolution()
    {
        nri::Extent2D outputSize = m_isEditor ? m_viewportSize : m_swapChainExtent;
        if (outputSize.width == 0 || outputSize.height == 0)
            return;

        // While DLSS is disabled we always render 1:1 regardless of the remembered mode, so turning
        // it back on later doesn't require the user to also re-pick a mode.
        nri::UpscalerMode effectiveMode = m_dlssEnabled ? m_dlssMode : NRI_UPSCALER_MODE_OFF;
        const bool useRayReconstruction = m_dlssRayReconstructionEnabled &&
            isDLSSRayReconstructionSupported() && m_rrGuidesPipeline;
        nri::Extent2D optimalSize = outputSize;
        if (effectiveMode != NRI_UPSCALER_MODE_OFF)
        {
            const nri::Upscaler& up = (useRayReconstruction && m_dlssRR) ? m_dlssRR : m_dlssSR;
            if (up)
                optimalSize = up.getOptimalSettings(effectiveMode, outputSize).renderSize;
        }
        m_renderSize = (optimalSize.width > 0 && optimalSize.height > 0) ? optimalSize : outputSize;

#if NOX_PROFILE_STATS
        // Timings measured at the previous resolution / upscale mode are not comparable anymore.
        Profiler::Get().ResetStats();
#endif

        m_device.waitIdle();
        // The game's final image is in the bindless heap: the old one leaves it before the new one is registered.
        if (m_sceneResource && m_sceneResource->GetDescriptorIndexSlot() != ~0u)
            m_resourceHeap.unregisterTexture(m_sceneResource->GetDescriptorIndexSlot());
        createSceneResources();

        // Graph-owned targets and histories follow the new sizes; with the GPU idle, drop the old-size ones right away
        // instead of letting them age out, and invalidate every history (reservoirs, accumulation, NRD, DLSS).
        m_renderGraph.ReleaseResources();


        m_renderGraph.ResetAllHistory();
        createDenoiser();
        createReSTIRPTContext();
        m_pathTracerSampleCount = 0;

        if (m_dlssSR) m_dlssSR.resetViewport();
        if (m_dlssRR) m_dlssRR.resetViewport();
    }

    void Renderer::applyPendingRenderResolutionIfNeeded()
    {
        // Settle window for live viewport-panel resize drags -- see m_viewportResizePending in Renderer.h.
        // 120ms is short enough to feel responsive once you stop dragging, but long enough that a
        // continuous drag (which re-fires onViewportSizeChange every frame) never triggers a rebuild
        // mid-drag, only once after it stops.
        if (m_viewportResizePending)
        {
            constexpr auto settleDelay = std::chrono::milliseconds(120);
            if (std::chrono::steady_clock::now() - m_lastViewportResizeRequestTime >= settleDelay)
            {
                m_viewportResizePending = false;
                m_viewportSize = m_pendingViewportSize;
                applyRenderResolution();
            }
        }

        if (!m_pendingRenderResolutionUpdate)
            return;
        m_pendingRenderResolutionUpdate = false;
        applyRenderResolution();
    }

    void Renderer::createShadowMaskPipeline(bool forceCompile)
    {
        createRayTracingPass(RayTracingPass::ShadowMask, forceCompile);
    }

    void Renderer::createNRDGuidesPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.colorFormats = { NRI_FORMAT_R32_SFLOAT, NRI_FORMAT_R10G10B10A2_UNORM }; // view Z, normal + roughness
        for (const auto& [stage, entryPoint] : { std::pair{ NRI_SHADER_STAGE_TASK, "taskMain" }, std::pair{ NRI_SHADER_STAGE_MESH, "meshMain" },
                                                 std::pair{ NRI_SHADER_STAGE_FRAGMENT, "fragMain" } })
            desc.shaders.push_back({ .stage = stage, .entryPoint = entryPoint, .sourcePath = "assets/shaders/NRDGuides.slang" });
        m_nrdGuidesPipeline = createRayTracingHelper(desc);
    }

    void Renderer::createReflectionPipeline(bool forceCompile)
    {
        createRayTracingPass(RayTracingPass::Reflection, forceCompile);
    }

    void Renderer::bakePathTracerShaderTable()
    {
        if (!m_pathTracerPipeline || m_pathTracerPipeline.hasFailed()) // (built now: hasFailed is final; such a pipeline has no handles)
            return;
        uint32_t handleSize = nriGetPipelineShaderGroupHandleSize(m_pathTracerPipeline.handle());
        if (handleSize == 0) handleSize = nriGetDeviceShaderGroupHandleSize(m_device.handle());
        uint32_t baseAlignment = nriGetPipelineShaderGroupBaseAlignment(m_pathTracerPipeline.handle());
        if (baseAlignment == 0) baseAlignment = nriGetDeviceShaderGroupBaseAlignment(m_device.handle());

        uint32_t missCount = 0;
        const uint32_t* missIndices = nriGetPipelineMissGroupIndices(m_pathTracerPipeline.handle(), &missCount);
        uint32_t hitCount = 0;
        const uint32_t* hitIndices = nriGetPipelineHitGroupIndices(m_pathTracerPipeline.handle(), &hitCount);

        const uint32_t numRayGen = 1;
        const uint32_t numCallable = 0;

        const uint64_t sbtSize = nriCalculateShaderTableSize(numRayGen, missCount, hitCount, numCallable, baseAlignment);

        m_pathTracerSBTBuffer = m_device.createBuffer(nri::BufferDesc{
            .size = sbtSize,
            .usage = NRI_BUFFER_USAGE_SHADER_BINDING_TABLE
        });

        uint8_t* mappedCpuVA = static_cast<uint8_t*>(m_pathTracerSBTBuffer.map(0, sbtSize));
        uint64_t gpuVA = m_pathTracerSBTBuffer.getDeviceAddress();

        uint32_t handlesByteSize = 0;
        const uint8_t* handles = nriGetPipelineShaderGroupHandles(m_pathTracerPipeline.handle(), &handlesByteSize);

        nriBakeShaderTable(
            mappedCpuVA,
            gpuVA,
            handles,
            handleSize,
            baseAlignment,
            static_cast<int32_t>(nriGetPipelineRayGenGroupIndex(m_pathTracerPipeline.handle())),
            missIndices, missCount,
            hitIndices, hitCount,
            nullptr, 0,
            &m_pathTracerSBTState
        );

        m_pathTracerSBTBuffer.unmap();
    }

    void Renderer::preparePathTracerPipeline()
    {
        const bool compute = m_pathTracerCompute;
        if (!compute && m_device.getAPI() == NRI_GRAPHICS_API_METAL) // (no ray tracing pipelines there)
            return;
        nri::Pipeline& pipeline = compute ? m_pathTracerComputePipeline : m_pathTracerPipeline;
        if (pipeline)
            return;
        PathTracerBuild& build = m_pathTracerBuilds[compute ? 1 : 0];
        if (build.Failed)
            return;
        if (build.Task.valid())
        {
            if (build.Task.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return;
            try
            {
                nri::Pipeline built = build.Task.get();
                // (Material graphs built or removed meanwhile: it compiled from the wrong ones, begun again below.)
                if (build.GraphMasks == m_rayTracingGraphMasks && build.GraphMasksHash == m_rayTracingGraphMasksHash && build.Voxels == m_rayTracingVoxels)
                {
                    pipeline = std::move(built);
                    if (!compute)
                        bakePathTracerShaderTable();
                    NOX_CORE_INFO("Path tracer: shaders ready after {:.1f} s",
                                  std::chrono::duration<double>(std::chrono::steady_clock::now() - build.Began).count());
                    return;
                }
            }
            catch (const std::exception& e)
            {
                build.Failed = true;
                NOX_CORE_ERROR("Path tracer: its shaders could not be built, the image stays the normal renderer's ({})", e.what());
                return;
            }
        }
        NOX_CORE_INFO("Path tracer: loading its shaders (path tracing is on for the first time); the normal image stays until they are ready");
        build.Used = true;
        build.Began = std::chrono::steady_clock::now();
        build.GraphMasks = m_rayTracingGraphMasks;
        build.GraphMasksHash = m_rayTracingGraphMasksHash;
        build.Voxels = m_rayTracingVoxels;
        nri::PipelineDesc desc = rayTracingPassDesc(compute ? RayTracingPass::PathTracerCompute : RayTracingPass::PathTracer, m_rayTracingGraphMasks, m_rayTracingVoxels, false);
        desc.buildNow = true;
        build.Task = std::async(std::launch::async, [this, desc = std::move(desc)]() { return createBuiltPipeline(desc); });
    }

    std::function<void()> Renderer::GetPathTracerPackagingBuild(bool voxelWorlds)
    {
        if (voxelWorlds)
            CustomLitShaders::WriteVoxelRayVariants(); // (they ship beside the other generated sources: a binary is found by its source's hash)
        const NriGraphicsAPI api = m_device.getAPI();
        const char* const portable = api == NRI_GRAPHICS_API_D3D12 ? ".dxil.bin" : api == NRI_GRAPHICS_API_METAL ? ".nrmtl" : ".spv";
        const auto cached = [&](const std::string& source, const std::string& entryPoint)
        {
            // <cache>/<stem>/<stem>.<stage>.<entry point>.<source hash><portable>
            const std::string end = "." + entryPoint + "." + std::to_string(ComputeShaderSourceHash(source)) + portable;
            std::error_code error;
            for (const auto& file : std::filesystem::directory_iterator(m_shaderCacheDirectory / std::filesystem::path(source).stem(), error))
                if (file.path().filename().string().ends_with(end))
                    return true;
            return false;
        };
        std::vector<nri::PipelineDesc> missing;
        // (The plain shaders also with material graphs: a game whose graph variants fail falls back to them.)
        const auto add = [&](nri::PipelineDesc desc)
        {
            if (!std::all_of(desc.shaders.begin(), desc.shaders.end(), [&](const auto& shader) { return cached(shader.sourcePath, shader.entryPoint); }))
                missing.push_back(std::move(desc));
        };
        for (const bool voxels : { false, true })
            for (const bool graphMasks : { false, true })
                for (size_t i = 0; i < static_cast<size_t>(RayTracingPass::Count); ++i)
                {
                    const RayTracingPass pass = static_cast<RayTracingPass>(i);
                    const bool pathTracer = pass == RayTracingPass::PathTracer || pass == RayTracingPass::PathTracerCompute;
                    if ((voxels ? !voxelWorlds : !pathTracer) || (graphMasks && (!m_rayTracingGraphMasks || !hasGraphVariant(pass))) ||
                        (pass == RayTracingPass::PathTracer && api == NRI_GRAPHICS_API_METAL) || pass == RayTracingPass::EditorRaycast)
                        continue;
                    add(rayTracingPassDesc(pass, graphMasks, voxels, true));
                }
        if (voxelWorlds && m_customLitPipeline)
            add(customLitDeferredDesc(true, true, true));
        if (voxelWorlds && m_transparentLitCustomPipeline)
            add(customLitForwardDesc(true, m_customLitStatus.GraphCount > 0, "fragMain", true, true));
        if (missing.empty())
            return {};
        return [this, missing = std::move(missing)]()
        {
            for (const nri::PipelineDesc& desc : missing)
                createBuiltPipeline(desc);
        };
    }

    void Renderer::createPathTracerPipeline(bool forceCompile)
    {
        // The path tracer itself only once it is used (preparePathTracerPipeline); a hot reload makes again what exists.
        for (PathTracerBuild& build : m_pathTracerBuilds)
        {
            build.Task = {}; // (one still building has the old text: waited for, then begun again)
            build.Failed = false;
        }
        if (m_pathTracerPipeline)
        {
            m_pathTracerPipeline = m_device.createPipeline(rayTracingPassDesc(RayTracingPass::PathTracer, m_rayTracingGraphMasks, m_rayTracingVoxels, forceCompile), m_shaderCompiler.handle());
            bakePathTracerShaderTable();
        }
        if (m_pathTracerComputePipeline)
            m_pathTracerComputePipeline = m_device.createPipeline(rayTracingPassDesc(RayTracingPass::PathTracerCompute, m_rayTracingGraphMasks, m_rayTracingVoxels, forceCompile), m_shaderCompiler.handle());

        nri::PipelineDesc environmentDesc{};
        environmentDesc.type = NRI_PIPELINE_COMPUTE;
        environmentDesc.forceCompile = forceCompile;
        environmentDesc.shaders.push_back({ NRI_SHADER_STAGE_COMPUTE, "buildMain", "assets/shaders/PathTracer/EnvironmentImportance.slang" });
        m_ptEnvironmentBuildPipeline = createRayTracingHelper(environmentDesc);
        environmentDesc.shaders.front().entryPoint = "reduceMain";
        m_ptEnvironmentReducePipeline = createRayTracingHelper(environmentDesc);


        nri::PipelineDesc decodeDesc{};
        decodeDesc.type = NRI_PIPELINE_COMPUTE;
        decodeDesc.forceCompile = forceCompile;
        decodeDesc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_COMPUTE,
            .entryPoint = "compMain",
            .sourcePath = "assets/shaders/YCoCgDecodeInPlace.slang"
        });
        m_ycocgDecodePipeline = createRayTracingHelper(decodeDesc);

        nri::PipelineDesc compositeDesc{};
        compositeDesc.type = NRI_PIPELINE_COMPUTE;
        compositeDesc.forceCompile = forceCompile;
        compositeDesc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_COMPUTE,
            .entryPoint = "compositeMain",
            .sourcePath = "assets/shaders/PTComposite.slang"
        });
        m_ptCompositePipeline = createRayTracingHelper(compositeDesc);


    }

    void Renderer::updateDDGIVolume()
    {
        const glm::ivec3 counts(static_cast<int>(m_ddgiProbeCountX), static_cast<int>(m_ddgiProbeCountY), static_cast<int>(m_ddgiProbeCountZ));
        const uint32_t cascadeCount = getDDGICascadeCount();
        uniformData.ddgiCascadeCount = cascadeCount;
        glm::vec3 ddgiShaderOrigin(0.0f); // the first cascade's origin in the GPU's world space
        uniformData.ddgiUpdateStride = std::max(m_ddgiUpdateStride, 1u);

        if (m_ddgiFollowCamera && counts.x > 1 && counts.y > 1 && counts.z > 1)
        {
            // Each cascade centered on the camera, snapped to whole cells of the grid its probes belong to wherever it is, and
            // DDGI Cascade Scale times wider than the one inside it. The cells are found from the camera's world position (large
            // world coordinates): a moved render origin changes neither which cells a cascade covers nor where they are stored, only
            // where the GPU's world space puts them.
            const glm::dvec3 camera = m_renderOrigin + glm::dvec3(glm::vec3(uniformData.cameraWorldPos));
            glm::vec3 spacing = glm::max(m_ddgiSpacingMeters, glm::vec3(0.05f)) * WorldUnits::PerMeter();
            const float scale = std::max(m_ddgiCascadeScale, 1.5f);
            for (uint32_t index = 0; index < 4; ++index, spacing *= scale)
            {
                shaderio::DDGICascade& cascade = uniformData.ddgiCascades[index];
                cascade = {};
                if (index >= cascadeCount)
                    continue;
                const glm::ivec3 gridMin = glm::ivec3(glm::floor(camera / glm::dvec3(spacing))) - counts / 2;
                // A new cascade (or a new spacing): every probe of it starts over.
                const glm::ivec3 shift = index < m_ddgiPlacedCascades && spacing == m_ddgiCascadeSpacing[index] ? gridMin - m_ddgiCascadeGridMin[index] : counts;
                m_ddgiCascadeGridMin[index] = gridMin;
                m_ddgiCascadeSpacing[index] = spacing;

                const glm::vec3 origin = glm::vec3(glm::dvec3(gridMin) * glm::dvec3(spacing) - m_renderOrigin);
                cascade.originX = origin.x;
                cascade.originY = origin.y;
                cascade.originZ = origin.z;
                cascade.spacingX = spacing.x;
                cascade.spacingY = spacing.y;
                cascade.spacingZ = spacing.z;
                cascade.scrollX = static_cast<uint32_t>(((gridMin.x % counts.x) + counts.x) % counts.x);
                cascade.scrollY = static_cast<uint32_t>(((gridMin.y % counts.y) + counts.y) % counts.y);
                cascade.scrollZ = static_cast<uint32_t>(((gridMin.z % counts.z) + counts.z) % counts.z);
                cascade.shiftX = shift.x;
                cascade.shiftY = shift.y;
                cascade.shiftZ = shift.z;
                if (index == 0)
                {
                    m_ddgiGridOrigin = glm::vec3(glm::dvec3(gridMin) * glm::dvec3(spacing)); // (world space: what the panel shows)
                    m_ddgiGridSpacing = spacing;
                    ddgiShaderOrigin = origin;
                }
            }
            m_ddgiPlacedCascades = cascadeCount;
        }
        else
        {
            // The fixed grid: one cascade where Grid Origin / Grid Spacing say, slots in place, nothing scrolls.
            m_ddgiPlacedCascades = 0;
            for (shaderio::DDGICascade& unused : uniformData.ddgiCascades)
                unused = {};
            shaderio::DDGICascade& cascade = uniformData.ddgiCascades[0];
            ddgiShaderOrigin = ToRenderSpace(glm::dvec3(m_ddgiGridOrigin)); // (Grid Origin is in world space)
            cascade.originX = ddgiShaderOrigin.x;
            cascade.originY = ddgiShaderOrigin.y;
            cascade.originZ = ddgiShaderOrigin.z;
            cascade.spacingX = m_ddgiGridSpacing.x;
            cascade.spacingY = m_ddgiGridSpacing.y;
            cascade.spacingZ = m_ddgiGridSpacing.z;
        }

        uniformData.ddgiGridOrigin = glm::vec4(ddgiShaderOrigin, static_cast<float>(m_ddgiProbeCountX));
        uniformData.ddgiGridSpacing = glm::vec4(m_ddgiGridSpacing, static_cast<float>(m_ddgiProbeCountY));
    }

    void Renderer::resetDDGIGridToDefaults()
    {
        m_ddgiGridOrigin = glm::vec3(-20.0f, -0.5f, -12.0f) * WorldUnits::PerMeter();
        m_ddgiGridSpacing = glm::vec3(1.8f, 1.4f, 1.7f) * WorldUnits::PerMeter();
        m_ddgiSpacingMeters = glm::vec3(2.0f, 2.0f, 2.0f);
        m_ddgiFollowCamera = true;
        m_ddgiCascadeCount = 3;
        m_ddgiCascadeScale = 3.0f;
        m_ddgiPlacedCascades = 0;
        m_ddgiHysteresis = 0.97f;
        m_ddgiNormalBias = 0.2f;
        m_ddgiDebugSphereRadius = 0.15f;
        m_renderGraph.ResetHistory(DDGIHistoryKey);
    }

    void Renderer::createRTXDINeighborOffsets()
    {
        // 128 offsets within a unit disk ([-1, 1]) for the ReSTIR GI/DI spatial passes. Static data.
        constexpr uint32_t neighborOffsetCount = 128;
        glm::vec2 floatOffsets[neighborOffsetCount];
        const float phi2 = 1.0f / 1.3247179572447f;
        float u = 0.5f;
        float v = 0.5f;
        uint32_t count = 0;
        while (count < neighborOffsetCount)
        {
            u += phi2;
            v += phi2 * phi2;
            if (u >= 1.0f) u -= 1.0f;
            if (v >= 1.0f) v -= 1.0f;

            float du = (u - 0.5f) * 2.0f;
            float dv = (v - 0.5f) * 2.0f;
            if (du * du + dv * dv <= 1.0f)
            {
                floatOffsets[count++] = glm::vec2(du, dv);
            }
        }

        uint64_t offsetsBufferSize = sizeof(floatOffsets);
        m_restirGINeighborOffsetsBuffer = m_device.createBuffer(nri::BufferDesc{
            .size = offsetsBufferSize,
            .usage = NRI_BUFFER_USAGE_UNIFORM
        });

        void* mapped = m_restirGINeighborOffsetsBuffer.map(0, offsetsBufferSize);
        memcpy(mapped, floatOffsets, offsetsBufferSize);
        m_restirGINeighborOffsetsBuffer.unmap();
    }

    void Renderer::createSSAOKernel()
    {
        // Hemisphere sample directions in tangent space (+Z is "up", away from the surface), the classic SSAO kernel
        // distribution (John Chapman / LearnOpenGL): more samples close to the origin than far from it, so most of the
        // kernel's resolution is spent near the surface where occlusion actually happens. Static data, generated once.
        std::vector<glm::vec4> kernel(m_ssaoKernelSize);
        std::mt19937 rng(1337u); // fixed seed: a stable, reproducible kernel: nothing about "how SSAO looks" should
                                  // depend on when in the program's lifetime this constructor happened to run.
        std::uniform_real_distribution<float> unit(0.0f, 1.0f);
        std::uniform_real_distribution<float> signedUnit(-1.0f, 1.0f);
        for (int i = 0; i < m_ssaoKernelSize; ++i)
        {
            glm::vec3 sample(signedUnit(rng), signedUnit(rng), unit(rng));
            sample = glm::normalize(sample) * unit(rng);
            float scale = static_cast<float>(i) / static_cast<float>(m_ssaoKernelSize);
            scale = glm::mix(0.1f, 1.0f, scale * scale);
            kernel[i] = glm::vec4(sample * scale, 0.0f);
        }

        const uint64_t kernelBufferSize = sizeof(glm::vec4) * kernel.size();
        m_ssaoKernelBuffer = m_device.createBuffer(nri::BufferDesc{
            .size = kernelBufferSize,
            .usage = NRI_BUFFER_USAGE_UNIFORM
        });
        void* mapped = m_ssaoKernelBuffer.map(0, kernelBufferSize);
        memcpy(mapped, kernel.data(), kernelBufferSize);
        m_ssaoKernelBuffer.unmap();
    }

    void Renderer::setReSTIRPTTemporalEnabled(bool enabled)
    {
        m_restirPTTemporalEnabled = enabled;
        if (m_restirPTContext)
            m_restirPTContext->SetResamplingMode(enabled ? rtxdi::ReSTIRPT_ResamplingMode::Temporal : rtxdi::ReSTIRPT_ResamplingMode::None);
    }

    void Renderer::createReSTIRPTContext()
    {
        const uint32_t width = m_renderSize.width;
        const uint32_t height = m_renderSize.height;

        if (width == 0 || height == 0)
            return;

        // The real SDK context (Source/ReSTIRPT.cpp) owns buffer-index rotation and default parameters, recreated whenever
        // the render size changes. Slots 0/1 ping-pong for temporal resampling, slot 2 preserves the unresampled
        // initial-sampling reservoir for final shading's decorrelation fallback (rtxdi::ReSTIRPTContext::UpdateBufferIndices).
        rtxdi::ReSTIRPTStaticParameters staticParams{};
        staticParams.RenderWidth = width;
        staticParams.RenderHeight = height;
        staticParams.CheckerboardSamplingMode = rtxdi::CheckerboardMode::Off;
        m_restirPTContext = std::make_unique<rtxdi::ReSTIRPTContext>(staticParams);
        // Temporal resampling currently produces a visible lighting-rotation artifact under investigation: defaults to
        // None (the known-good state), toggled via setReSTIRPTTemporalEnabled().
        m_restirPTContext->SetResamplingMode(m_restirPTTemporalEnabled ? rtxdi::ReSTIRPT_ResamplingMode::Temporal : rtxdi::ReSTIRPT_ResamplingMode::None);
    }

    void Renderer::createReSTIRPTPipelines(bool forceCompile)
    {
        // 1. Initial Sampling Pipeline (ResamplingMode::None -- generates + RIS-combines numInitialSamples full paths per pixel, no
        // temporal/spatial reuse yet)
        createRayTracingPass(RayTracingPass::ReSTIRPTInitial, forceCompile);

        // 2. Final Shading Pipeline
        {
            nri::PipelineDesc desc{};
            desc.forceCompile = forceCompile;
            desc.colorFormats = {NRI_FORMAT_R16G16B16A16_SFLOAT};
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_TASK,
                .entryPoint = "taskMain",
                .sourcePath = "assets/shaders/RTXDI/PT/ReSTIRPTFinalShading.slang"
            });
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_MESH,
                .entryPoint = "meshMain",
                .sourcePath = "assets/shaders/RTXDI/PT/ReSTIRPTFinalShading.slang"
            });
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_FRAGMENT,
                .entryPoint = "fragMain",
                .sourcePath = "assets/shaders/RTXDI/PT/ReSTIRPTFinalShading.slang"
            });
            m_restirPTFinalShadingPipeline = createRayTracingHelper(desc);
        }

        // 3. Temporal Resampling Pipeline (RandomReplay/hybrid-shift reconnection against last frame's
        // finalized reservoir) -- runs between Initial Sampling and Final Shading whenever the context's
        // resampling mode is Temporal (or TemporalAndSpatial once Spatial exists).
        createRayTracingPass(RayTracingPass::ReSTIRPTTemporal, forceCompile);
    }

    void Renderer::createDDGIPipelines(bool forceCompile)
    {
        // 1. Radiance Pipeline
        createRayTracingPass(RayTracingPass::DDGIRadiance, forceCompile);

        // 2. Blend Irradiance Pipeline (compute: one workgroup per probe)
        {
            nri::PipelineDesc desc{};
            desc.type = NRI_PIPELINE_COMPUTE;
            desc.forceCompile = forceCompile;
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "computeMain", .sourcePath = "assets/shaders/DDGIBlendIrradiance.slang" });
            m_ddgiBlendIrradiancePipeline = createRayTracingHelper(desc);
        }

        // 3. Blend Distance Pipeline (compute: one workgroup per probe)
        {
            nri::PipelineDesc desc{};
            desc.type = NRI_PIPELINE_COMPUTE;
            desc.forceCompile = forceCompile;
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "computeMain", .sourcePath = "assets/shaders/DDGIBlendDistance.slang" });
            m_ddgiBlendDistancePipeline = createRayTracingHelper(desc);
        }

        // 3b. Probe relocation (one texel per probe: its offset in cells)
        {
            nri::PipelineDesc desc{};
            desc.forceCompile = forceCompile;
            desc.colorFormats = {NRI_FORMAT_R16G16B16A16_SFLOAT};
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = "assets/shaders/DDGIRelocation.slang" });
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = "assets/shaders/DDGIRelocation.slang" });
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = "assets/shaders/DDGIRelocation.slang" });
            m_ddgiRelocationPipeline = createRayTracingHelper(desc);
        }

        // 4. Debug Spheres Pipeline (Rendered in Forward 3D pass into the HDR scene + entity ID targets)
        {
            nri::PipelineDesc desc{};
            desc.forceCompile = forceCompile;
            desc.colorFormats = {
                NRI_FORMAT_R16G16B16A16_SFLOAT,
                NRI_FORMAT_R32_SINT
            };
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_MESH,
                .entryPoint = "meshMain",
                .sourcePath = "assets/shaders/DDGIProbeSpheres.slang"
            });
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_FRAGMENT,
                .entryPoint = "fragMain",
                .sourcePath = "assets/shaders/DDGIProbeSpheres.slang"
            });
            m_ddgiDebugSpheresPipeline = createRayTracingHelper(desc);
        }
    }

    void Renderer::createScreenProbePipelines(bool forceCompile)
    {
        // Compute dispatches over their own targets (ScreenProbeCommon.slang), so they can run on the async compute queue.
        auto create = [&](const std::string& source)
        {
            nri::PipelineDesc desc{};
            desc.type = NRI_PIPELINE_COMPUTE;
            desc.forceCompile = forceCompile;
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "computeMain", .sourcePath = source });
            return createRayTracingHelper(desc);
        };
        m_screenProbePlacePipeline = create("assets/shaders/ScreenProbePlace.slang");
        createRayTracingPass(RayTracingPass::ScreenProbeTrace, forceCompile);
        m_screenProbeIrradiancePipeline = create("assets/shaders/ScreenProbeIrradiance.slang");
        m_screenProbeFilterPipeline = create("assets/shaders/ScreenProbeFilter.slang");
        m_screenProbeIntegratePipeline = create("assets/shaders/ScreenProbeIntegrate.slang");
    }

    void Renderer::createRTUpsamplePipelines(bool forceCompile)
    {
        const nri::ImageFormat formats[3] = { NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R16G16_SFLOAT, NRI_FORMAT_R16_SFLOAT };
        for (uint32_t i = 0; i < 3; ++i)
        {
            nri::PipelineDesc desc{};
            desc.forceCompile = forceCompile;
            desc.colorFormats = { formats[i] };
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = "assets/shaders/RTUpsample.slang" });
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = "assets/shaders/RTUpsample.slang" });
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = "assets/shaders/RTUpsample.slang" });
            m_rtUpsamplePipelines[i] = createRayTracingHelper(desc);
        }
    }

    nri::Extent2D Renderer::getScreenProbeCounts() const
    {
        const uint32_t tile = std::clamp(m_screenProbeTileSize, 4u, 64u);
        return { (m_renderSize.width + tile - 1) / tile, (m_renderSize.height + tile - 1) / tile };
    }

    void Renderer::createReSTIRGIPipelines(bool forceCompile)
    {
        // 1. Initial Candidate Generation Pipeline
        createRayTracingPass(RayTracingPass::ReSTIRGIInitial, forceCompile);

        // 2. Temporal Resampling Pipeline
        {
            nri::PipelineDesc desc{};
            desc.forceCompile = forceCompile;
            desc.colorFormats = {NRI_FORMAT_R16G16B16A16_SFLOAT};
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_TASK,
                .entryPoint = "taskMain",
                .sourcePath = "assets/shaders/RTXDI/GI/ReSTIRGITemporal.slang"
            });
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_MESH,
                .entryPoint = "meshMain",
                .sourcePath = "assets/shaders/RTXDI/GI/ReSTIRGITemporal.slang"
            });
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_FRAGMENT,
                .entryPoint = "fragMain",
                .sourcePath = "assets/shaders/RTXDI/GI/ReSTIRGITemporal.slang"
            });
            m_restirGITemporalPipeline = createRayTracingHelper(desc);
        }

        // 3. Spatial Resampling Pipeline
        {
            createRayTracingPass(RayTracingPass::ReSTIRGISpatial, forceCompile);
        }
    }

    void Renderer::createReSTIRDIPipelines(bool forceCompile)
    {
        // -1a. Light PDF Mip 0 Write Pipeline (feeds RTXDI_PresampleLocalLights)
        {
            nri::PipelineDesc desc{};
            desc.type = NRI_PIPELINE_COMPUTE;
            desc.forceCompile = forceCompile;
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_COMPUTE,
                .entryPoint = "compMain",
                .sourcePath = "assets/shaders/RTXDI/Presampling/ReSTIRDIWriteLightPDF.slang"
            });
            m_restirDIWriteLightPDFPipeline = createRayTracingHelper(desc);
        }

        // -1b. Light PDF Mip Chain Reduce Pipeline (sum-reduction, dispatched once per mip level)
        {
            nri::PipelineDesc desc{};
            desc.type = NRI_PIPELINE_COMPUTE;
            desc.forceCompile = forceCompile;
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_COMPUTE,
                .entryPoint = "compMain",
                .sourcePath = "assets/shaders/RTXDI/Presampling/ReSTIRDIReduceLightPDFMip.slang"
            });
            m_restirDIReduceLightPDFMipPipeline = createRayTracingHelper(desc);
        }

        // 0a. RIS Presample Pipeline (plain 1D compute, no G-buffer -- see shaderIO.h comment)
        {
            nri::PipelineDesc desc{};
            desc.type = NRI_PIPELINE_COMPUTE;
            desc.forceCompile = forceCompile;
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_COMPUTE,
                .entryPoint = "compMain",
                .sourcePath = "assets/shaders/RTXDI/Presampling/ReSTIRDIPresample.slang"
            });
            m_restirDIPresamplePipeline = createRayTracingHelper(desc);
        }

        // 0b. ReGIR Presample Pipeline (plain 1D compute)
        {
            nri::PipelineDesc desc{};
            desc.type = NRI_PIPELINE_COMPUTE;
            desc.forceCompile = forceCompile;
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_COMPUTE,
                .entryPoint = "compMain",
                .sourcePath = "assets/shaders/RTXDI/Presampling/ReSTIRDIPresampleReGIR.slang"
            });
            m_restirDIPresampleReGIRPipeline = createRayTracingHelper(desc);
        }

        // 1. Initial Sampling Pipeline
        {
            nri::PipelineDesc desc{};
            desc.forceCompile = forceCompile;
            desc.colorFormats = {NRI_FORMAT_R16G16B16A16_SFLOAT};
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_TASK,
                .entryPoint = "taskMain",
                .sourcePath = "assets/shaders/RTXDI/DI/ReSTIRDIInitial.slang"
            });
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_MESH,
                .entryPoint = "meshMain",
                .sourcePath = "assets/shaders/RTXDI/DI/ReSTIRDIInitial.slang"
            });
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_FRAGMENT,
                .entryPoint = "fragMain",
                .sourcePath = "assets/shaders/RTXDI/DI/ReSTIRDIInitial.slang"
            });
            m_restirDIInitialPipeline = createRayTracingHelper(desc);
        }

        // 2. Temporal Resampling Pipeline
        {
            nri::PipelineDesc desc{};
            desc.forceCompile = forceCompile;
            desc.colorFormats = {NRI_FORMAT_R16G16B16A16_SFLOAT};
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_TASK,
                .entryPoint = "taskMain",
                .sourcePath = "assets/shaders/RTXDI/DI/ReSTIRDITemporal.slang"
            });
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_MESH,
                .entryPoint = "meshMain",
                .sourcePath = "assets/shaders/RTXDI/DI/ReSTIRDITemporal.slang"
            });
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_FRAGMENT,
                .entryPoint = "fragMain",
                .sourcePath = "assets/shaders/RTXDI/DI/ReSTIRDITemporal.slang"
            });
            m_restirDITemporalPipeline = createRayTracingHelper(desc);
        }

        // 3. Spatial Resampling Pipeline
        {
            nri::PipelineDesc desc{};
            desc.forceCompile = forceCompile;
            desc.colorFormats = {NRI_FORMAT_R16G16B16A16_SFLOAT};
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_TASK,
                .entryPoint = "taskMain",
                .sourcePath = "assets/shaders/RTXDI/DI/ReSTIRDISpatial.slang"
            });
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_MESH,
                .entryPoint = "meshMain",
                .sourcePath = "assets/shaders/RTXDI/DI/ReSTIRDISpatial.slang"
            });
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_FRAGMENT,
                .entryPoint = "fragMain",
                .sourcePath = "assets/shaders/RTXDI/DI/ReSTIRDISpatial.slang"
            });
            m_restirDISpatialPipeline = createRayTracingHelper(desc);
        }

        // 4. Final Shading Pipeline
        createRayTracingPass(RayTracingPass::ReSTIRDIFinalShading, forceCompile);
    }

    void Renderer::createCompiler()
    {
        m_shaderCompiler = nri::createSlangCompiler();
        if (m_device)
            m_shaderCompiler.setTargetAPI(m_device.getAPI());
        SetEngineShaderSearchPaths(m_shaderCompiler);
    }

    void Renderer::watchShader(const std::filesystem::path& path, const std::string& pipelineKey, std::function<void()> reloadFn)
    {
        if (m_shadersInPack)
            return; // (a packaged game has no shader sources that could change)
        m_fileWatcher.watch(path, [this, pipelineKey, reloadFn](const auto& modifiedPath)
        {
            std::scoped_lock lock(m_reloadMutex);
            m_pendingReloads[pipelineKey] = reloadFn;
        });
    }

    void Renderer::watchRayTracingShader(const std::filesystem::path& path, const std::string& pipelineKey, std::function<void()> reloadFn)
    {
        watchShader(path, pipelineKey, [this, reloadFn = std::move(reloadFn)]()
        {
            if (m_rayTracingReady)
                reloadFn();
        });
    }

    void Renderer::createUnlitPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;

        desc.colorFormats =
        {
            NRI_FORMAT_R16G16B16A16_SFLOAT,
            NRI_FORMAT_R32_SINT
        };
        // notes i had to split task from mesh because of i think drawid otherwise weird flickering and not showing up correctly
        // might be a slang issue could change in the future fuck nvidia not testing slang
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_TASK,
            .entryPoint = "taskMain",
            .sourcePath = "assets/shaders/Material_PBR_MeshTask.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_MESH,
            .entryPoint = "meshMain",
            .sourcePath = "assets/shaders/Material_PBR_Mesh.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_FRAGMENT,
            .entryPoint = "fragMain",
            .sourcePath = "assets/shaders/Material_Unlit_Mesh.slang"
        });
        m_unlitPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());

        desc.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R32_SINT };
        desc.shaders.back().entryPoint = "fragMainOIT";
        m_unlitOITPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createTransparentLitPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;

        desc.colorFormats =
        {
            NRI_FORMAT_R16G16B16A16_SFLOAT,
            NRI_FORMAT_R32_SINT
        };
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_TASK,
            .entryPoint = "taskMain",
            .sourcePath = "assets/shaders/Material_PBR_MeshTask.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_MESH,
            .entryPoint = "meshMain",
            .sourcePath = "assets/shaders/Material_PBR_Mesh.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_FRAGMENT,
            .entryPoint = "fragMain",
            .sourcePath = "assets/shaders/Material_TransparentLit_MeshRaster.slang"
        });
        m_transparentLitPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
        createRayTracingPass(RayTracingPass::TransparentLit, forceCompile);

        desc.shaders.back().entryPoint = "fragMainNoRT";
        m_transparentLitNoRTPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());

        desc.shaders.back().entryPoint = "fragMainRasterLean";
        m_transparentLitRasterLeanPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());

        // (the order-independent transparency runs without ray tracing only: isOITActive)
        desc.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R32_SINT };
        desc.shaders.back().entryPoint = "fragMainOIT";
        m_transparentLitOITPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createWireframePipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R32_SINT };
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = "assets/shaders/Material_PBR_MeshTask.slang" });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = "assets/shaders/Material_PBR_Mesh.slang" });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = "assets/shaders/Wireframe.slang" });
        m_wireframePipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createPresentPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.colorFormats = {
            NRI_FORMAT_SURFACE
        };
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_VERTEX,
            .entryPoint = "vertMain",
            .sourcePath = "assets/shaders/present.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_FRAGMENT,
            .entryPoint = "fragMain",
            .sourcePath = "assets/shaders/present.slang"
        });
        m_presentPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createComputePipeline()
    {
        /*nri::PipelineDesc computeDesc
        {
            .type = NRI_PIPELINE_COMPUTE,
            .shaders = {
                {
                    .stage = NRI_SHADER_STAGE_COMPUTE,
                    .entryPoint = "compMain",
                    .bytecode = readFile("../../shaders/slang.spv")
                }
            }
        };
    
        m_computePipeline = m_device.createPipeline(computeDesc);*/
    }

    void Renderer::createLightShapesPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.colorFormats =
        {
            NRI_FORMAT_R16G16B16A16_SFLOAT,
            NRI_FORMAT_R32_SINT
        };
        for (auto [stage, entryPoint] : { std::pair{ NRI_SHADER_STAGE_TASK, "taskMain" }, std::pair{ NRI_SHADER_STAGE_MESH, "meshMain" },
                                          std::pair{ NRI_SHADER_STAGE_FRAGMENT, "fragMain" } })
            desc.shaders.push_back({ .stage = stage, .entryPoint = entryPoint, .sourcePath = "assets/shaders/LightShapes.slang" });
        m_lightShapesPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createSkyboxPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;

        desc.colorFormats =
        {
            NRI_FORMAT_R16G16B16A16_SFLOAT,
            NRI_FORMAT_R32_SINT
        };

        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_TASK,
            .entryPoint = "taskMain",
            .sourcePath = "assets/shaders/Skybox.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_MESH,
            .entryPoint = "meshMain",
            .sourcePath = "assets/shaders/Skybox.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_FRAGMENT,
            .entryPoint = "fragMain",
            .sourcePath = "assets/shaders/Skybox.slang"
        });

        m_skyboxPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createOutlinePipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.colorFormats = {
            NRI_FORMAT_SURFACE
        };
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_TASK,
            .entryPoint = "taskMain",
            .sourcePath = "assets/shaders/Outline.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_MESH,
            .entryPoint = "meshMain",
            .sourcePath = "assets/shaders/Outline.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_FRAGMENT,
            .entryPoint = "fragMain",
            .sourcePath = "assets/shaders/Outline.slang"
        });
        m_outlinePipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createSelectionMaskPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.colorFormats = { NRI_FORMAT_R16_SFLOAT };
        // The visibility pass's task stage (LOD cut, meshlet culling); SelectionMask.slang projects without the jitter.
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = "assets/shaders/Material_PBR_MeshTask.slang" });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = "assets/shaders/SelectionMask.slang" });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = "assets/shaders/SelectionMask.slang" });
        m_selectionMaskPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createEditorProxyPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.colorFormats = { NRI_FORMAT_SURFACE, NRI_FORMAT_R32_SINT };
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = "assets/shaders/Material_PBR_MeshTask.slang" });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = "assets/shaders/EditorProxy.slang" });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = "assets/shaders/EditorProxy.slang" });
        m_editorProxyPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createStableEntityDepthPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.colorFormats = { NRI_FORMAT_R32_SINT };
        // The visibility pass's task stage (LOD cut, meshlet culling); EditorStableDepth.slang projects without the jitter.
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = "assets/shaders/Material_PBR_MeshTask.slang" });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = "assets/shaders/EditorStableDepth.slang" });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = "assets/shaders/EditorStableDepth.slang" });
        m_stableEntityDepthPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createCommandPool()
    {
        m_commandAllocator = m_device.createCommandAllocator(NRI_COMMAND_BUFFER_RESET_PER_COMMAND_BUFFER);
    }

    void Renderer::createSceneResources()
    {
        // The final LDR image outlives the frame (the editor's ImGui viewport shows it), so it stays renderer-owned and
        // is imported into the render graph; every other render target is a graph resource.
        m_sceneResource = CreateRef<Texture2D>(m_device.createTexture(nri::TextureDesc{
            .width = m_isEditor ? m_viewportSize.width : m_swapChainExtent.width,
            .height = m_isEditor ? m_viewportSize.height : m_swapChainExtent.height,
            .mipLevels = 1,
            .sampleCount = 1,
            .usage = NRI_TEXTURE_USAGE_COLOR_ATTACHMENT,
            .format = NRI_FORMAT_SURFACE,
            .directFormat = UINT32_MAX
        }));

        if (!m_isEditor)
        {
            m_resourceHeap.registerTexture(*m_sceneResource);
            uniformData.imageHeapIndexOffset = m_resourceHeap.getImageHeapIndexOffset();
            uniformData.finalImageIndex = m_sceneResource->GetDescriptorIndexSlot();
        }
    }

    void Renderer::createVisibilityPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.colorFormats = {NRI_FORMAT_R32G32_UINT};

        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_TASK,
            .entryPoint = "taskMain",
            .sourcePath = "assets/shaders/Material_PBR_MeshTask.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_MESH,
            .entryPoint = "meshMain",
            .sourcePath = "assets/shaders/VisibilityBuffer.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_FRAGMENT,
            .entryPoint = "fragMain",
            .sourcePath = "assets/shaders/VisibilityBuffer.slang"
        });

        m_visibilityPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createComputeSkinningPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.type = NRI_PIPELINE_COMPUTE;
        desc.forceCompile = forceCompile;
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_COMPUTE,
            .entryPoint = "compMain",
            .sourcePath = "assets/shaders/ComputeSkinning.slang"
        });
        m_computeSkinningPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    nri::PipelineDesc Renderer::gbufferPipelineDesc(const std::string& source, bool writeVelocity, bool virtualTextures, bool plain)
    {
        nri::PipelineDesc desc{};
        desc.colorFormats = {
            NRI_FORMAT_RGBA8, // 0: SV_Target0 (Albedo)
            NRI_FORMAT_R16G16B16A16_SFLOAT, // 1: SV_Target1 (Normal)
            NRI_FORMAT_RGBA8, // 2: SV_Target2 (Material)
            NRI_FORMAT_R16G16B16A16_SFLOAT, // 3: SV_Target3 (Emission)
            NRI_FORMAT_R32_SINT, // 4: SV_Target4 (Entity ID)
            NRI_FORMAT_R32G32B32A32_UINT, // 5: SV_Target5 (Lobes)
            NRI_FORMAT_RGBA8, // 6: SV_Target6 (Specular)
            NRI_FORMAT_R16G16_SFLOAT // 7: SV_Target7 (Velocity)
        };
        const std::string entry = std::string(plain ? "fragMainPlain" : "fragMainRest") + (writeVelocity ? "" : "NoVelocity") + (virtualTextures ? "" : "NoVT");
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = source });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = source });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = entry, .sourcePath = source });
        // Native raster frames do not need motion vectors. A matching seven-target variant avoids both
        // the RG16F attachment bandwidth and the per-pixel reprojection work in that case.
        if (!writeVelocity)
            desc.colorFormats.pop_back();
        return desc;
    }

    nri::PipelineDesc Renderer::mipFeedbackPipelineDesc(const std::string& source)
    {
        nri::PipelineDesc desc{};
        desc.type = NRI_PIPELINE_COMPUTE;
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "mipFeedbackMain", .sourcePath = source });
        return desc;
    }

    void Renderer::createGBufferPipeline(bool forceCompile)
    {
        const std::string source = "assets/shaders/GBufferMaterial.slang";
        for (const bool writeVelocity : { true, false })
        {
            for (const bool virtualTextures : { true, false })
            {
                const size_t index = GBufferResolvePipelines::Index(writeVelocity, virtualTextures);
                for (const bool plain : { true, false })
                {
                    nri::PipelineDesc desc = gbufferPipelineDesc(source, writeVelocity, virtualTextures, plain);
                    desc.forceCompile = forceCompile;
                    (plain ? m_gbufferPipelines.Plain : m_gbufferPipelines.Rest)[index] = m_device.createPipeline(desc, m_shaderCompiler.handle());
                }
            }
        }
        nri::PipelineDesc desc = mipFeedbackPipelineDesc(source);
        desc.forceCompile = forceCompile;
        m_gbufferPipelines.MipFeedback = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createDeferredLightingPipeline(bool forceCompile)
    {
        createRayTracingPass(RayTracingPass::DeferredLighting, forceCompile);
        nri::PipelineDesc noRt = rasterPassDesc(RayTracingPass::DeferredLighting, forceCompile);
        noRt.shaders.back().entryPoint = "fragMainNoRT";
        m_deferredLightingNoRTPipeline = m_device.createPipeline(noRt, m_shaderCompiler.handle());
        nri::PipelineDesc rasterLean = rasterPassDesc(RayTracingPass::DeferredLighting, forceCompile);
        rasterLean.shaders.back().entryPoint = "fragMainRasterLean";
        m_deferredLightingRasterLeanPipeline = m_device.createPipeline(rasterLean, m_shaderCompiler.handle());
        rasterLean.shaders.back().entryPoint = "fragMainRasterPlain";
        m_deferredLightingRasterPlainPipeline = m_device.createPipeline(rasterLean, m_shaderCompiler.handle());
        rasterLean.shaders.back().entryPoint = "fragMainRasterPlainNoArea";
        m_deferredLightingRasterPlainNoAreaPipeline = m_device.createPipeline(rasterLean, m_shaderCompiler.handle());
        rasterLean.shaders.back().entryPoint = "fragMainRasterExtended";
        m_deferredLightingRasterExtendedPipeline = m_device.createPipeline(rasterLean, m_shaderCompiler.handle());
        rasterLean.shaders.back().entryPoint = "fragMainShadowedPlain";
        m_deferredLightingShadowedPlainPipeline = m_device.createPipeline(rasterLean, m_shaderCompiler.handle());
        rasterLean.shaders.back().entryPoint = "fragMainShadowedPlainNoArea";
        m_deferredLightingShadowedPlainNoAreaPipeline = m_device.createPipeline(rasterLean, m_shaderCompiler.handle());
        rasterLean.shaders.back().entryPoint = "fragMainShadowedIndoor";
        m_deferredLightingShadowedIndoorPipeline = m_device.createPipeline(rasterLean, m_shaderCompiler.handle());
        rasterLean.shaders.back().entryPoint = "fragMainShadowedIndoorNoArea";
        m_deferredLightingShadowedIndoorNoAreaPipeline = m_device.createPipeline(rasterLean, m_shaderCompiler.handle());
        rasterLean.shaders.back().entryPoint = "fragMainShadowedExtended";
        m_deferredLightingShadowedExtendedPipeline = m_device.createPipeline(rasterLean, m_shaderCompiler.handle());
        if (m_variableRateLighting)
            createVariableRateLightingPipelines(forceCompile);
    }

    void Renderer::createVariableRateLightingPipelines(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.type = NRI_PIPELINE_COMPUTE;
        desc.forceCompile = forceCompile;
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "clearMain", .sourcePath = "assets/shaders/LightingRate.slang" });
        m_lightingRateClearPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
        desc.shaders.back().entryPoint = "sortMain";
        m_lightingRateSortPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
        static constexpr const char* kEntries[] = { "computeRasterPlain", "computeRasterPlainNoArea", "computeShadowedPlain",
                                                    "computeShadowedPlainNoArea", "computeShadowedIndoor", "computeShadowedIndoorNoArea" };
        desc.shaders.back().sourcePath = "assets/shaders/DeferredLightingRaster.slang";
        for (size_t i = 0; i < m_variableRateLightingPipelines.size(); ++i)
        {
            desc.shaders.back().entryPoint = kEntries[i];
            m_variableRateLightingPipelines[i] = m_device.createPipeline(desc, m_shaderCompiler.handle());
        }
    }

    void Renderer::setVariableRateLighting(bool enabled)
    {
        m_variableRateLighting = enabled;
        if (enabled && !m_lightingRateSortPipeline)
            createVariableRateLightingPipelines();
    }

    void Renderer::createSSAOPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.colorFormats = {NRI_FORMAT_R16_SFLOAT};

        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_TASK,
            .entryPoint = "taskMain",
            .sourcePath = "assets/shaders/SSAO.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_MESH,
            .entryPoint = "meshMain",
            .sourcePath = "assets/shaders/SSAO.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_FRAGMENT,
            .entryPoint = "fragMain",
            .sourcePath = "assets/shaders/SSAO.slang"
        });

        m_ssaoPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());

        // GTAO (RS3): the same target and the same blur after it.
        for (nri::ShaderStageDesc& stage : desc.shaders)
            stage.sourcePath = "assets/shaders/GTAO.slang";
        m_gtaoPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createSSAOBlurPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.colorFormats = {NRI_FORMAT_R16_SFLOAT};

        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_TASK,
            .entryPoint = "taskMain",
            .sourcePath = "assets/shaders/SSAOBlur.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_MESH,
            .entryPoint = "meshMain",
            .sourcePath = "assets/shaders/SSAOBlur.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_FRAGMENT,
            .entryPoint = "fragMain",
            .sourcePath = "assets/shaders/SSAOBlur.slang"
        });

        m_ssaoBlurPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createRTAOPipeline(bool forceCompile)
    {
        createRayTracingPass(RayTracingPass::RTAO, forceCompile);
    }

    void Renderer::createTextureInspectPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.type = NRI_PIPELINE_COMPUTE;
        desc.forceCompile = forceCompile;
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_COMPUTE,
            .entryPoint = "compMain",
            .sourcePath = "assets/shaders/TextureInspect.slang"
        });
        m_textureInspectPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createInstanceCullingPipelines(bool forceCompile)
    {
        constexpr std::array<const char*, 5> EntryPoints = { "cullMain", "countMain", "offsetMain", "writeMain", "lateMain" };
        for (size_t index = 0; index < EntryPoints.size(); ++index)
        {
            nri::PipelineDesc desc{};
            desc.type = NRI_PIPELINE_COMPUTE;
            desc.forceCompile = forceCompile;
            desc.shaders.push_back({
                .stage = NRI_SHADER_STAGE_COMPUTE,
                .entryPoint = EntryPoints[index],
                .sourcePath = "assets/shaders/InstanceCulling.slang"
            });
            m_instanceCullingPipelines[index] = m_device.createPipeline(desc, m_shaderCompiler.handle());
        }
    }

    void Renderer::createRRGuidesPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.type = NRI_PIPELINE_COMPUTE;
        desc.forceCompile = forceCompile;
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_COMPUTE,
            .entryPoint = "guidesMain",
            .sourcePath = "assets/shaders/RRGuides.slang"
        });
        m_rrGuidesPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createTAAPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.type = NRI_PIPELINE_COMPUTE;
        desc.forceCompile = forceCompile;
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "computeMain", .sourcePath = "assets/shaders/TAA.slang" });
        m_taaPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createHiZBuildPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.type = NRI_PIPELINE_COMPUTE;
        desc.forceCompile = forceCompile;
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_COMPUTE,
            .entryPoint = "buildMain",
            .sourcePath = "assets/shaders/HiZBuild.slang"
        });
        m_hiZBuildPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createPostProcessPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.colorFormats = {NRI_FORMAT_SURFACE};

        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_TASK,
            .entryPoint = "taskMain",
            .sourcePath = "assets/shaders/PostProcess.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_MESH,
            .entryPoint = "meshMain",
            .sourcePath = "assets/shaders/PostProcess.slang"
        });
        desc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_FRAGMENT,
            .entryPoint = "fragMain",
            .sourcePath = "assets/shaders/PostProcess.slang"
        });

        m_postProcessPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());

        // The supersampled extra views' resolve (ExtraViewSupersample): the same full-screen triangle, its own fragment.
        desc.shaders.back().entryPoint = "previewResolveMain";
        m_previewResolvePipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createAutoExposurePipelines(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.type = NRI_PIPELINE_COMPUTE;
        desc.forceCompile = forceCompile;
        desc.shaders.push_back({ NRI_SHADER_STAGE_COMPUTE, "buildMain", "assets/shaders/AutoExposure.slang" });
        m_autoExposureBuildPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
        desc.shaders.front().entryPoint = "meterMain";
        m_autoExposureMeterPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
        desc.shaders.front().entryPoint = "adaptMain";
        m_autoExposureAdaptPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createColorPyramidPipelines(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.type = NRI_PIPELINE_COMPUTE;
        desc.forceCompile = forceCompile;
        desc.shaders.push_back({ NRI_SHADER_STAGE_COMPUTE, "copyMain", "assets/shaders/ColorPyramid.slang" });
        m_colorPyramidCopyPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
        desc.shaders.front().entryPoint = "downsampleMain";
        m_colorPyramidDownsamplePipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createParticlePipeline(bool forceCompile)
    {
        // Mesh + fragment, over the HDR scene only (no depth attachment: the fragments test the scene depth themselves).
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT };
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = "assets/shaders/ParticlesRaster.slang" });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = "assets/shaders/ParticlesRaster.slang" });
        m_particlePipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
        createRayTracingPass(RayTracingPass::Particles, forceCompile);
        desc.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R16G16B16A16_SFLOAT };
        desc.shaders.back().entryPoint = "fragMainOIT";
        m_particleOITPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());

        desc.colorFormats = { NRI_FORMAT_R16G16_SFLOAT };
        desc.shaders.back().entryPoint = "fragMainMotion";
        m_particleMotionPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::createOITCompositePipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT };
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_VERTEX, .entryPoint = "vertMain", .sourcePath = "assets/shaders/OITComposite.slang" });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = "assets/shaders/OITComposite.slang" });
        m_oitCompositePipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::SubmitParticles(const ParticleBatchSettings& settings, std::span<const shaderio::GpuParticle> particles)
    {
        if (particles.empty())
            return;
        ParticleBatch batch;
        batch.Settings = settings;
        batch.First = static_cast<uint32_t>(m_particles.size());
        batch.Count = static_cast<uint32_t>(particles.size());

        const glm::vec3 camera(uniformData.cameraWorldPos);
        glm::vec3 center(0.0f);
        const size_t start = m_particles.size();
        m_particles.insert(m_particles.end(), particles.begin(), particles.end());
        for (size_t index = start; index < m_particles.size(); ++index)
            center += m_particles[index].position;
        batch.Distance = glm::length(center / static_cast<float>(particles.size()) - camera);

        // Covering particles: the farthest first, so the near ones blend over them.
        if (!settings.Additive)
        {
            std::sort(m_particles.begin() + static_cast<std::ptrdiff_t>(start), m_particles.end(),
                      [&camera](const shaderio::GpuParticle& a, const shaderio::GpuParticle& b)
                      {
                          const glm::vec3 da = a.position - camera;
                          const glm::vec3 db = b.position - camera;
                          return glm::dot(da, da) > glm::dot(db, db);
                      });
        }
        m_particleBatches.push_back(batch);
    }

    void Renderer::updateParticleBuffer(uint32_t currentImage)
    {
        if (m_particles.empty())
            return;
        const uint64_t required = sizeof(shaderio::GpuParticle) * m_particles.size();
        if (required > m_particleBufferCapacity || m_particleBuffers.size() != MAX_FRAMES_IN_FLIGHT)
        {
            // Grown for every frame slot at once; the old buffers leave once the frames in flight are done with them.
            for (auto& old : m_particleBuffers)
            {
                if (old)
                {
                    std::scoped_lock lock(m_deferredReleasesMutex);
                    m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(old) });
                }
            }
            m_particleBuffers.clear();
            m_particleBuffersMapped.clear();
            m_particleBufferCapacity = std::max<uint64_t>(required * 2, sizeof(shaderio::GpuParticle) * 4096);
            for (uint32_t slot = 0; slot < MAX_FRAMES_IN_FLIGHT; ++slot)
            {
                nri::Buffer buffer = m_device.createBuffer(nri::BufferDesc{
                    .size = m_particleBufferCapacity,
                    .usage = NRI_BUFFER_USAGE_UNIFORM
                });
                m_particleBuffersMapped.push_back(buffer.map(0, m_particleBufferCapacity));
                m_particleBuffers.push_back(std::move(buffer));
            }
        }
        memcpy(m_particleBuffersMapped[currentImage], m_particles.data(), required);
    }

    void Renderer::createTextureImage()
    {
        // A packaged game ships assets/shaders, fonts and textures only (GamePackager), not the editor's sample model folder: the
        // load could only fail there and log an error.
        if (!m_isEditor)
        {
            const char* basePath = SDL_GetBasePath();
            if (IsPackagedGameFolder(basePath ? basePath : ""))
                return;
        }
        m_textureResource = TextureImporter::LoadTexture2D(TEXTURE_PATH_FOX, {}, this);
    }

    Ref<Texture2D> Renderer::UploadTexture(const TextureData& cpuData)
    {
        // A complete mip chain of one 2D layer (every cooked texture) is plain copies and goes to the transfer queue.
        // Mips generated here need blits, and arrays/cubes a different staging layout: those keep the graphics path.
        const bool copyOnly = cpuData.ArrayLayers == 1 && !cpuData.IsCubeMap &&
                              (cpuData.MipLevels <= 1 || cpuData.MipOffsets.size() == cpuData.MipLevels);
        if (copyOnly)
        {
            const TextureUpload upload = *BeginTextureUpload(cpuData, 0, std::max(cpuData.MipLevels, 1u), cpuData.Data.Size, true);
            memcpy(upload.Staging.data, cpuData.Data.Data, cpuData.Data.Size);
            EndTextureUpload(upload, true);
            PublishTexture(*upload.Texture);
            return upload.Texture;
        }

        Ref<Texture2D> textureResource = CreateRef<Texture2D>(m_device.createTexture(nri::TextureDesc
            {
                .width = static_cast<uint32_t>(cpuData.Width),
                .height = static_cast<uint32_t>(cpuData.Height),
                .arrayLayers = cpuData.ArrayLayers,
                .isCubeMap = cpuData.IsCubeMap,
                .mipLevels = cpuData.MipLevels,
                .sampleCount = 1,
                .usage = cpuData.Usage,
                .format = cpuData.Format,
                .directFormat = cpuData.DirectFormat
            }));

        nri::Buffer stagingBuffer = m_device.createBuffer(nri::BufferDesc{
            .size = cpuData.Data.Size,
            .usage = NRI_BUFFER_USAGE_STAGING
        });
        void* data = stagingBuffer.map(0, cpuData.Data.Size);
        memcpy(data, cpuData.Data.Data, cpuData.Data.Size);
        stagingBuffer.unmap();

        nri::CommandBuffer commandBuffer = beginSingleTimeCommands();
        textureResource->uploadFromBuffer(commandBuffer, stagingBuffer, cpuData.Width, cpuData.Height, cpuData.MipLevels, cpuData.MipOffsets);
        endSingleTimeCommands(std::move(commandBuffer));

        PublishTexture(*textureResource);
        return textureResource;
    }

    std::optional<TextureUpload> Renderer::BeginTextureUpload(const TextureData& texture, uint32_t firstMip, uint32_t uploadMipCount, uint64_t dataSize, bool wait)
    {
        NOX_PROFILE_SCOPE("Begin Texture Upload");
        const uint32_t mipLevels = std::max(texture.MipLevels, 1u);
        const std::vector<size_t> mipOffsets = texture.MipOffsets.empty() ? std::vector<size_t>{ 0 } : texture.MipOffsets;

        TextureUpload upload;
        upload.FirstMip = firstMip;
        if (uploadMipCount > 0)
        {
            // All mips: the whole block, in whatever order it holds them. A run of mips (streaming): one range, as cooked
            // textures store mips largest first.
            const uint32_t endMip = firstMip + uploadMipCount;
            const bool allMips = firstMip == 0 && endMip >= mipLevels;
            const uint64_t begin = allMips ? 0 : mipOffsets[firstMip];
            const uint64_t size = (allMips || endMip >= mipLevels ? dataSize : mipOffsets[endMip]) - begin;
            std::optional<StagingSpan> staging = wait ? m_uploads.ReserveStaging(size) : m_uploads.TryReserveStaging(size);
            if (!staging)
                return std::nullopt;
            upload.Staging = *staging;
            for (uint32_t mip = firstMip; mip < endMip; ++mip)
                upload.MipOffsets.push_back(mipOffsets[mip] - begin);
        }

        upload.Texture = CreateRef<Texture2D>(m_device.createTexture(nri::TextureDesc
            {
                .width = std::max(texture.Width >> firstMip, 1u),
                .height = std::max(texture.Height >> firstMip, 1u),
                .arrayLayers = 1,
                .mipLevels = mipLevels - firstMip,
                .sampleCount = 1,
                .usage = texture.Usage,
                .format = texture.Format,
                .directFormat = texture.DirectFormat,
                .sharedAcrossQueues = true
            }));
        upload.Texture->SetFullSize(texture.Width, texture.Height);
        return upload;
    }

    uint64_t Renderer::EndTextureUpload(const TextureUpload& upload, bool nextFrameReads, Nox::Texture2D* keptFrom, uint32_t keptFromMip, uint32_t keptMipCount)
    {
        if (upload.MipOffsets.empty())
            m_uploads.InitializeTexture(*upload.Texture);
        else
            m_uploads.CopyToTexture(upload.Staging, *upload.Texture, upload.MipOffsets);
        if (keptFrom)
            m_uploads.CopyTextureMips(*keptFrom, keptFromMip, *upload.Texture, static_cast<uint32_t>(upload.MipOffsets.size()), keptMipCount);
        return upload.MipOffsets.empty() ? m_uploads.CommitCopies(nextFrameReads) : m_uploads.Commit(upload.Staging, nextFrameReads);
    }

    void Renderer::PublishTexture(Texture2D& texture)
    {
        m_resourceHeap.registerTexture(texture);
        uniformData.imageHeapIndexOffset = m_resourceHeap.getImageHeapIndexOffset();
    }

    void Renderer::MarkTexturesLoaded()
    {
        if (s_Instance)
            s_Instance->m_gpuMaterialsDirty = true;
    }

    void Renderer::MarkMeshMaterialsChanged()
    {
        if (s_Instance)
            s_Instance->m_gpuMaterialsDirty = true;
    }

    Ref<Texture2D> Renderer::createSolidColorTexture(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
    {
        std::array<uint8_t, 4> pixel = {r, g, b, a};

        TextureData cpuData{};
        cpuData.Width = 1;
        cpuData.Height = 1;
        cpuData.MipLevels = 1;
        cpuData.Format = NRI_FORMAT_SRGBA8;
        cpuData.DirectFormat = UINT32_MAX;
        cpuData.Data.Data = pixel.data();
        cpuData.Data.Size = pixel.size();
        cpuData.MipOffsets = {0};

        return UploadTexture(cpuData);
    }

    void Renderer::SetEnvironmentMap(const std::filesystem::path& path, float rotation)
    {
        if (!m_proceduralSkyActive && !path.empty() && path == m_environmentPath)
        {
            if (rotation == m_environmentRotation)
            {
                m_environmentRotationPending = false;
                return;
            }
            // Turned: rebuilt from the file once the angle has held for a quarter second.
            const auto now = std::chrono::steady_clock::now();
            if (!m_environmentRotationPending || rotation != m_pendingEnvironmentRotation)
            {
                m_environmentRotationPending = true;
                m_pendingEnvironmentRotation = rotation;
                m_environmentRotationChanged = now;
                return;
            }
            if (now - m_environmentRotationChanged < std::chrono::milliseconds(250))
                return;
        }
        else if (!m_proceduralSkyActive && path.empty() && m_environmentPath.empty() && !m_environmentCubemap)
            return;
        if (!path.empty() && !std::filesystem::exists(path))
        {
            NOX_CORE_WARN("Renderer::SetEnvironmentMap - environment file not found: {}", path.string());
            return;
        }

        // The environment textures are imported into the bindless heap and may still be
        // referenced by the current frame. Wait before replacing their descriptors.
        m_device.waitIdle();
        releaseEnvironmentTextures(false);
        m_proceduralSkyActive = false;
        m_skyLutsDirty = false;
        m_skyDirty = false;
        m_environmentRotationPending = false;

        if (!path.empty())
        {
            InitializeEnvironmentLighting(path, rotation);
            m_environmentPath = path;
            m_environmentRotation = rotation;
        }
        else
        {
            m_environmentPath.clear();
            m_environmentRotation = 0.0f;
        }
        m_renderGraph.ResetHistory(NRDHistoryKey);
    }

    void Renderer::SetProceduralSky(const SkyAtmosphereSettings& settings)
    {
        if (!m_proceduralSkyActive)
        {
            // Switching from a texture (or none) to the sky: its textures and pipelines, once. Everything after this is
            // done inside frames (addProceduralSkyPass), without waiting for the GPU.
            m_device.waitIdle();
            releaseEnvironmentTextures(true); // the BRDF LUT does not depend on the environment
            m_environmentPath.clear();
            createProceduralSkyResources();
            m_proceduralSkyActive = true;
            m_proceduralSky = settings;
            m_skyLutsDirty = true;
            m_skyDirty = true;
            m_renderGraph.ResetHistory(NRDHistoryKey);
            return;
        }
        if (settings == m_proceduralSky)
            return;

        // The LUTs hold the atmosphere only: a moving sun (the common change) skips them.
        if (settings.RayleighScale != m_proceduralSky.RayleighScale || settings.MieScale != m_proceduralSky.MieScale ||
            settings.OzoneScale != m_proceduralSky.OzoneScale || settings.GroundAlbedo != m_proceduralSky.GroundAlbedo)
            m_skyLutsDirty = true;
        // The discs and the stars only change what the skybox draws, the aerial perspective scale only its lookup.
        SkyAtmosphereSettings sameSky = settings;
        sameSky.SunAngularRadius = m_proceduralSky.SunAngularRadius;
        sameSky.AerialPerspectiveScale = m_proceduralSky.AerialPerspectiveScale;
        sameSky.MoonDiscIlluminance = m_proceduralSky.MoonDiscIlluminance;
        sameSky.MoonAngularRadius = m_proceduralSky.MoonAngularRadius;
        sameSky.StarIntensity = m_proceduralSky.StarIntensity;
        // Where the moon is only matters while it lights the sky.
        if (settings.MoonIlluminance == glm::vec3(0.0f) && m_proceduralSky.MoonIlluminance == glm::vec3(0.0f))
            sameSky.MoonDirection = m_proceduralSky.MoonDirection;
        if (sameSky != m_proceduralSky)
            m_skyDirty = true;
        m_proceduralSky = settings;
    }

    glm::vec3 Renderer::ComputeSkyTransmittance(const SkyAtmosphereSettings& sky, const glm::vec3& direction, float angularRadius)
    {
        // SkyAtmosphere.slang's Earth (sampleMedium), per km: the optical depth from the viewer to the top of the atmosphere.
        constexpr float bottomRadius = 6360.0f;
        constexpr float topRadius = 6460.0f;
        const glm::vec3 rayleighScattering = glm::vec3(5.802f, 13.558f, 33.1f) * 1e-3f * glm::max(sky.RayleighScale, 0.0f);
        const float mieExtinction = 4.40e-3f * glm::max(sky.MieScale, 0.0f);
        const glm::vec3 ozoneAbsorption = glm::vec3(0.650f, 1.881f, 0.085f) * 1e-3f * glm::max(sky.OzoneScale, 0.0f);

        const float viewerRadius = bottomRadius + glm::clamp(sky.AltitudeKm, 0.01f, 99.0f);
        // The disc's height over the horizon (which dips below level when seen from up high): how much of it is still up.
        const float horizon = -std::acos(glm::clamp(bottomRadius / viewerRadius, -1.0f, 1.0f));
        const float elevation = std::asin(glm::clamp(direction.y, -1.0f, 1.0f));
        const float radius = glm::max(angularRadius, 0.002f);
        const float visible = glm::smoothstep(-radius, radius, elevation - horizon);
        if (visible <= 0.0f)
            return glm::vec3(0.0f);

        // Through the air just above the horizon at most (a ray grazing the ground would end on it).
        const float rayElevation = glm::max(elevation, horizon + 0.001f);
        const glm::vec3 origin(0.0f, viewerRadius, 0.0f);
        const glm::vec3 horizontal = glm::length(glm::vec2(direction.x, direction.z)) > 1e-6f
                                         ? glm::normalize(glm::vec3(direction.x, 0.0f, direction.z)) : glm::vec3(1.0f, 0.0f, 0.0f);
        const glm::vec3 ray = horizontal * std::cos(rayElevation) + glm::vec3(0.0f, std::sin(rayElevation), 0.0f);
        // Distance to the top of the atmosphere.
        const float b = glm::dot(origin, ray);
        const float c = glm::dot(origin, origin) - topRadius * topRadius;
        const float length = -b + std::sqrt(glm::max(b * b - c, 0.0f));

        constexpr int steps = 64;
        glm::vec3 opticalDepth(0.0f);
        for (int step = 0; step < steps; ++step)
        {
            // Denser near the viewer, where the air is (as SkyAtmosphere.slang's march).
            const float t0 = length * glm::pow(static_cast<float>(step) / steps, 2.0f);
            const float t1 = length * glm::pow(static_cast<float>(step + 1) / steps, 2.0f);
            const float height = glm::length(origin + ray * (0.5f * (t0 + t1))) - bottomRadius;
            const float rayleigh = std::exp(-height / 8.0f);
            const float mie = std::exp(-height / 1.2f);
            const float ozone = glm::max(0.0f, 1.0f - std::abs(height - 25.0f) / 15.0f);
            opticalDepth += (rayleighScattering * rayleigh + glm::vec3(mieExtinction * mie) + ozoneAbsorption * ozone) * (t1 - t0);
        }
        return glm::exp(-opticalDepth) * visible;
    }

    void Renderer::releaseEnvironmentTextures(bool keepBrdfLut)
    {
        auto releaseEnvironmentTexture = [this](Ref<Texture2D>& texture)
        {
            if (texture)
                m_resourceHeap.unregisterTexture(texture->GetDescriptorIndexSlot());
            texture = nullptr;
        };
        // The sky's per-mip storage slots view the textures released below.
        for (uint32_t slot : m_skyStorageSlots)
            m_resourceHeap.unregisterTexture(slot);
        m_skyStorageSlots.clear();
        releaseEnvironmentTexture(m_skyTransmittanceLut);
        releaseEnvironmentTexture(m_skyMultiScatteringLut);
        releaseEnvironmentTexture(m_skyAerialPerspective);
        if (m_skyHorizonBand)
            m_resourceHeap.unregisterTexture(m_skyHorizonBandStorageSlot);
        m_skyHorizonBandStorageSlot = ~0u;
        releaseEnvironmentTexture(m_skyHorizonBand);
        for (size_t frame = 0; frame < m_skyCloudShadow.size(); ++frame)
        {
            if (m_skyCloudShadow[frame])
                m_resourceHeap.unregisterTexture(m_skyCloudShadowStorageSlots[frame]);
            releaseEnvironmentTexture(m_skyCloudShadow[frame]);
        }
        releaseEnvironmentTexture(m_skyCloudShape);
        releaseEnvironmentTexture(m_skyCloudDetail);
        releaseEnvironmentTexture(m_skyCloudWeather);

        releaseEnvironmentTexture(m_environmentCubemap);
        m_renderGraph.ResetHistory("PT Environment Importance");
        releaseEnvironmentTexture(m_irradianceCubemap);
        releaseEnvironmentTexture(m_prefilteredEnvMap);
        if (!keepBrdfLut)
            releaseEnvironmentTexture(m_brdfLUT);
    }

    void Renderer::InitializeEnvironmentLighting(const std::filesystem::path& environmentPath, float rotation)
    {
        // 1. Load either an equirectangular HDR panorama or a DDS cubemap.
        Ref<Texture2D> enviromentHDR = TextureImporter::LoadTexture2D(environmentPath, {}, this);
        const bool environmentIsCube = enviromentHDR && enviromentHDR->getArrayLayers() == 6;

        // A DDS cubemap (e.g. RTXPT's environment assets) ships as a single block-compressed mip
        // (mipmapcount=1 -- compressed formats generally can't have mips blitted into them
        // afterward, BC6H/BC7 don't support VK_FORMAT_FEATURE_BLIT_SRC/DST_BIT). Without a mip
        // chain, IrradianceConvolution.slang and PrefilterEnv.slang's "read the environment through
        // an already-blurred mip so a coarse sample grid doesn't need to be enormous" trick reads
        // the full-resolution, unfiltered image at every sample instead -- a handful of discrete
        // samples over a sharp 4K HDRI aliases badly, which was the faceted/"disco ball" look on
        // diffuse and specular IBL, only ever with a DDS environment (an equirectangular .hdr
        // always gets a generated mip chain via the conversion pass below). So a DDS cubemap goes
        // through the same kind of conversion an equirectangular HDR does here (CubemapResample.slang
        // instead of EquirectToCubemap.slang: it samples a cubemap by direction, decoding the
        // compressed source in hardware, instead of reading an equirectangular panorama by UV) --
        // ending up an uncompressed, mip-chained copy either way.
        struct EquirectPushConstants
        {
            uint32_t hdrTextureIndex;
            uint32_t cubemapStorageIndex;
            uint32_t cubemapSize;
            float rotation = 0.0f;
        } pushData;

        {
        // 2. Create the permanent Cubemap Texture (512x512 per face, 6 array layers), registered for compute writes
        constexpr uint32_t cubemapSize = 512;
        m_environmentCubemap = createEnvironmentCube(cubemapSize, NRI_FORMAT_R16G16B16A16_SFLOAT);

        // 3. Create local resample compute pipeline (cube-to-cube for a DDS source, equirect-to-cube for a panorama)
        nri::PipelineDesc computeDesc{};
        computeDesc.type = NRI_PIPELINE_COMPUTE;
        computeDesc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_COMPUTE,
            .entryPoint = "compMain",
            .sourcePath = environmentIsCube ? "assets/shaders/CubemapResample.slang" : "assets/shaders/EquirectToCubemap.slang"
        });
        nri::Pipeline equirectPipeline = m_device.createPipeline(computeDesc, m_shaderCompiler.handle());

        // 4. Structure for Push Constants to pass descriptor slots to Slang
        pushData.hdrTextureIndex = enviromentHDR->GetDescriptorIndexSlot();
        pushData.cubemapStorageIndex = m_environmentCubemap->GetDescriptorIndexSlot();
        pushData.cubemapSize = cubemapSize;
        pushData.rotation = rotation;

        // 5. Record and dispatch the compute work

        nri::CommandBuffer cmd = beginSingleTimeCommands();

        // Bind global descriptor heaps
        cmd.bindDescriptorHeaps(&m_resourceHeap, &m_samplerHeap);

        {
            const nri::TextureBarrierDesc toUav{
                .texture = m_environmentCubemap->GetHandle(),
                .before = { .access = NRI_ACCESS_NONE, .stages = NRI_STAGE_NONE },
                .after = { .access = NRI_ACCESS_SHADER_WRITE, .stages = NRI_STAGE_COMPUTE }
            };
            cmd.resourceBarriers(std::span(&toUav, 1), {});
        }

        // Bind compute pipeline & push constant parameters
        cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, equirectPipeline);
        cmd.pushData(&pushData, sizeof(EquirectPushConstants));

        // Calculate thread group counts (16x16 threads per group in compute shader)
        uint32_t groupCountX = (cubemapSize + 15) / 16;
        uint32_t groupCountY = (cubemapSize + 15) / 16;

        // Dispatch work: X and Y cover the resolution, Z=6 covers all 6 cubemap faces
        cmd.dispatch(groupCountX, groupCountY, 6);

        // Submit command buffer and wait for execution to complete
        endSingleTimeCommands(std::move(cmd));
        }

        // equiRectPipeline and enviromentHDR cleanly go out of scope and release temporary resources

        generateEnvironmentLighting();
        m_environmentPath = environmentPath;
    }

    // A cubemap with a full mip chain, its slot registered for compute writes (re-register it as ShaderResource for reading).
    Ref<Texture2D> Renderer::createEnvironmentCube(uint32_t size, nri::ImageFormat format)
    {
        Ref<Texture2D> cube = CreateRef<Texture2D>(m_device.createTexture(nri::TextureDesc{
            .width = size,
            .height = size,
            .arrayLayers = 6,
            .isCubeMap = true,
            .mipLevels = static_cast<uint32_t>(floor(log2(size))) + 1,
            .sampleCount = 1,
            .usage = NRI_TEXTURE_USAGE_STORAGE, // Allows compute shader writing
            .format = format
        }));

        // Register slot X as eStorageImage (writes Storage Descriptor to memory)
        m_resourceHeap.registerTexture(*cube, NRI_TEXTURE_USAGE_STORAGE);
        return cube;
    }

    void Renderer::createIBLPipelines()
    {
        auto createFilter = [this](const char* sourcePath)
        {
            nri::PipelineDesc desc{};
            desc.type = NRI_PIPELINE_COMPUTE;
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "compMain", .sourcePath = sourcePath });
            return m_device.createPipeline(desc, m_shaderCompiler.handle());
        };
        if (!m_irradiancePipeline)
            m_irradiancePipeline = createFilter("assets/shaders/IrradianceConvolution.slang");
        if (!m_prefilterPipeline)
            m_prefilterPipeline = createFilter("assets/shaders/PrefilterEnv.slang");
    }

    // The image-based lighting set of an HDR environment from the cubemap's top mip: its mip chain, the diffuse irradiance and
    // the pre-filtered specular cubemaps, and the BRDF LUT if there is none. Once per environment, waiting for the GPU (the
    // procedural sky updates its own, smaller set inside frames: addProceduralSkyPass).
    void Renderer::generateEnvironmentLighting()
    {
        struct EquirectPushConstants
        {
            uint32_t hdrTextureIndex;
            uint32_t cubemapStorageIndex;
            uint32_t cubemapSize;
            float rotation = 0.0f;
        } pushData;

        {
            nri::CommandBuffer mipCmd = beginSingleTimeCommands();
            m_environmentCubemap->generateMipmaps(mipCmd);
            endSingleTimeCommands(std::move(mipCmd));
        }

        // Overwrite descriptor slot in heap with Sampled Image Descriptor
        m_resourceHeap.registerTexture(*m_environmentCubemap, NRI_TEXTURE_USAGE_SHADER_RESOURCE);

        // ==========================================
        //  DIFFUSE IRRADIANCE CONVOLUTION
        // ==========================================

        constexpr uint32_t irradianceSize = 64; // dont forget to change sampler to hardcoded maxlod
        uint32_t irradianceNumMips = static_cast<uint32_t>(floor(log2(irradianceSize))) + 1;
        m_irradianceCubemap = CreateRef<Texture2D>(m_device.createTexture(nri::TextureDesc{
            .width = irradianceSize,
            .height = irradianceSize,
            .arrayLayers = 6,
            .isCubeMap = true,
            .mipLevels = irradianceNumMips,
            .sampleCount = 1,
            .usage = NRI_TEXTURE_USAGE_STORAGE,
            .format = NRI_FORMAT_R32G32B32A32_SFLOAT
        }));

        m_resourceHeap.registerTexture(*m_irradianceCubemap, NRI_TEXTURE_USAGE_STORAGE);

        createIBLPipelines();

        pushData.hdrTextureIndex = m_environmentCubemap->GetDescriptorIndexSlot();
        pushData.cubemapStorageIndex = m_irradianceCubemap->GetDescriptorIndexSlot();
        pushData.cubemapSize = irradianceSize;

        nri::CommandBuffer irradCmd = beginSingleTimeCommands();
        irradCmd.bindDescriptorHeaps(&m_resourceHeap, &m_samplerHeap);

        {
            const nri::TextureBarrierDesc toUav{
                .texture = m_irradianceCubemap->GetHandle(),
                .before = { .access = NRI_ACCESS_NONE, .stages = NRI_STAGE_NONE },
                .after = { .access = NRI_ACCESS_SHADER_WRITE, .stages = NRI_STAGE_COMPUTE }
            };
            irradCmd.resourceBarriers(std::span(&toUav, 1), {});
        }

        irradCmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_irradiancePipeline);

        std::vector<uint32_t> tempIrradMipSlots;
        // Loop through each mip level to generate all mips (just like Sascha!)
        for (uint32_t mip = 0; mip < irradianceNumMips; ++mip)
        {
            uint32_t mipSize = irradianceSize >> mip;

            // Target specifically this mip level with a spec-compliant storage descriptor
            uint32_t mipStorageSlot = m_resourceHeap.registerStorageTextureMip(*m_irradianceCubemap, mip);
            tempIrradMipSlots.push_back(mipStorageSlot);

            pushData.hdrTextureIndex = m_environmentCubemap->GetDescriptorIndexSlot();
            pushData.cubemapStorageIndex = mipStorageSlot;
            pushData.cubemapSize = mipSize;

            irradCmd.pushData(&pushData, sizeof(EquirectPushConstants));

            uint32_t irradGroupCountX = (mipSize + 15) / 16;
            uint32_t irradGroupCountY = (mipSize + 15) / 16;
            irradCmd.dispatch(irradGroupCountX, irradGroupCountY, 6);
        }

        {
            const nri::TextureBarrierDesc toSrv{
                .texture = m_irradianceCubemap->GetHandle(),
                .before = { .access = NRI_ACCESS_SHADER_WRITE, .stages = NRI_STAGE_COMPUTE },
                .after = { .access = NRI_ACCESS_SHADER_READ, .stages = NRI_STAGE_COMPUTE | NRI_STAGE_FRAGMENT | NRI_STAGE_RAY_TRACING }
            };
            irradCmd.resourceBarriers(std::span(&toSrv, 1), {});
        }

        endSingleTimeCommands(std::move(irradCmd));

        // Free the temporary per-mip storage descriptor slots
        for (uint32_t slot : tempIrradMipSlots)
        {
            m_resourceHeap.unregisterTexture(slot);
        }

        m_resourceHeap.registerTexture(*m_irradianceCubemap, NRI_TEXTURE_USAGE_SHADER_RESOURCE);

        // ==========================================
        //  SPECULAR IBL: PRE-FILTERED ENVIRONMENT MAP
        // ==========================================
        constexpr uint32_t prefilteredSize = 512; // dont forget to change sampler to hardcoded maxlod
        prefilterCubeMipLevels = static_cast<uint32_t>(floor(log2(prefilteredSize))) + 1;

        m_prefilteredEnvMap = CreateRef<Texture2D>(m_device.createTexture(nri::TextureDesc{
            .width = prefilteredSize,
            .height = prefilteredSize,
            .arrayLayers = 6,
            .isCubeMap = true,
            .mipLevels = prefilterCubeMipLevels,
            .sampleCount = 1,
            .usage = NRI_TEXTURE_USAGE_STORAGE,
            .format = NRI_FORMAT_R16G16B16A16_SFLOAT
        }));

        m_resourceHeap.registerTexture(*m_prefilteredEnvMap, NRI_TEXTURE_USAGE_STORAGE);

        struct PrefilterPushConstants
        {
            uint32_t envTextureIndex;
            uint32_t cubemapStorageIndex;
            uint32_t cubemapSize;
            float roughness;
        } prefilterData;

        std::vector<uint32_t> tempMipSlots;
        // Loop through each roughness mip level, one submission each: all of them in one ran for seconds under a capture
        // tool, past the 2 s GPU timeout (device lost).
        for (uint32_t mip = 0; mip < prefilterCubeMipLevels; ++mip)
        {
            nri::CommandBuffer prefCmd = beginSingleTimeCommands();
            prefCmd.bindDescriptorHeaps(&m_resourceHeap, &m_samplerHeap);
            if (mip == 0)
            {
                const nri::TextureBarrierDesc toUav{
                    .texture = m_prefilteredEnvMap->GetHandle(),
                    .before = { .access = NRI_ACCESS_NONE, .stages = NRI_STAGE_NONE },
                    .after = { .access = NRI_ACCESS_SHADER_WRITE, .stages = NRI_STAGE_COMPUTE }
                };
                prefCmd.resourceBarriers(std::span(&toUav, 1), {});
            }
            prefCmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_prefilterPipeline);

            uint32_t mipWidth = prefilteredSize >> mip;
            uint32_t mipHeight = prefilteredSize >> mip;
            float roughness = (float)mip / (float)(prefilterCubeMipLevels - 1);

            // Register a descriptor pointing directly to this mip level
            uint32_t mipStorageSlot = m_resourceHeap.registerStorageTextureMip(*m_prefilteredEnvMap, mip);
            tempMipSlots.push_back(mipStorageSlot);

            prefilterData.envTextureIndex = m_environmentCubemap->GetDescriptorIndexSlot();
            prefilterData.cubemapStorageIndex = mipStorageSlot; // Note: Needs slice/mip targeting in shader or descriptor binding if multi-mip storage
            prefilterData.cubemapSize = mipWidth;
            prefilterData.roughness = roughness;

            prefCmd.pushData(&prefilterData, sizeof(PrefilterPushConstants));

            uint32_t groupX = (mipWidth + 15) / 16;
            uint32_t groupY = (mipHeight + 15) / 16;
            prefCmd.dispatch(groupX, groupY, 6);
            if (mip + 1 == prefilterCubeMipLevels)
            {
                const nri::TextureBarrierDesc toSrv{
                    .texture = m_prefilteredEnvMap->GetHandle(),
                    .before = { .access = NRI_ACCESS_SHADER_WRITE, .stages = NRI_STAGE_COMPUTE },
                    .after = { .access = NRI_ACCESS_SHADER_READ, .stages = NRI_STAGE_COMPUTE | NRI_STAGE_FRAGMENT | NRI_STAGE_RAY_TRACING }
                };
                prefCmd.resourceBarriers(std::span(&toSrv, 1), {});
            }
            endSingleTimeCommands(std::move(prefCmd));
        }

        // Free the temporary per-mip storage descriptor slots
        for (uint32_t slot : tempMipSlots)
        {
            m_resourceHeap.unregisterTexture(slot);
        }
        m_resourceHeap.registerTexture(*m_prefilteredEnvMap, NRI_TEXTURE_USAGE_SHADER_RESOURCE);

        // ==========================================
        //  SPECULAR IBL: BRDF INTEGRATION MAP (2D LUT)
        // ==========================================
        createBRDFLut();
    }

    // The same for every environment: made once, kept when the environment changes to the procedural sky.
    void Renderer::createBRDFLut()
    {
        if (m_brdfLUT)
            return;

        constexpr uint32_t brdfLUTSize = 512;

        m_brdfLUT = CreateRef<Texture2D>(m_device.createTexture(nri::TextureDesc{
            .width = brdfLUTSize,
            .height = brdfLUTSize,
            .arrayLayers = 1,
            .isCubeMap = false,
            .mipLevels = 1,
            .sampleCount = 1,
            .usage = NRI_TEXTURE_USAGE_STORAGE,
            // R, G: the GGX split sum's scale and bias; B: the sheen's directional albedo (BRDFIntegration.slang).
            .format = NRI_FORMAT_R16G16B16A16_SFLOAT
        }));

        m_resourceHeap.registerTexture(*m_brdfLUT, NRI_TEXTURE_USAGE_STORAGE);

        nri::PipelineDesc brdfComputeDesc{};
        brdfComputeDesc.type = NRI_PIPELINE_COMPUTE;
        brdfComputeDesc.shaders.push_back({
            .stage = NRI_SHADER_STAGE_COMPUTE,
            .entryPoint = "compMain",
            .sourcePath = "assets/shaders/BRDFIntegration.slang"
        });
        nri::Pipeline brdfPipeline = m_device.createPipeline(brdfComputeDesc, m_shaderCompiler.handle());

        struct BRDFPushConstants
        {
            uint32_t lutStorageIndex;
            uint32_t lutSize;
        } brdfData;

        brdfData.lutStorageIndex = m_brdfLUT->GetDescriptorIndexSlot();
        brdfData.lutSize = brdfLUTSize;

        nri::CommandBuffer brdfCmd = beginSingleTimeCommands();
        brdfCmd.bindDescriptorHeaps(&m_resourceHeap, &m_samplerHeap);

        {
            const nri::TextureBarrierDesc toUav{
                .texture = m_brdfLUT->GetHandle(),
                .before = { .access = NRI_ACCESS_NONE, .stages = NRI_STAGE_NONE },
                .after = { .access = NRI_ACCESS_SHADER_WRITE, .stages = NRI_STAGE_COMPUTE }
            };
            brdfCmd.resourceBarriers(std::span(&toUav, 1), {});
        }

        brdfCmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, brdfPipeline);
        brdfCmd.pushData(&brdfData, sizeof(BRDFPushConstants));

        uint32_t brdfGroupX = (brdfLUTSize + 15) / 16;
        uint32_t brdfGroupY = (brdfLUTSize + 15) / 16;
        brdfCmd.dispatch(brdfGroupX, brdfGroupY, 1);

        {
            const nri::TextureBarrierDesc toSrv{
                .texture = m_brdfLUT->GetHandle(),
                .before = { .access = NRI_ACCESS_SHADER_WRITE, .stages = NRI_STAGE_COMPUTE },
                .after = { .access = NRI_ACCESS_SHADER_READ, .stages = NRI_STAGE_COMPUTE | NRI_STAGE_FRAGMENT | NRI_STAGE_RAY_TRACING }
            };
            brdfCmd.resourceBarriers(std::span(&toSrv, 1), {});
        }

        endSingleTimeCommands(std::move(brdfCmd));
        m_resourceHeap.registerTexture(*m_brdfLUT, NRI_TEXTURE_USAGE_SHADER_RESOURCE);
    }

    // Sizes of the procedural sky's textures. The LUTs as in the paper; the cubemaps smaller than an HDR map's (512 / 64 /
    // 512): the sky has no sharp detail (the sun's disc is drawn by the skybox), and these are rewritten in frames.
    static constexpr uint32_t SkyTransmittanceWidth = 256;
    static constexpr uint32_t SkyTransmittanceHeight = 64;
    static constexpr uint32_t SkyMultiScatteringSize = 32;
    static constexpr uint32_t SkyEnvironmentSize = 256;
    static constexpr uint32_t SkyCloudShadowSize = 256; // over 20 km: ~80 m texels (soft shadows of km-sized clouds)
    static constexpr uint32_t SkyIrradianceSize = 32;
    static constexpr uint32_t SkyPrefilteredSize = 128;

    static uint32_t MipCount(uint32_t size) { return static_cast<uint32_t>(floor(log2(size))) + 1; }

    // The procedural sky's pipelines (and the image-based lighting filters it runs every update), made at the start.
    void Renderer::createProceduralSkyPipelines()
    {
        createIBLPipelines();
        auto createSkyPipeline = [this](const char* entryPoint)
        {
            nri::PipelineDesc desc{};
            desc.type = NRI_PIPELINE_COMPUTE;
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = entryPoint, .sourcePath = "assets/shaders/SkyAtmosphere.slang" });
            return m_device.createPipeline(desc, m_shaderCompiler.handle());
        };
        if (!m_skyTransmittancePipeline)
            m_skyTransmittancePipeline = createSkyPipeline("transmittanceMain");
        if (!m_skyMultiScatteringPipeline)
            m_skyMultiScatteringPipeline = createSkyPipeline("multiScatteringMain");
        if (!m_skyCubemapPipeline)
            m_skyCubemapPipeline = createSkyPipeline("skyCubemapMain");
        if (!m_skyAerialPerspectivePipeline)
            m_skyAerialPerspectivePipeline = createSkyPipeline("aerialPerspectiveMain");
        if (!m_skyDownsamplePipeline)
            m_skyDownsamplePipeline = createSkyPipeline("downsampleCubeMain");
        if (!m_skyCloudShadowPipeline)
            m_skyCloudShadowPipeline = createSkyPipeline("cloudShadowMain");
        if (!m_skyHorizonBandPipeline)
            m_skyHorizonBandPipeline = createSkyPipeline("skyHorizonBandMain");
        if (!m_skyCloudShapeNoisePipeline)
            m_skyCloudShapeNoisePipeline = createSkyPipeline("cloudShapeNoiseMain");
        if (!m_skyCloudDetailNoisePipeline)
            m_skyCloudDetailNoisePipeline = createSkyPipeline("cloudDetailNoiseMain");
        if (!m_skyCloudWeatherPipeline)
            m_skyCloudWeatherPipeline = createSkyPipeline("cloudWeatherMain");
    }

    // The procedural sky's textures, when it becomes the environment. Each texture's own slot is its sampled view; the storage
    // views the passes write through are extra slots (m_skyStorageSlots), kept until the sky is released.
    void Renderer::createProceduralSkyResources()
    {
        createProceduralSkyPipelines();

        auto createLut = [this](uint32_t width, uint32_t height)
        {
            Ref<Texture2D> lut = CreateRef<Texture2D>(m_device.createTexture(nri::TextureDesc{
                .width = width,
                .height = height,
                .arrayLayers = 1,
                .isCubeMap = false,
                .mipLevels = 1,
                .sampleCount = 1,
                .usage = NRI_TEXTURE_USAGE_STORAGE,
                .format = NRI_FORMAT_R16G16B16A16_SFLOAT
            }));
            m_resourceHeap.registerTexture(*lut, NRI_TEXTURE_USAGE_SHADER_RESOURCE);
            return lut;
        };
        auto createCube = [this](uint32_t size, nri::ImageFormat format)
        {
            Ref<Texture2D> cube = createEnvironmentCube(size, format);
            m_resourceHeap.registerTexture(*cube, NRI_TEXTURE_USAGE_SHADER_RESOURCE);
            return cube;
        };
        m_skyTransmittanceLut = createLut(SkyTransmittanceWidth, SkyTransmittanceHeight);
        m_skyMultiScatteringLut = createLut(SkyMultiScatteringSize, SkyMultiScatteringSize);
        m_skyHorizonBand = createLut(shaderio::SkyHorizonBandWidth, shaderio::SkyHorizonBandHeight);
        m_skyHorizonBandStorageSlot = m_resourceHeap.registerStorageTextureMip(*m_skyHorizonBand, 0);
        m_environmentCubemap = createCube(SkyEnvironmentSize, NRI_FORMAT_R16G16B16A16_SFLOAT);
        m_irradianceCubemap = createCube(SkyIrradianceSize, NRI_FORMAT_R32G32B32A32_SFLOAT);
        m_prefilteredEnvMap = createCube(SkyPrefilteredSize, NRI_FORMAT_R16G16B16A16_SFLOAT);
        prefilterCubeMipLevels = MipCount(SkyPrefilteredSize);

        // [transmittance, multiple scattering, environment mips..., irradiance mips..., pre-filtered mips...]
        m_skyStorageSlots.clear();
        m_skyStorageSlots.push_back(m_resourceHeap.registerStorageTextureMip(*m_skyTransmittanceLut, 0));
        m_skyStorageSlots.push_back(m_resourceHeap.registerStorageTextureMip(*m_skyMultiScatteringLut, 0));
        for (Texture2D* cube : { m_environmentCubemap.get(), m_irradianceCubemap.get(), m_prefilteredEnvMap.get() })
            for (uint32_t mip = 0; mip < cube->getMipLevels(); ++mip)
                m_skyStorageSlots.push_back(m_resourceHeap.registerStorageTextureMip(*cube, mip));

        m_skyAerialPerspective = CreateRef<Texture2D>(m_device.createTexture(nri::TextureDesc{
            .width = shaderio::AerialPerspectiveSize,
            .height = shaderio::AerialPerspectiveSize,
            .arrayLayers = shaderio::AerialPerspectiveSlices,
            .isCubeMap = false,
            .mipLevels = 1,
            .sampleCount = 1,
            .usage = NRI_TEXTURE_USAGE_STORAGE,
            .format = NRI_FORMAT_R16G16B16A16_SFLOAT
        }));
        m_resourceHeap.registerTexture(*m_skyAerialPerspective, NRI_TEXTURE_USAGE_SHADER_RESOURCE);
        m_skyStorageSlots.push_back(m_resourceHeap.registerStorageTextureMip(*m_skyAerialPerspective, 0));

        for (size_t frame = 0; frame < m_skyCloudShadow.size(); ++frame)
        {
            m_skyCloudShadow[frame] = CreateRef<Texture2D>(m_device.createTexture(nri::TextureDesc{
                .width = SkyCloudShadowSize,
                .height = SkyCloudShadowSize,
                .arrayLayers = 1,
                .isCubeMap = false,
                .mipLevels = 1,
                .sampleCount = 1,
                .usage = NRI_TEXTURE_USAGE_STORAGE,
                .format = NRI_FORMAT_R16_SFLOAT
            }));
            m_resourceHeap.registerTexture(*m_skyCloudShadow[frame], NRI_TEXTURE_USAGE_SHADER_RESOURCE);
            m_skyCloudShadowStorageSlots[frame] = m_resourceHeap.registerStorageTextureMip(*m_skyCloudShadow[frame], 0);
        }

        // Cloud noise, made once here (it never changes): tiling 3D noise stored as 2D arrays, and the weather map.
        auto createNoise = [this](uint32_t size, uint32_t layers)
        {
            Ref<Texture2D> texture = CreateRef<Texture2D>(m_device.createTexture(nri::TextureDesc{
                .width = size,
                .height = size,
                .arrayLayers = layers,
                .isCubeMap = false,
                .mipLevels = 1,
                .sampleCount = 1,
                .usage = NRI_TEXTURE_USAGE_STORAGE,
                .format = NRI_FORMAT_R16G16B16A16_SFLOAT
            }));
            m_resourceHeap.registerTexture(*texture, NRI_TEXTURE_USAGE_SHADER_RESOURCE);
            return texture;
        };
        constexpr uint32_t CloudShapeSize = 64;   // SkyAtmosphere.slang's sizes
        constexpr uint32_t CloudDetailSize = 32;
        constexpr uint32_t CloudWeatherSize = 128;
        m_skyCloudShape = createNoise(CloudShapeSize, CloudShapeSize);
        m_skyCloudDetail = createNoise(CloudDetailSize, CloudDetailSize);
        m_skyCloudWeather = createNoise(CloudWeatherSize, 1);
        {
            const uint32_t shapeStorage = m_resourceHeap.registerStorageTextureMip(*m_skyCloudShape, 0);
            const uint32_t detailStorage = m_resourceHeap.registerStorageTextureMip(*m_skyCloudDetail, 0);
            const uint32_t weatherStorage = m_resourceHeap.registerStorageTextureMip(*m_skyCloudWeather, 0);

            nri::CommandBuffer cmd = beginSingleTimeCommands();
            cmd.bindDescriptorHeaps(&m_resourceHeap, &m_samplerHeap);
            {
                const nri::TextureBarrierDesc toUav[3] = {
                    { .texture = m_skyCloudShape->GetHandle(),   .before = { .access = NRI_ACCESS_NONE, .stages = NRI_STAGE_NONE }, .after = { .access = NRI_ACCESS_SHADER_WRITE, .stages = NRI_STAGE_COMPUTE } },
                    { .texture = m_skyCloudDetail->GetHandle(),  .before = { .access = NRI_ACCESS_NONE, .stages = NRI_STAGE_NONE }, .after = { .access = NRI_ACCESS_SHADER_WRITE, .stages = NRI_STAGE_COMPUTE } },
                    { .texture = m_skyCloudWeather->GetHandle(), .before = { .access = NRI_ACCESS_NONE, .stages = NRI_STAGE_NONE }, .after = { .access = NRI_ACCESS_SHADER_WRITE, .stages = NRI_STAGE_COMPUTE } }
                };
                cmd.resourceBarriers(toUav, {});
            }
            shaderio::PushConstantSkyAtmosphere noisePush{};
            noisePush.outputStorageIndex = shapeStorage;
            cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_skyCloudShapeNoisePipeline);
            cmd.pushData(&noisePush, sizeof(noisePush));
            cmd.dispatch(CloudShapeSize / 4, CloudShapeSize / 4, CloudShapeSize / 4);
            noisePush.outputStorageIndex = detailStorage;
            cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_skyCloudDetailNoisePipeline);
            cmd.pushData(&noisePush, sizeof(noisePush));
            cmd.dispatch(CloudDetailSize / 4, CloudDetailSize / 4, CloudDetailSize / 4);
            noisePush.outputStorageIndex = weatherStorage;
            cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_skyCloudWeatherPipeline);
            cmd.pushData(&noisePush, sizeof(noisePush));
            cmd.dispatch(CloudWeatherSize / 8, CloudWeatherSize / 8, 1);
            {
                const nri::TextureBarrierDesc toSrv[3] = {
                    { .texture = m_skyCloudShape->GetHandle(),   .before = { .access = NRI_ACCESS_SHADER_WRITE, .stages = NRI_STAGE_COMPUTE }, .after = { .access = NRI_ACCESS_SHADER_READ, .stages = NRI_STAGE_COMPUTE | NRI_STAGE_FRAGMENT | NRI_STAGE_RAY_TRACING } },
                    { .texture = m_skyCloudDetail->GetHandle(),  .before = { .access = NRI_ACCESS_SHADER_WRITE, .stages = NRI_STAGE_COMPUTE }, .after = { .access = NRI_ACCESS_SHADER_READ, .stages = NRI_STAGE_COMPUTE | NRI_STAGE_FRAGMENT | NRI_STAGE_RAY_TRACING } },
                    { .texture = m_skyCloudWeather->GetHandle(), .before = { .access = NRI_ACCESS_SHADER_WRITE, .stages = NRI_STAGE_COMPUTE }, .after = { .access = NRI_ACCESS_SHADER_READ, .stages = NRI_STAGE_COMPUTE | NRI_STAGE_FRAGMENT | NRI_STAGE_RAY_TRACING } }
                };
                cmd.resourceBarriers(toSrv, {});
            }
            endSingleTimeCommands(std::move(cmd));

            m_resourceHeap.unregisterTexture(shapeStorage);
            m_resourceHeap.unregisterTexture(detailStorage);
            m_resourceHeap.unregisterTexture(weatherStorage);
        }

        // The BRDF LUT stays across environments; a scene that starts with the sky has none yet.
        createBRDFLut();
    }

    // A frame in which the sky's settings changed rewrites it and its IBL before anything reads them: the atmosphere LUTs
    // (only when the atmosphere changed), every mip of the environment cubemap, the irradiance and the pre-filtered cubemaps.
    // ~1-2 ms of compute in that frame and no CPU wait, instead of rebuilding the HDR-sized set with a GPU wait per step.
    shaderio::PushConstantSkyAtmosphere Renderer::makeSkyAtmospherePush(const SkyAtmosphereSettings& settings, const glm::vec2& cloudOffsetKm,
                                                                        float viewerAltitudeKm) const
    {
        shaderio::PushConstantSkyAtmosphere push{};
        const float sunLength = glm::length(settings.SunDirection);
        push.sunDirection = sunLength > 1e-6f ? settings.SunDirection / sunLength : glm::vec3(0.0f, 1.0f, 0.0f);
        push.sunIlluminance = glm::max(settings.SunIlluminance, glm::vec3(0.0f));
        push.groundAlbedo = glm::clamp(settings.GroundAlbedo, glm::vec3(0.0f), glm::vec3(1.0f));
        push.rayleighScale = glm::max(settings.RayleighScale, 0.0f);
        push.mieScale = glm::max(settings.MieScale, 0.0f);
        push.ozoneScale = glm::max(settings.OzoneScale, 0.0f);
        push.mieAnisotropy = glm::clamp(settings.MieAnisotropy, 0.0f, 0.99f);
        push.cameraAltitudeKm = glm::clamp(viewerAltitudeKm, 0.0f, 99.0f);
        // (the scene sky's LUTs; the preview environment's pass puts its own in -- the scene may have no sky)
        push.transmittanceTextureIndex = m_skyTransmittanceLut ? m_skyTransmittanceLut->GetDescriptorIndexSlot() : 0xFFFFFFFF;
        push.multiScatteringTextureIndex = m_skyMultiScatteringLut ? m_skyMultiScatteringLut->GetDescriptorIndexSlot() : 0xFFFFFFFF;
        const bool clouds = settings.Clouds && m_skyCloudShape && settings.CloudCoverage > 0.0f && settings.CloudDensity > 0.0f;
        push.cloudShapeTextureIndex = clouds ? m_skyCloudShape->GetDescriptorIndexSlot() : 0xFFFFFFFF;
        push.cloudDetailTextureIndex = clouds ? m_skyCloudDetail->GetDescriptorIndexSlot() : 0xFFFFFFFF;
        push.cloudWeatherTextureIndex = clouds ? m_skyCloudWeather->GetDescriptorIndexSlot() : 0xFFFFFFFF;
        push.cloudCoverage = glm::clamp(settings.CloudCoverage, 0.0f, 1.0f);
        push.cloudDensity = glm::max(settings.CloudDensity, 0.0f);
        push.cloudBottomKm = glm::clamp(settings.CloudBottomKm, 0.0f, 90.0f);
        push.cloudThicknessKm = glm::clamp(settings.CloudThicknessKm, 0.05f, 20.0f);
        push.cloudScaleKm = glm::max(settings.CloudScaleKm, 0.1f);
        push.cloudOffsetXKm = cloudOffsetKm.x;
        push.cloudOffsetZKm = cloudOffsetKm.y;
        const float moonLength = glm::length(settings.MoonDirection);
        push.moonDirection = moonLength > 1e-6f ? settings.MoonDirection / moonLength : glm::vec3(0.0f, -1.0f, 0.0f);
        push.moonIlluminance = glm::max(settings.MoonIlluminance, glm::vec3(0.0f));
        return push;
    }

    float Renderer::skyViewerAltitudeKm() const
    {
        // The world origin's altitude plus the camera's height above it (not below: the ground of the sky model is there).
        const float cameraY = static_cast<float>(m_renderOrigin.y + static_cast<double>(m_cameraPosition.y)); // (the world's height)
        const float cameraKm = glm::max(cameraY, 0.0f) * WorldUnits::ToMeters(1.0f) / 1000.0f;
        return glm::clamp(m_proceduralSky.AltitudeKm + cameraKm, 0.0f, 99.0f);
    }

    // The procedural sky's update (addProceduralSkyPass, addPreviewEnvironmentPass): the atmosphere LUTs, the environment cube's
    // top mip (all faces or one slice), the horizon band, the other mips and the irradiance, the pre-filtered reflections.
    // The atmosphere the LUTs hold (SetProceduralSky's test): another value renders them again; a moving sun does not.
    static bool SameAtmosphere(const SkyAtmosphereSettings& a, const SkyAtmosphereSettings& b)
    {
        return a.RayleighScale == b.RayleighScale && a.MieScale == b.MieScale && a.OzoneScale == b.OzoneScale && a.GroundAlbedo == b.GroundAlbedo;
    }

    struct SkyPassData
    {
        nri::Pipeline* transmittance;
        nri::Pipeline* multiScattering;
        nri::Pipeline* cubemap;
        nri::Pipeline* downsample;
        nri::Pipeline* irradiance;
        nri::Pipeline* prefilter;
        nri::Pipeline* horizonBand;
        NriTexture transmittanceTex;
        NriTexture multiScatteringTex;
        NriTexture horizonBandTex;
        NriTexture irradianceTex;
        NriTexture prefilteredTex;
        shaderio::PushConstantSkyAtmosphere push;
        std::vector<uint32_t> storageSlots;
        uint32_t environmentSlot;
        uint32_t horizonBandSlot;
        bool updateLuts;
        int stage;
        // An environment file in place of the sky (the preview scene's Environment Cube Map): converted into the cube's top mip.
        nri::Pipeline* mapPipeline = nullptr;
        uint32_t mapTextureIndex = ~0u;
        float mapRotation = 0.0f;
    };

    static void RecordSkyUpdate(nri::CommandBuffer& cmd, const SkyPassData& data)
    {
        const uint32_t environmentMips = MipCount(SkyEnvironmentSize);
        const uint32_t irradianceMips = MipCount(SkyIrradianceSize);
        const uint32_t prefilteredMips = MipCount(SkyPrefilteredSize);
        const uint32_t* environmentStorage = data.storageSlots.data() + 2;
        const uint32_t* irradianceStorage = environmentStorage + environmentMips;
        const uint32_t* prefilteredStorage = irradianceStorage + irradianceMips;
        const bool all = data.stage < 0;

        // The previous frames still in flight read these textures: their reads finish before this rewrites them.
        cmd.executionBarrier();

        const auto transitionSkyTex = [&](NriTexture tex, bool toWrite)
        {
            if (!tex)
                return;
            const nri::ResourceState srvState{ .access = NRI_ACCESS_SHADER_READ, .stages = NRI_STAGE_COMPUTE | NRI_STAGE_FRAGMENT | NRI_STAGE_RAY_TRACING };
            const nri::ResourceState uavState{ .access = NRI_ACCESS_SHADER_WRITE, .stages = NRI_STAGE_COMPUTE };
            const nri::TextureBarrierDesc b{
                .texture = tex,
                .before = toWrite ? srvState : uavState,
                .after = toWrite ? uavState : srvState
            };
            cmd.resourceBarriers(std::span(&b, 1), {});
        };

        shaderio::PushConstantSkyAtmosphere push = data.push;
        if (all && data.updateLuts)
        {
            transitionSkyTex(data.transmittanceTex, true);
            cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, *data.transmittance);
            push.outputStorageIndex = data.storageSlots[0];
            push.outputSize = SkyTransmittanceWidth;
            push.outputHeight = SkyTransmittanceHeight;
            cmd.pushData(&push, sizeof(push));
            cmd.dispatch((SkyTransmittanceWidth + 7) / 8, (SkyTransmittanceHeight + 7) / 8, 1);
            transitionSkyTex(data.transmittanceTex, false);
            cmd.executionBarrier();

            transitionSkyTex(data.multiScatteringTex, true);
            cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, *data.multiScattering);
            push.outputStorageIndex = data.storageSlots[1];
            push.outputSize = SkyMultiScatteringSize;
            push.outputHeight = SkyMultiScatteringSize;
            cmd.pushData(&push, sizeof(push));
            cmd.dispatch((SkyMultiScatteringSize + 7) / 8, (SkyMultiScatteringSize + 7) / 8, 1);
            transitionSkyTex(data.multiScatteringTex, false);
            cmd.executionBarrier();
        }

        // An environment file's image: converted into the top mip (all six faces) instead of the sky.
        if (data.mapPipeline)
        {
            shaderio::PushConstantEquirect convert{};
            convert.hdrTextureIndex = data.mapTextureIndex;
            convert.cubemapStorageIndex = environmentStorage[0];
            convert.cubemapSize = SkyEnvironmentSize;
            convert.rotation = data.mapRotation;
            cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, *data.mapPipeline);
            cmd.pushData(&convert, sizeof(convert));
            cmd.dispatch((SkyEnvironmentSize + 15) / 16, (SkyEnvironmentSize + 15) / 16, 6);
            cmd.executionBarrier();
        }
        // The top mip raymarched (sky and clouds): all six faces, or the one of this slice.
        else if (all || data.stage <= 5)
        {
            cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, *data.cubemap);
            push.outputStorageIndex = environmentStorage[0];
            push.outputSize = SkyEnvironmentSize;
            push.outputHeight = SkyEnvironmentSize;
            push.firstFace = all ? 0u : static_cast<uint32_t>(data.stage);
            cmd.pushData(&push, sizeof(push));
            cmd.dispatch((SkyEnvironmentSize + 15) / 16, (SkyEnvironmentSize + 15) / 16, all ? 6 : 1);
            cmd.executionBarrier();
            push.firstFace = 0;
        }

        // The horizon band (the skybox's far clouds): whole, or this stage's slice of its columns.
        if (data.horizonBand && (all || data.stage < static_cast<int>(shaderio::SkyHorizonBandSlices)))
        {
            transitionSkyTex(data.horizonBandTex, true);
            const uint32_t columns = all ? shaderio::SkyHorizonBandWidth : shaderio::SkyHorizonBandWidth / shaderio::SkyHorizonBandSlices;
            cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, *data.horizonBand);
            push.outputStorageIndex = data.horizonBandSlot;
            push.outputSize = shaderio::SkyHorizonBandWidth;
            push.outputHeight = shaderio::SkyHorizonBandHeight;
            push.firstFace = all ? 0u : static_cast<uint32_t>(data.stage) * columns;
            cmd.pushData(&push, sizeof(push));
            cmd.dispatch((columns + 15) / 16, (shaderio::SkyHorizonBandHeight + 15) / 16, 1);
            push.firstFace = 0;
            transitionSkyTex(data.horizonBandTex, false);
        }

        // Every other mip averaged from the one above it, then the IBL filters, as for an HDR map (reading the mips).
        if (all || data.stage == 6)
        {
            cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, *data.downsample);
            for (uint32_t mip = 1; mip < environmentMips; ++mip)
            {
                const uint32_t size = std::max(SkyEnvironmentSize >> mip, 1u);
                push.outputStorageIndex = environmentStorage[mip];
                push.outputSize = size;
                push.outputHeight = size;
                push.sourceTextureIndex = data.environmentSlot;
                push.sourceLod = static_cast<float>(mip - 1);
                cmd.pushData(&push, sizeof(push));
                cmd.dispatch((size + 15) / 16, (size + 15) / 16, 6);
                cmd.executionBarrier();
            }

            transitionSkyTex(data.irradianceTex, true);
            cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, *data.irradiance);
            for (uint32_t mip = 0; mip < irradianceMips; ++mip)
            {
                shaderio::PushConstantEquirect filter{};
                filter.hdrTextureIndex = data.environmentSlot;
                filter.cubemapStorageIndex = irradianceStorage[mip];
                filter.cubemapSize = std::max(SkyIrradianceSize >> mip, 1u);
                cmd.pushData(&filter, sizeof(filter));
                cmd.dispatch((filter.cubemapSize + 15) / 16, (filter.cubemapSize + 15) / 16, 6);
            }
            transitionSkyTex(data.irradianceTex, false);
        }
        if (all || data.stage == 7)
        {
            struct PrefilterPushConstants // PrefilterEnv.slang
            {
                uint32_t envTextureIndex;
                uint32_t cubemapStorageIndex;
                uint32_t cubemapSize;
                float roughness;
            };
            transitionSkyTex(data.prefilteredTex, true);
            cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, *data.prefilter);
            for (uint32_t mip = 0; mip < prefilteredMips; ++mip)
            {
                PrefilterPushConstants filter{};
                filter.envTextureIndex = data.environmentSlot;
                filter.cubemapStorageIndex = prefilteredStorage[mip];
                filter.cubemapSize = std::max(SkyPrefilteredSize >> mip, 1u);
                filter.roughness = static_cast<float>(mip) / static_cast<float>(prefilteredMips - 1);
                cmd.pushData(&filter, sizeof(filter));
                cmd.dispatch((filter.cubemapSize + 15) / 16, (filter.cubemapSize + 15) / 16, 6);
            }
            transitionSkyTex(data.prefilteredTex, false);
        }
    }

    void Renderer::addProceduralSkyPass()
    {
        if (!m_proceduralSkyActive)
            return;

        // Wind moves the clouds' offset on in real time (also while editing).
        const auto now = std::chrono::steady_clock::now();
        const float elapsed = m_skyLastUpdateTime == std::chrono::steady_clock::time_point{}
            ? 0.0f : glm::clamp(std::chrono::duration<float>(now - m_skyLastUpdateTime).count(), 0.0f, 0.25f);
        m_skyLastUpdateTime = now;
        m_skyWindOffsetKm += m_proceduralSky.CloudWindKmPerSecond * elapsed;
        const float viewerAltitudeKm = skyViewerAltitudeKm();

        // A change of the sky's settings renders it whole, in this frame. The wind and the viewer's height (which change a little
        // every frame) render it over 8 frames instead: one cube face per frame, then the mips and the irradiance, then the
        // reflections' filter. Each cycle renders one wind offset and height (taken when it starts), so the faces agree.
        int stage = -1; // -1: everything now; 0..5: that face; 6: mips + irradiance; 7: pre-filtered reflections
        if (!m_skyDirty && !m_skyLutsDirty)
        {
            if (m_skySliceStage >= 0)
                stage = m_skySliceStage;
            else
            {
                const bool clouds = m_proceduralSky.Clouds && m_proceduralSky.CloudCoverage > 0.0f && m_proceduralSky.CloudDensity > 0.0f;
                const bool windMoved = clouds && glm::length(m_skyWindOffsetKm - m_skyRenderedWindOffsetKm) > 0.002f;
                const bool viewerMoved = std::abs(viewerAltitudeKm - m_skyRenderedAltitudeKm) > 0.02f;
                if (!windMoved && !viewerMoved)
                    return;
                stage = 0;
            }
        }
        if (stage <= 0)
        {
            m_skyCyclePush = makeSkyAtmospherePush(m_proceduralSky, m_proceduralSky.CloudOffsetKm + m_skyWindOffsetKm, viewerAltitudeKm);
            m_skyRenderedWindOffsetKm = m_skyWindOffsetKm;
            m_skyRenderedAltitudeKm = viewerAltitudeKm;
        }

        SkyPassData data{};
        data.transmittance = &m_skyTransmittancePipeline;
        data.multiScattering = &m_skyMultiScatteringPipeline;
        data.cubemap = &m_skyCubemapPipeline;
        data.downsample = &m_skyDownsamplePipeline;
        data.irradiance = &m_irradiancePipeline;
        data.prefilter = &m_prefilterPipeline;
        data.transmittanceTex = m_skyTransmittanceLut ? m_skyTransmittanceLut->GetHandle() : nullptr;
        data.multiScatteringTex = m_skyMultiScatteringLut ? m_skyMultiScatteringLut->GetHandle() : nullptr;
        data.horizonBandTex = m_skyHorizonBand ? m_skyHorizonBand->GetHandle() : nullptr;
        data.irradianceTex = m_irradianceCubemap ? m_irradianceCubemap->GetHandle() : nullptr;
        data.prefilteredTex = m_prefilteredEnvMap ? m_prefilteredEnvMap->GetHandle() : nullptr;
        data.storageSlots = m_skyStorageSlots;
        data.environmentSlot = m_environmentCubemap->GetDescriptorIndexSlot();
        // Only for clouds: without them the sky near the horizon is smooth and the cubemap holds it (the band's raymarch is the
        // dearest part of the sky update).
        const bool skyClouds = m_proceduralSky.Clouds && m_proceduralSky.CloudCoverage > 0.0f && m_proceduralSky.CloudDensity > 0.0f;
        data.horizonBand = (m_skyHorizonBand && skyClouds) ? &m_skyHorizonBandPipeline : nullptr;
        data.horizonBandSlot = m_skyHorizonBandStorageSlot;
        data.updateLuts = m_skyLutsDirty;
        data.push = m_skyCyclePush;
        data.stage = stage;

        m_renderGraph.AddPass("Procedural Sky", RGPassFlags::NeverCull,
            [](RGBuilder&)
            {
                // Its textures are the renderer's and are read through the frame uniforms' slots, which the graph does not
                // track: the pass orders itself with full barriers (only in frames that update the sky).
            },
            [data = std::move(data)](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                RecordSkyUpdate(cmd, data);
                // Everything after this in the frame (skybox, lighting, reflections, DDGI, path tracer) sees the new sky.
                cmd.executionBarrier();
            });

        m_skyDirty = false;
        m_skyLutsDirty = false;
        m_skySliceStage = stage >= 0 && stage < 7 ? stage + 1 : -1;
        if (m_skySliceStage < 0)
        {
            // Built from the environment: made again from the new sky next frame. The path tracer's accumulation restarts.
            m_renderGraph.ResetHistory("PT Environment Importance");
            m_renderGraph.ResetHistory("Path Tracer Accumulation");
        }
    }

    void Renderer::SetPreviewEnvironment(const SkyAtmosphereSettings& settings)
    {
        if (!m_isEditor)
            return;
        PreviewEnvironment& preview = m_previewEnvironment;
        if (preview.Environment && settings == preview.Settings)
            return;
        if (!preview.Environment || !SameAtmosphere(settings, preview.Settings))
            preview.LutsDirty = true;
        preview.Settings = settings;
        preview.Dirty = true;
        createPreviewEnvironmentResources(preview);
    }

    bool Renderer::SetPreviewSceneEnvironment(const std::filesystem::path& map, float rotation, const SkyAtmosphereSettings& sky)
    {
        if (!m_isEditor)
            return false;
        PreviewEnvironment& preview = m_previewSceneEnvironment;
        createPreviewEnvironmentResources(preview);

        if (map != preview.MapPath)
        {
            // A new file: read once here (as SetEnvironmentMap reads the scene's), converted into the cube inside a frame.
            Ref<Texture2D> image;
            if (!map.empty())
            {
                std::error_code error;
                if (!std::filesystem::is_regular_file(map, error))
                {
                    NOX_CORE_WARN("Preview scene: environment file not found: {}", map.generic_string());
                    return false;
                }
                image = TextureImporter::LoadTexture2D(map, {}, this);
                if (!image)
                {
                    NOX_CORE_WARN("Preview scene: {} could not be read as an environment (an .hdr panorama or a .dds cubemap)", map.generic_string());
                    return false;
                }
                // The conversion's pipeline, once (as InitializeEnvironmentLighting makes the scene's).
                const bool cube = image->getArrayLayers() == 6;
                nri::Pipeline& pipeline = cube ? m_previewCubeResamplePipeline : m_previewEquirectPipeline;
                if (!pipeline)
                {
                    nri::PipelineDesc desc{};
                    desc.type = NRI_PIPELINE_COMPUTE;
                    desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "compMain",
                                             .sourcePath = cube ? "assets/shaders/CubemapResample.slang" : "assets/shaders/EquirectToCubemap.slang" });
                    pipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
                }
                if (!pipeline)
                    return false;
            }
            if (preview.Map)
                deferTextureRelease(preview.Map);
            preview.Map = image;
            preview.MapIsCube = image && image->getArrayLayers() == 6;
            preview.MapPath = map;
            preview.MapRotation = rotation;
            preview.Settings = sky;
            preview.Dirty = true;
            preview.LutsDirty = true;
            return true;
        }
        if (!map.empty())
        {
            if (rotation != preview.MapRotation)
            {
                preview.MapRotation = rotation;
                preview.Dirty = true;
            }
            return true;
        }
        if (sky != preview.Settings || !preview.Ready)
        {
            if (!SameAtmosphere(sky, preview.Settings))
                preview.LutsDirty = true;
            preview.Settings = sky;
            preview.Dirty = true;
        }
        return true;
    }

    void Renderer::createPreviewEnvironmentResources(PreviewEnvironment& preview)
    {
        if (preview.Environment)
            return;
        // Its textures, once, as createProceduralSkyResources makes the scene sky's (no clouds, no horizon band, no aerial
        // perspective: a preview shows none of them). The pipelines and the BRDF LUT are shared with the scene's sky.
        createProceduralSkyPipelines();
        createIBLPipelines();
        createBRDFLut();
        auto createLut = [this](uint32_t width, uint32_t height)
        {
            Ref<Texture2D> lut = CreateRef<Texture2D>(m_device.createTexture(nri::TextureDesc{
                .width = width,
                .height = height,
                .arrayLayers = 1,
                .isCubeMap = false,
                .mipLevels = 1,
                .sampleCount = 1,
                .usage = NRI_TEXTURE_USAGE_STORAGE,
                .format = NRI_FORMAT_R16G16B16A16_SFLOAT
            }));
            m_resourceHeap.registerTexture(*lut, NRI_TEXTURE_USAGE_SHADER_RESOURCE);
            return lut;
        };
        auto createCube = [this](uint32_t size, nri::ImageFormat format)
        {
            Ref<Texture2D> cube = createEnvironmentCube(size, format);
            m_resourceHeap.registerTexture(*cube, NRI_TEXTURE_USAGE_SHADER_RESOURCE);
            return cube;
        };
        preview.TransmittanceLut = createLut(SkyTransmittanceWidth, SkyTransmittanceHeight);
        preview.MultiScatteringLut = createLut(SkyMultiScatteringSize, SkyMultiScatteringSize);
        preview.Environment = createCube(SkyEnvironmentSize, NRI_FORMAT_R16G16B16A16_SFLOAT);
        preview.Irradiance = createCube(SkyIrradianceSize, NRI_FORMAT_R32G32B32A32_SFLOAT);
        preview.Prefiltered = createCube(SkyPrefilteredSize, NRI_FORMAT_R16G16B16A16_SFLOAT);
        // [transmittance, multiple scattering, environment mips..., irradiance mips..., pre-filtered mips...] (RecordSkyUpdate)
        preview.StorageSlots.push_back(m_resourceHeap.registerStorageTextureMip(*preview.TransmittanceLut, 0));
        preview.StorageSlots.push_back(m_resourceHeap.registerStorageTextureMip(*preview.MultiScatteringLut, 0));
        for (Texture2D* cube : { preview.Environment.get(), preview.Irradiance.get(), preview.Prefiltered.get() })
            for (uint32_t mip = 0; mip < cube->getMipLevels(); ++mip)
                preview.StorageSlots.push_back(m_resourceHeap.registerStorageTextureMip(*cube, mip));
    }

    void Renderer::addPreviewEnvironmentPass()
    {
        addPreviewEnvironmentPass(m_previewEnvironment, "Preview Environment");
        addPreviewEnvironmentPass(m_previewSceneEnvironment, "Preview Scene Environment");
    }

    void Renderer::addPreviewEnvironmentPass(PreviewEnvironment& preview, const char* name)
    {
        if (!preview.Dirty || !preview.Environment)
            return;

        // Everything at once, as the scene sky's pass does when its settings change (the LUTs only when the atmosphere changed).
        SkyAtmosphereSettings settings = preview.Settings;
        settings.Clouds = false;
        SkyPassData data{};
        data.transmittance = &m_skyTransmittancePipeline;
        data.multiScattering = &m_skyMultiScatteringPipeline;
        data.cubemap = &m_skyCubemapPipeline;
        data.downsample = &m_skyDownsamplePipeline;
        data.irradiance = &m_irradiancePipeline;
        data.prefilter = &m_prefilterPipeline;
        data.horizonBand = nullptr;
        data.transmittanceTex = preview.TransmittanceLut->GetHandle();
        data.multiScatteringTex = preview.MultiScatteringLut->GetHandle();
        data.horizonBandTex = nullptr;
        data.irradianceTex = preview.Irradiance->GetHandle();
        data.prefilteredTex = preview.Prefiltered->GetHandle();
        data.storageSlots = preview.StorageSlots;
        data.environmentSlot = preview.Environment->GetDescriptorIndexSlot();
        data.horizonBandSlot = ~0u;
        data.updateLuts = preview.LutsDirty;
        data.stage = -1;
        data.push = makeSkyAtmospherePush(settings, settings.CloudOffsetKm, settings.AltitudeKm);
        data.push.transmittanceTextureIndex = preview.TransmittanceLut->GetDescriptorIndexSlot();
        data.push.multiScatteringTextureIndex = preview.MultiScatteringLut->GetDescriptorIndexSlot();
        // A file's image converted into the cube's top mip in place of the sky (EquirectToCubemap / CubemapResample, as
        // InitializeEnvironmentLighting converts the scene's), turned by its rotation; the rest is the same.
        if (preview.Map)
        {
            data.mapPipeline = preview.MapIsCube ? &m_previewCubeResamplePipeline : &m_previewEquirectPipeline;
            data.mapTextureIndex = preview.Map->GetDescriptorIndexSlot();
            data.mapRotation = preview.MapRotation;
            data.updateLuts = false;
        }

        m_renderGraph.AddPass(name, RGPassFlags::NeverCull,
            [](RGBuilder&)
            {
                // The previews' own textures, read through their views' uniforms: ordered with full barriers, as the sky's.
            },
            [data = std::move(data)](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                RecordSkyUpdate(cmd, data);
                cmd.executionBarrier();
            });
        preview.Dirty = false;
        preview.LutsDirty = preview.Map ? preview.LutsDirty : false;
        preview.Ready = true;
    }

    void Renderer::addCloudShadowPass()
    {
        uniformData.cloudShadowTextureIndex = ~0u;
        const SkyAtmosphereSettings& sky = m_proceduralSky;
        const bool clouds = sky.Clouds && sky.CloudCoverage > 0.0f && sky.CloudDensity > 0.0f;
        const Ref<Texture2D>& map = m_skyCloudShadow[frameIndex % m_skyCloudShadow.size()];
        if (!m_proceduralSkyActive || !clouds || !map || !m_skyCloudShadowPipeline || m_shadowMaskLightIndex == ~0u ||
            m_shadowMaskLightDirection.y <= 0.0f)
            return;

        // 20 km around the camera, snapped to whole texels so it does not crawl as the camera moves. The ground (world y = 0)
        // stands at the world origin's altitude.
        constexpr float ExtentKm = 10.0f;
        const float texelKm = 2.0f * ExtentKm / static_cast<float>(SkyCloudShadowSize);
        const float kmPerUnit = WorldUnits::ToMeters(1.0f) / 1000.0f;
        const glm::vec2 centerKm = glm::round(glm::vec2(m_cameraPosition.x, m_cameraPosition.z) * kmPerUnit / texelKm) * texelKm;

        // The map is centred in the GPU's (relative) space, the clouds are the world's: the render origin is added to where the cloud
        // field is read, so the shadows stay where the clouds are when the origin moves (large world coordinates).
        const glm::vec2 originKm = glm::vec2(glm::dvec2(m_renderOrigin.x, m_renderOrigin.z) * static_cast<double>(kmPerUnit));
        shaderio::PushConstantSkyAtmosphere push = makeSkyAtmospherePush(sky, sky.CloudOffsetKm + m_skyWindOffsetKm + originKm, sky.AltitudeKm);
        push.sunDirection = m_shadowMaskLightDirection;
        push.outputStorageIndex = m_skyCloudShadowStorageSlots[frameIndex % m_skyCloudShadow.size()];
        push.outputSize = SkyCloudShadowSize;
        push.cloudShadowExtentKm = ExtentKm;
        push.cloudShadowCenterKm = centerKm;

        nri::Pipeline* pipeline = &m_skyCloudShadowPipeline;
        NriTexture cloudShadowTex = map->GetHandle();
        m_renderGraph.AddPass("Cloud Shadows", RGPassFlags::NeverCull,
            [](RGBuilder&)
            {
                // Read through the frame uniforms by the lighting passes, which the graph does not track: explicit barriers around it.
            },
            [push, pipeline, cloudShadowTex](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                {
                    const nri::TextureBarrierDesc toUav{
                        .texture = cloudShadowTex,
                        .before = { .access = NRI_ACCESS_SHADER_READ, .stages = NRI_STAGE_COMPUTE | NRI_STAGE_FRAGMENT | NRI_STAGE_RAY_TRACING },
                        .after = { .access = NRI_ACCESS_SHADER_WRITE, .stages = NRI_STAGE_COMPUTE }
                    };
                    cmd.resourceBarriers(std::span(&toUav, 1), {});
                }
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
                cmd.pushData(&push, sizeof(push));
                cmd.dispatch((SkyCloudShadowSize + 7) / 8, (SkyCloudShadowSize + 7) / 8, 1);
                {
                    const nri::TextureBarrierDesc toSrv{
                        .texture = cloudShadowTex,
                        .before = { .access = NRI_ACCESS_SHADER_WRITE, .stages = NRI_STAGE_COMPUTE },
                        .after = { .access = NRI_ACCESS_SHADER_READ, .stages = NRI_STAGE_COMPUTE | NRI_STAGE_FRAGMENT | NRI_STAGE_RAY_TRACING }
                    };
                    cmd.resourceBarriers(std::span(&toSrv, 1), {});
                }
                cmd.executionBarrier();
            });

        uniformData.cloudShadowTextureIndex = map->GetDescriptorIndexSlot();
        uniformData.cloudShadowExtentKm = ExtentKm;
        // The lookup (shaderIO.h cloud_shadow) slides a point down to the ground along the light by its height, which it knows relative
        // to the render origin: the origin's own height is that much further along, the same for every point.
        const float originHeightKm = static_cast<float>(m_renderOrigin.y) * kmPerUnit;
        uniformData.cloudShadowCenterKm = centerKm + glm::vec2(m_shadowMaskLightDirection.x, m_shadowMaskLightDirection.z) *
                                                     (originHeightKm / std::max(m_shadowMaskLightDirection.y, 0.02f)); // (the shader's clamp)
    }

    // The camera's aerial perspective volume for this frame (the camera moves every frame; 32 x 32 columns of 64 samples,
    // a few microseconds), declared in the graph so deferred lighting's read is ordered after it. Invalid without a sky.
    RGTexture Renderer::addAerialPerspectivePass()
    {
        // (Aerial Perspective 0: no haze on the scene, a closed building -- nothing to compute, and the lighting leaves its lookup out)
        if (!m_proceduralSkyActive || !m_skyAerialPerspective || !m_skyAerialPerspectivePipeline || m_proceduralSky.AerialPerspectiveScale <= 0.0f)
            return {};

        const SkyAtmosphereSettings& settings = m_proceduralSky;
        shaderio::PushConstantAerialPerspective push{};
        push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
        push.outputStorageIndex = m_skyStorageSlots.back();
        push.transmittanceTextureIndex = m_skyTransmittanceLut->GetDescriptorIndexSlot();
        push.multiScatteringTextureIndex = m_skyMultiScatteringLut->GetDescriptorIndexSlot();
        const float sunLength = glm::length(settings.SunDirection);
        push.sunDirection = sunLength > 1e-6f ? settings.SunDirection / sunLength : glm::vec3(0.0f, 1.0f, 0.0f);
        push.sunIlluminance = glm::max(settings.SunIlluminance, glm::vec3(0.0f));
        push.rayleighScale = glm::max(settings.RayleighScale, 0.0f);
        push.mieScale = glm::max(settings.MieScale, 0.0f);
        push.ozoneScale = glm::max(settings.OzoneScale, 0.0f);
        push.mieAnisotropy = glm::clamp(settings.MieAnisotropy, 0.0f, 0.99f);
        push.kmPerWorldUnit = WorldUnits::ToMeters(1.0f) / 1000.0f;
        // The world origin's altitude, and the render origin's height above it (the camera is relative to the render origin).
        push.altitudeKm = glm::clamp(settings.AltitudeKm, 0.0f, 99.0f) + static_cast<float>(m_renderOrigin.y) * push.kmPerWorldUnit;
        const float moonLength = glm::length(settings.MoonDirection);
        push.moonDirection = moonLength > 1e-6f ? settings.MoonDirection / moonLength : glm::vec3(0.0f, -1.0f, 0.0f);
        push.moonIlluminance = glm::max(settings.MoonIlluminance, glm::vec3(0.0f));

        const RGTexture volume = m_renderGraph.ImportTexture("Aerial Perspective", m_skyAerialPerspective->GetHandle());
        nri::Pipeline* pipeline = &m_skyAerialPerspectivePipeline;
        m_renderGraph.AddPass("Aerial Perspective", RGPassFlags::None,
            [&](RGBuilder& builder)
            {
                builder.Write(volume, RGTextureAccess::StorageWrite);
            },
            [push, pipeline](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
                cmd.pushData(&push, sizeof(push));
                cmd.dispatch((shaderio::AerialPerspectiveSize + 7) / 8, (shaderio::AerialPerspectiveSize + 7) / 8, 1);
            });
        return volume;
    }

    template <typename T>
    void Renderer::UploadBufferSlice(nri::Buffer& dstBuffer, const T* data, uint32_t elementOffset, uint32_t elementCount)
    {
        if (elementCount == 0) return;

        const uint64_t bytes = sizeof(T) * uint64_t(elementCount);
        const StagingSpan staging = m_uploads.ReserveStaging(bytes);
        memcpy(staging.data, data, bytes);
        m_uploads.CopyToBuffer(staging, 0, bytes, dstBuffer, sizeof(T) * uint64_t(elementOffset));
        m_uploads.Commit(staging, true);
    }

    void Renderer::initGeometryBuffers()
    {
        constexpr uint32_t INITIAL_VERTICES = 100'000;
        constexpr uint32_t INITIAL_DRAWS = 50'000;
        constexpr uint32_t INITIAL_VERTS = 500'000;
        constexpr uint32_t INITIAL_TRIS = 1'500'000;

        // With sparse buffers (decision D5) each stream reserves its element space as address space and binds memory to the pages
        // its ranges touch; without them it starts at the size a page used to have and grows by copying itself. The ceiling is the
        // element space its allocator hands offsets out of, so it is set well above what a scene is expected to need.
        constexpr uint32_t MAX_ELEMENTS = 1u << 28;
        m_vertexStream.Init(m_device, sizeof(shaderio::PackedVertex), INITIAL_VERTICES, MAX_ELEMENTS);
        m_skinStream.Init(m_device, sizeof(shaderio::SkinVertex), INITIAL_VERTICES, MAX_ELEMENTS);
        m_colorStream.Init(m_device, sizeof(uint32_t), INITIAL_VERTICES, MAX_ELEMENTS);
        m_morphRangeStream.Init(m_device, sizeof(shaderio::GpuMorphRange), INITIAL_VERTICES, MAX_ELEMENTS);
        m_morphDeltaStream.Init(m_device, sizeof(shaderio::GpuMorphDelta), INITIAL_VERTICES, MAX_ELEMENTS);
        m_meshletDrawStream.Init(m_device, sizeof(shaderio::MeshletDraw), INITIAL_DRAWS, MAX_ELEMENTS);
        m_meshletBoundsStream.Init(m_device, sizeof(shaderio::MeshletBounds), INITIAL_DRAWS, MAX_ELEMENTS);
        m_meshletVertexStream.Init(m_device, sizeof(uint32_t), INITIAL_VERTS, MAX_ELEMENTS);
        m_meshletTriangleStream.Init(m_device, sizeof(uint8_t), INITIAL_TRIS, MAX_ELEMENTS);
        m_rtIndexStream.Init(m_device, sizeof(uint32_t), INITIAL_TRIS, MAX_ELEMENTS, NRI_BUFFER_USAGE_INDEX);
        m_geometryPageStream.Init(m_device, sizeof(shaderio::GpuGeometryPage), 4096, MAX_ELEMENTS);
    }

    void Renderer::SetGeometryStreamingLand(bool streaming)
    {
        if (!s_Instance)
            return;
        constexpr uint64_t Megabyte = 1024ull * 1024ull;
        Renderer& renderer = *s_Instance;
        renderer.m_vertexStream.SetIdleBytes(streaming ? 48 * Megabyte : 0);
        for (GeometryArena* stream : { &renderer.m_colorStream, &renderer.m_meshletVertexStream, &renderer.m_meshletTriangleStream,
                                       &renderer.m_meshletBoundsStream, &renderer.m_meshletDrawStream })
            stream->SetIdleBytes(streaming ? 8 * Megabyte : 0);
    }

    GeometryRange Renderer::allocateGeometry(GeometryArena& stream, uint32_t count)
    {
        nri::Buffer grownFrom;
        const GeometryRange range = stream.Allocate(count, grownFrom);
        if (grownFrom)
            handleStreamGrowth(stream, std::move(grownFrom));
        return range;
    }

    void Renderer::handleStreamGrowth(GeometryArena& stream, nri::Buffer grownFrom)
    {
        // The stream grew (only without sparse buffers): its content moves to the larger buffer unchanged (offsets stay valid, the
        // address changes).
        {
            // Geometry streaming (§5.7.2) also writes three streams from the graphics queue: the draw records and page table (page
            // activation) and the RT indices (ClusterIndices.slang). The copy below runs on the transfer queue, unordered with frames
            // still on the GPU: a write such a frame makes to the old buffer after the copy ran was lost in the new one (a streamed
            // mesh's BLAS built from indices its hit shaders then read as stale: wrong UVs, surfaces gone in the path tracer). Those
            // frames finish first; growth doubles a stream, so this happens a few times while a scene loads.
            const bool graphicsWritten = &stream == &m_meshletDrawStream || &stream == &m_geometryPageStream || &stream == &m_rtIndexStream;
            if (graphicsWritten && m_geometryStreamer.GetStats().Meshes > 0)
            {
                NOX_PROFILE_SCOPE("Geometry Stream Growth Wait");
                m_device.waitIdle();
            }

            // Ordered after every write already queued to the old buffer and before the new range's writes (same transfer
            // submission). Frames in flight keep reading the old buffer, and the next frame to be submitted waits for
            // this copy, which reads it too: one frame longer than a release made during recording, as a load grows
            // the stream before that frame starts (and counts down) -- without it the buffer died under the copy.
            m_uploads.CopyBuffer(grownFrom, stream.GetBuffer(), grownFrom.getSize());

            {
                std::scoped_lock lock(m_deferredReleasesMutex);
                m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT + 1, std::move(grownFrom) });
            }
        }
    }

    namespace
    {
        // Where each stream's data sits in a submesh's staging (16-byte aligned blocks, in stream order).
        struct MeshStagingLayout
        {
            uint64_t vertices = 0;
            uint64_t draws = 0;
            uint64_t bounds = 0;
            uint64_t meshletVertices = 0;
            uint64_t meshletTriangles = 0;
            uint64_t rtIndices = 0;
            uint64_t skin = 0;
            uint64_t colors = 0;
            uint64_t morphRanges = 0;
            uint64_t morphDeltas = 0;
            uint64_t size = 0;
        };

        MeshStagingLayout meshStagingLayout(uint64_t vertices, uint64_t draws, uint64_t meshletVertices, uint64_t meshletTriangles, uint64_t rtIndices,
                                            bool skin, bool colors, bool morphs, uint64_t morphDeltas)
        {
            MeshStagingLayout layout;
            uint64_t cursor = 0;
            auto place = [&cursor](uint64_t bytes)
            {
                const uint64_t offset = cursor;
                cursor = (cursor + bytes + 15) / 16 * 16;
                return offset;
            };
            layout.vertices = place(sizeof(shaderio::PackedVertex) * vertices);
            layout.draws = place(sizeof(shaderio::MeshletDraw) * draws);
            layout.bounds = place(sizeof(shaderio::MeshletBounds) * draws);
            layout.meshletVertices = place(sizeof(uint32_t) * meshletVertices);
            layout.meshletTriangles = place(sizeof(uint8_t) * meshletTriangles);
            layout.rtIndices = place(sizeof(uint32_t) * rtIndices);
            layout.skin = place(skin ? sizeof(shaderio::SkinVertex) * vertices : 0);
            layout.colors = place(colors ? sizeof(uint32_t) * vertices : 0);
            layout.morphRanges = place(morphs ? sizeof(shaderio::GpuMorphRange) * vertices : 0);
            layout.morphDeltas = place(sizeof(shaderio::GpuMorphDelta) * morphDeltas);
            layout.size = cursor;
            return layout;
        }

        MeshStagingLayout meshStagingLayout(const MeshHandle& handle)
        {
            return meshStagingLayout(handle.vertices.count, handle.meshletDraws.count, handle.meshletVertices.count,
                                     handle.meshletTriangles.count, handle.rtIndices.count, handle.skin, handle.colors, handle.morphRanges,
                                     handle.morphDeltas.count);
        }
    }

    bool Renderer::IsMeshRayTraced(const MeshHandle& handle) const
    {
        return handle.gpuSceneMesh != GpuScene::InvalidSlot && m_gpuScene.GetMeshBlasAddress(handle.gpuSceneMesh) != 0;
    }

    void Renderer::AbandonMeshUpload(const MeshUpload& upload)
    {
        if (!s_Instance)
            return;
        if (upload.Staging.size > 0)
            s_Instance->AbandonUpload(upload.Staging);
        s_Instance->UnloadMeshGeometry(upload.Handle); // (the ranges, through the deferred releases)
    }

    MeshHandle Renderer::UploadMeshGeometry(const MeshData& data, bool isOpaque)
    {
        MeshUpload upload = *BeginMeshUpload(data, isOpaque, true);
        WriteMeshUpload(data, upload);
        EndMeshUpload(upload, true);
        return PublishMesh(upload);
    }

    std::optional<MeshUpload> Renderer::BeginMeshUpload(const MeshData& data, bool isOpaque, bool wait)
    {
        NOX_PROFILE_SCOPE("Begin Mesh Upload");
        const uint32_t vertCount = static_cast<uint32_t>(data.Vertices.size());
        const uint32_t drawCount = static_cast<uint32_t>(data.Draws.size());
        const uint32_t meshVertCount = static_cast<uint32_t>(data.MeshletVertices.size());
        const uint32_t meshTriCount = static_cast<uint32_t>(data.MeshletTriangles.size());
        // The flat triangle list rebuilt from the meshlets: BLAS build input and hit shading. Streamed geometry: the finest clusters
        // of its root pages (the leaf cut, rebuilt as pages stream in, GeometryStreamer).
        const bool streamed = data.IsStreamed();
        uint32_t rtIndexCount = 0;
        if (vertCount > 0)
        {
            for (size_t index = 0; index < data.Draws.size(); ++index)
            {
                if (rtCluster(data, index))
                    rtIndexCount += data.Draws[index].triangleCount * 3;
            }
        }

        MeshUpload upload;
        upload.IsOpaque = isOpaque;
        upload.FastBuildBlas = data.FastBuildBlas;
        if (!data.Pages.empty() || data.Distant)
        {
            // Paged geometry carries the bounds of all its vertices (the arrays may hold only the root pages).
            upload.Handle.boundsMin = data.BoundsMin;
            upload.Handle.boundsMax = data.BoundsMax;
            upload.Handle.hasBounds = true;
        }
        else if (!data.Vertices.empty())
        {
            glm::vec3 lowest(FLT_MAX), highest(-FLT_MAX);
            for (const shaderio::Vertex& vertex : data.Vertices)
            {
                const glm::vec3 position(vertex.pos.x, vertex.pos.y, vertex.pos.z);
                lowest = glm::min(lowest, position);
                highest = glm::max(highest, position);
            }
            upload.Handle.boundsMin = lowest;
            upload.Handle.boundsMax = highest;
            upload.Handle.hasBounds = true;
        }
        // Skinned (bone weights, never paged): its influences go to the skin stream at its vertices' range.
        const bool skin = data.Pages.empty() && !data.Distant && VertexPacking::HasSkin(data.Vertices);
        // Morph targets (one-level geometry only): per vertex a range of its non-zero deltas over all targets (MeshData keeps them dense).
        const bool morphs = !data.Morphs.empty() && data.Pages.empty();
        uint32_t morphDeltaCount = 0;
        if (morphs)
        {
            for (const MorphTarget& morph : data.Morphs)
                for (uint32_t vertex = 0; vertex < vertCount && vertex < morph.Positions.size(); ++vertex)
                    morphDeltaCount += (morph.Positions[vertex] != glm::vec3(0.0f) || morph.Normals[vertex] != glm::vec3(0.0f)) ? 1u : 0u;
        }
        const MeshStagingLayout layout = meshStagingLayout(vertCount, drawCount, meshVertCount, meshTriCount, rtIndexCount, skin, data.VertexColors,
                                                           morphs, morphDeltaCount);
        if (layout.size > 0)
        {
            std::optional<StagingSpan> staging = wait ? m_uploads.ReserveStaging(layout.size) : m_uploads.TryReserveStaging(layout.size);
            if (!staging)
                return std::nullopt;
            upload.Staging = *staging;
        }

        // One range per stream (a stream grows first when the allocation no longer fits)
        upload.Handle.vertices = allocateGeometry(m_vertexStream, vertCount);
        upload.Handle.meshletDraws = allocateGeometry(m_meshletDrawStream, drawCount);
        upload.Handle.meshletBounds = allocateGeometry(m_meshletBoundsStream, drawCount);
        upload.Handle.meshletVertices = allocateGeometry(m_meshletVertexStream, meshVertCount);
        upload.Handle.meshletTriangles = allocateGeometry(m_meshletTriangleStream, meshTriCount);
        upload.Handle.rtIndices = allocateGeometry(m_rtIndexStream, rtIndexCount);
        if (skin && upload.Handle.vertices.IsValid())
        {
            nri::Buffer grownFrom;
            upload.Handle.skin = m_skinStream.Reserve(upload.Handle.vertices.offset, upload.Handle.vertices.count, grownFrom);
            if (grownFrom)
                handleStreamGrowth(m_skinStream, std::move(grownFrom));
            if (!upload.Handle.skin)
                NOX_CORE_ERROR("Renderer: no room for the bone influences of {} ({} vertices)", data.Name, vertCount);
        }
        // Vertex colors go to the color stream at its vertices' range (a streamed mesh: its root pages'; the others reserve as they load).
        if (data.VertexColors && upload.Handle.vertices.IsValid())
        {
            nri::Buffer grownFrom;
            upload.Handle.colors = m_colorStream.Reserve(upload.Handle.vertices.offset, upload.Handle.vertices.count, grownFrom);
            upload.Handle.colorOcclusion = data.VertexColorOcclusion;
            if (grownFrom)
                handleStreamGrowth(m_colorStream, std::move(grownFrom));
            if (!upload.Handle.colors)
                NOX_CORE_ERROR("Renderer: no room for the vertex colors of {} ({} vertices)", data.Name, vertCount);
        }
        if (morphs && upload.Handle.vertices.IsValid())
        {
            nri::Buffer grownFrom;
            upload.Handle.morphRanges = m_morphRangeStream.Reserve(upload.Handle.vertices.offset, upload.Handle.vertices.count, grownFrom);
            if (grownFrom)
                handleStreamGrowth(m_morphRangeStream, std::move(grownFrom));
            upload.Handle.morphDeltas = allocateGeometry(m_morphDeltaStream, morphDeltaCount);
            if (upload.Handle.morphRanges && (morphDeltaCount == 0 || upload.Handle.morphDeltas.IsValid()))
            {
                auto info = std::make_shared<MorphTargetInfo>();
                for (const MorphTarget& morph : data.Morphs)
                {
                    info->Names.push_back(morph.Name);
                    info->DefaultWeights.push_back(morph.DefaultWeight);
                }
                upload.Handle.morphs = std::move(info);
            }
            else
            {
                NOX_CORE_ERROR("Renderer: no room for the morph targets of {} ({} deltas)", data.Name, morphDeltaCount);
            }
        }
        if (streamed)
        {
            upload.Handle.geometryPages = allocateGeometry(m_geometryPageStream, static_cast<uint32_t>(data.Pages.size()));
            auto source = std::make_shared<StreamedMeshSource>();
            source->File = data.StreamedFrom;
            source->Pages = data.Pages;
            source->Dependencies = data.PageDependencies;
            source->Draws = data.Draws;
            source->RefinedPages.reserve(data.Bounds.size());
            for (const shaderio::MeshletBounds& bounds : data.Bounds)
                source->RefinedPages.push_back(bounds.refinedPage);
            source->RootPageCount = data.RootPageCount;
            upload.Streaming = std::move(source);
        }
        return upload;
    }

    bool Renderer::rtCluster(const MeshData& data, size_t cluster)
    {
        if (data.Distant && !data.DistantRayTraced)
            return false;
        // Streamed: resident (a root page) and nothing finer resident. Otherwise the original clusters: the other LOD levels cover the
        // same surface.
        if (data.IsStreamed())
        {
            const MeshPage& lastRoot = data.Pages[data.RootPageCount - 1];
            const uint32_t refined = data.Bounds[cluster].refinedPage;
            return cluster < lastRoot.FirstCluster + lastRoot.ClusterCount && (refined == shaderio::ClusterNoPage || refined >= data.RootPageCount);
        }
        return data.Bounds[cluster].lodLevel == 0;
    }

    void Renderer::WriteMeshUpload(const MeshData& data, MeshUpload& upload)
    {
        const MeshHandle& handle = upload.Handle;
        const MeshStagingLayout layout = meshStagingLayout(handle);
        uint8_t* staging = upload.Staging.data;

        // Staging memory is written front to back and never read (it may be write-combined). Exactly the ranges'
        // counts: a block holds no more, and the bounds are one per draw.
        // Packed as the stream holds them (§5.8.2), and a skinned mesh's bone influences beside.
        {
            auto* packed = reinterpret_cast<shaderio::PackedVertex*>(staging + layout.vertices);
            for (uint32_t index = 0; index < handle.vertices.count; ++index)
                packed[index] = VertexPacking::Pack(data.Vertices[index]);
            if (handle.skin)
            {
                auto* skin = reinterpret_cast<shaderio::SkinVertex*>(staging + layout.skin);
                for (uint32_t index = 0; index < handle.vertices.count; ++index)
                    skin[index] = VertexPacking::PackSkin(data.Vertices[index]);
            }
            if (handle.colors)
            {
                auto* colors = reinterpret_cast<uint32_t*>(staging + layout.colors);
                for (uint32_t index = 0; index < handle.vertices.count; ++index)
                    colors[index] = VertexPacking::PackColor(data.Vertices[index].color);
            }
            if (handle.morphRanges)
            {
                // Vertex by vertex, its deltas over the targets (the stream's range of a vertex is one run, read by compute skinning).
                auto* ranges = reinterpret_cast<shaderio::GpuMorphRange*>(staging + layout.morphRanges);
                auto* deltas = reinterpret_cast<shaderio::GpuMorphDelta*>(staging + layout.morphDeltas);
                uint32_t written = 0;
                for (uint32_t vertex = 0; vertex < handle.vertices.count; ++vertex)
                {
                    shaderio::GpuMorphRange range{ handle.morphDeltas.offset + written, 0 };
                    for (uint32_t target = 0; target < data.Morphs.size() && handle.morphs; ++target)
                    {
                        const MorphTarget& morph = data.Morphs[target];
                        if (vertex >= morph.Positions.size() || (morph.Positions[vertex] == glm::vec3(0.0f) && morph.Normals[vertex] == glm::vec3(0.0f)))
                            continue;
                        shaderio::GpuMorphDelta delta{};
                        delta.target = target;
                        delta.position = morph.Positions[vertex];
                        delta.normal = morph.Normals[vertex];
                        memcpy(&deltas[written++], &delta, sizeof(delta));
                        ++range.count;
                    }
                    memcpy(&ranges[vertex], &range, sizeof(range));
                }
            }
        }
        // Streamed geometry: only its root pages' clusters have data yet (they come first); the others' records are written as their
        // pages arrive, and are never read before (their pages are not resident).
        const bool streamed = data.IsStreamed();
        const size_t clustersWithData = streamed ? data.Pages[data.RootPageCount - 1].FirstCluster + data.Pages[data.RootPageCount - 1].ClusterCount
                                                 : handle.meshletDraws.count;
        for (size_t index = 0; index < handle.meshletDraws.count; ++index)
        {
            // Meshlet offsets become stream offsets.
            shaderio::MeshletDraw draw{};
            if (index < clustersWithData)
            {
                draw = data.Draws[index];
                draw.vertexOffset += handle.meshletVertices.offset;
                draw.triangleOffset += handle.meshletTriangles.offset;
                draw.globalVertexOffset += handle.vertices.offset;
            }
            memcpy(staging + layout.draws + index * sizeof(draw), &draw, sizeof(draw));
        }
        memcpy(staging + layout.bounds, data.Bounds.data(), sizeof(shaderio::MeshletBounds) * std::min<size_t>(data.Bounds.size(), handle.meshletBounds.count));
        memcpy(staging + layout.meshletVertices, data.MeshletVertices.data(), sizeof(uint32_t) * handle.meshletVertices.count);
        memcpy(staging + layout.meshletTriangles, data.MeshletTriangles.data(), handle.meshletTriangles.count);

        shaderio::GpuMesh& gpuMesh = upload.GpuMesh;
        gpuMesh = {};
        if (handle.rtIndices.IsValid())
        {
            // Streamed geometry's indices address the whole vertex stream (its pages lie anywhere in it); the others' their own range.
            const uint32_t vertexBase = streamed ? handle.vertices.offset : 0u;
            uint8_t* indices = staging + layout.rtIndices;
            for (size_t index = 0; index < data.Draws.size(); ++index)
            {
                if (!rtCluster(data, index))
                    continue;
                const shaderio::MeshletDraw& draw = data.Draws[index];
                for (uint32_t triangle = 0; triangle < draw.triangleCount; ++triangle)
                {
                    const uint32_t triBase = draw.triangleOffset + triangle * 3;
                    // A cluster indexes its page's vertex block (§5.7.2), which starts at globalVertexOffset.
                    const uint32_t corners[3] = {
                        vertexBase + draw.globalVertexOffset + data.MeshletVertices[draw.vertexOffset + data.MeshletTriangles[triBase + 0]],
                        vertexBase + draw.globalVertexOffset + data.MeshletVertices[draw.vertexOffset + data.MeshletTriangles[triBase + 1]],
                        vertexBase + draw.globalVertexOffset + data.MeshletVertices[draw.vertexOffset + data.MeshletTriangles[triBase + 2]]
                    };
                    memcpy(indices, corners, sizeof(corners));
                    indices += sizeof(corners);
                }
            }
        }

        // GPU scene mesh record: instances reference it by slot.
        gpuMesh.drawsOffset = handle.meshletDraws.offset;
        gpuMesh.boundsOffset = handle.meshletBounds.offset;
        // Streamed: the vertex stream from its start (the RT indices are absolute); the count bounds the indices of this BLAS.
        gpuMesh.verticesOffset = streamed ? 0u : handle.vertices.offset;
        gpuMesh.vertexCount = streamed ? handle.vertices.offset + handle.vertices.count : handle.vertices.count;
        gpuMesh.indicesOffset = handle.rtIndices.IsValid() ? handle.rtIndices.offset : shaderio::NoGeometryRange;
        gpuMesh.meshletCount = handle.meshletDraws.count;
        gpuMesh.triangleCount = (data.Distant ? handle.meshletTriangles.count : handle.rtIndices.count) / 3;
        gpuMesh.pageOffset = streamed ? handle.geometryPages.offset : shaderio::NoGeometryRange;
        gpuMesh.pageCount = streamed ? static_cast<uint32_t>(data.Pages.size()) : 0u;
        // A streamed mesh has colors in every page when it has them at all (its root pages' range may have failed alone: then none).
        gpuMesh.flags = handle.colors ? shaderio::GpuMeshVertexColors | (handle.colorOcclusion ? shaderio::GpuMeshVertexOcclusion : 0u) : 0u;
        if (data.Distant)
            gpuMesh.flags |= shaderio::GpuMeshDistant;

        // Local bounds of the (bind pose) vertices; paged geometry has them from its cook (its arrays may hold only the root pages).
        glm::vec3 boundsMin(std::numeric_limits<float>::max());
        glm::vec3 boundsMax(std::numeric_limits<float>::lowest());
        float radius = 0.0f;
        if (!data.Pages.empty())
        {
            boundsMin = data.BoundsMin;
            boundsMax = data.BoundsMax;
            radius = glm::length(boundsMax - boundsMin) * 0.5f;
        }
        else
        {
            for (const shaderio::Vertex& vertex : data.Vertices)
            {
                boundsMin = glm::min(boundsMin, vertex.pos);
                boundsMax = glm::max(boundsMax, vertex.pos);
            }
            const glm::vec3 boxCenter = (boundsMin + boundsMax) * 0.5f;
            for (const shaderio::Vertex& vertex : data.Vertices)
                radius = std::max(radius, glm::distance(boxCenter, vertex.pos));
        }
        const glm::vec3 center = (boundsMin + boundsMax) * 0.5f;
        gpuMesh.boundsSphere = glm::vec4(center, radius);
        if (handle.skin && !streamed) // (streamed: only its root pages' vertices are here)
            upload.PosedBounds = std::make_shared<const SkinBounds>(SkinBounds::Build(data.Vertices, data.Morphs));
        gpuMesh.boundsMin = boundsMin;
        gpuMesh.boundsMax = boundsMax;
    }

    uint64_t Renderer::EndMeshUpload(const MeshUpload& upload, bool nextFrameReads)
    {
        if (upload.Staging.size == 0)
            return 0;

        // Into each stream's current buffer: it may have grown since the ranges were allocated.
        const MeshHandle& handle = upload.Handle;
        const MeshStagingLayout layout = meshStagingLayout(handle);
        auto copy = [&](GeometryArena& stream, const GeometryRange& range, uint64_t elementSize, uint64_t stagingOffset)
        {
            if (range.count > 0)
                m_uploads.CopyToBuffer(upload.Staging, stagingOffset, elementSize * range.count, stream.GetBuffer(), elementSize * range.offset);
        };
        copy(m_vertexStream, handle.vertices, sizeof(shaderio::PackedVertex), layout.vertices);
        if (handle.skin)
            copy(m_skinStream, handle.vertices, sizeof(shaderio::SkinVertex), layout.skin);
        if (handle.colors)
            copy(m_colorStream, handle.vertices, sizeof(uint32_t), layout.colors);
        if (handle.morphRanges)
            copy(m_morphRangeStream, handle.vertices, sizeof(shaderio::GpuMorphRange), layout.morphRanges);
        copy(m_morphDeltaStream, handle.morphDeltas, sizeof(shaderio::GpuMorphDelta), layout.morphDeltas);
        copy(m_meshletDrawStream, handle.meshletDraws, sizeof(shaderio::MeshletDraw), layout.draws);
        copy(m_meshletBoundsStream, handle.meshletBounds, sizeof(shaderio::MeshletBounds), layout.bounds);
        copy(m_meshletVertexStream, handle.meshletVertices, sizeof(uint32_t), layout.meshletVertices);
        copy(m_meshletTriangleStream, handle.meshletTriangles, sizeof(uint8_t), layout.meshletTriangles);
        copy(m_rtIndexStream, handle.rtIndices, sizeof(uint32_t), layout.rtIndices);
        return m_uploads.Commit(upload.Staging, nextFrameReads);
    }

    MeshHandle Renderer::PublishMesh(const MeshUpload& upload)
    {
        NOX_PROFILE_SCOPE("Publish Mesh");
        MeshHandle handle = upload.Handle;
        if (!handle.IsValid())
            return handle;

        // While nothing can be traced no BLAS: made as an evicted one is, once the mesh is traced (manageBlasResidency).
        const bool blasNow = m_rayTracingReady && m_rayTracingAllowed;
        if (handle.rtIndices.IsValid() && m_rayTracingSupported && !blasNow)
        {
            if (!m_freeBLASIds.empty())
            {
                handle.blasId = m_freeBLASIds.back();
                m_freeBLASIds.pop_back();
                m_meshBLASes[handle.blasId] = {};
            }
            else
            {
                handle.blasId = static_cast<uint32_t>(m_meshBLASes.size());
                m_meshBLASes.emplace_back();
            }
        }
        else if (handle.rtIndices.IsValid() && blasNow)
        {
            // The BLAS object now, its build in a frame (addBLASBuildPass).
            const ASBuildDesc buildDesc = blasBuildDesc({ .vertices = handle.vertices, .indices = handle.rtIndices, .isOpaque = upload.IsOpaque,
                                                          .absolute = upload.Streaming != nullptr,
                                                          .maxVertex = handle.vertices.offset + handle.vertices.count - 1,
                                                          .fastBuild = upload.FastBuildBlas });
            const NriAccelerationStructureBuildDesc buildDescC = buildDesc.toNri();
            const nri::AccelerationStructureBuildSizes buildSizes = nriGetAccelerationStructureBuildSizes(m_device.handle(), &buildDescC);

            nri::Buffer asBuffer = m_device.createBuffer(nri::BufferDesc{
                .size = buildSizes.accelerationStructureSize,
                .usage = NRI_BUFFER_USAGE_ACCELERATION_STRUCTURE
            });
            const NriAccelerationStructureDesc asDesc{
                .type = NRI_ACCELERATION_STRUCTURE_BOTTOM_LEVEL,
                .storageBuffer = asBuffer.handle(),
                .bufferOffset = 0,
                .size = buildSizes.accelerationStructureSize
            };
            NriAccelerationStructure rawBlas = nullptr;
            nri::checkResult(nriCreateAccelerationStructure(m_device.handle(), &asDesc, &rawBlas), "nriCreateAccelerationStructure");
            nri::AccelerationStructure blas(rawBlas);

            // Reusing ids released by unloaded meshes
            MeshBLAS meshBLAS{
                .storageBuffer = std::move(asBuffer),
                .as = std::move(blas),
                .serial = ++m_blasSerial
            };
            if (!m_freeBLASIds.empty())
            {
                handle.blasId = m_freeBLASIds.back();
                m_freeBLASIds.pop_back();
                m_meshBLASes[handle.blasId] = std::move(meshBLAS);
            }
            else
            {
                handle.blasId = static_cast<uint32_t>(m_meshBLASes.size());
                m_meshBLASes.push_back(std::move(meshBLAS));
            }
        }

        // Not ray traced until its BLAS is built in a frame (SetMeshBlas).
        handle.gpuSceneMesh = m_gpuScene.AddMesh(upload.GpuMesh, 0, upload.PosedBounds);
        if (upload.Streaming)
            handle.streamingId = m_geometryStreamer.Register(handle, upload.Streaming, handle.geometryPages.offset, upload.IsOpaque);
        if (handle.blasId != UINT32_MAX)
        {
            if (blasNow)
                m_blasBuilds.push_back({ .blasId = handle.blasId, .meshSlot = handle.gpuSceneMesh, .vertices = handle.vertices, .indices = handle.rtIndices,
                                     .isOpaque = upload.IsOpaque, .absolute = upload.Streaming != nullptr,
                                     .maxVertex = handle.vertices.offset + handle.vertices.count - 1, .fastBuild = upload.FastBuildBlas });
            if (m_blasSources.size() <= handle.blasId)
                m_blasSources.resize(handle.blasId + 1);
            m_blasSources[handle.blasId] = { handle.gpuSceneMesh, handle.vertices, handle.rtIndices, upload.IsOpaque, true, !blasNow, handle.streamingId,
                                             upload.FastBuildBlas };
            m_evictedBlasCount += blasNow ? 0 : 1;
        }
        return handle;
    }

    void Renderer::deferAssetRelease(Ref<Asset> asset)
    {
        std::scoped_lock lock(m_deferredReleasesMutex);
        m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(asset) });
    }

    void Renderer::deferTextureRelease(Ref<Texture2D> texture)
    {
        if (!texture)
            return;
        const uint32_t slot = texture->GetDescriptorIndexSlot();
        std::scoped_lock lock(m_deferredReleasesMutex);
        if (slot != ~0u)
            m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, DeferredTextureSlot{ slot, std::move(texture) } });
        else
            m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, Ref<Asset>(std::move(texture)) });
    }

    ASBuildDesc Renderer::blasBuildDesc(const BlasBuild& build) const
    {
        return ASBuildDesc{
            .type = NRI_ACCELERATION_STRUCTURE_BOTTOM_LEVEL,
            .flags = build.fastBuild ? static_cast<uint32_t>(NRI_AS_BUILD_PREFER_FAST_BUILD)
                                     : static_cast<uint32_t>(NRI_AS_BUILD_PREFER_FAST_TRACE | NRI_AS_BUILD_ALLOW_COMPACTION),
            .triangles = {
                nri::AccelerationStructureTrianglesDesc{
                    // Streamed geometry's indices address the whole stream (its pages lie anywhere in it).
                    .vertexBufferAddress = m_vertexStream.GetDeviceAddress() + (build.absolute ? 0 : sizeof(shaderio::PackedVertex) * uint64_t(build.vertices.offset)),
                    .vertexStride = sizeof(shaderio::PackedVertex),
                    .maxVertex = build.absolute ? build.maxVertex : build.vertices.count - 1,
                    .indexBufferAddress = m_rtIndexStream.GetDeviceAddress() + sizeof(uint32_t) * uint64_t(build.indices.offset),
                    .primitiveCount = build.indices.count / 3,
                    .primitiveOffset = 0,
                    .firstVertex = 0,
                    .isOpaque = build.isOpaque
                }
            }
        };
    }

    void Renderer::UnloadMeshGeometry(const MeshHandle& handle)
    {
        if (!handle.IsValid()) return;

        std::erase_if(m_blasBuilds, [&](const BlasBuild& build) { return build.blasId == handle.blasId; });
        // No compaction may replace the BLAS any more: it stays (for the frames in flight) until its release, and a compaction applied
        // meanwhile would record a copy into a new structure the release then destroys under that copy
        // (VUID-vkDestroyAccelerationStructureKHR-accelerationStructure-02442). The serial no longer matches a size query or a
        // compaction measured before; the compactions not recorded yet go now (nothing references them).
        if (handle.blasId < m_meshBLASes.size())
            m_meshBLASes[handle.blasId].serial = 0;
        std::erase_if(m_blasCompactions, [&](const BlasCompaction& compaction) { return compaction.blasId == handle.blasId; });
        if (handle.blasId < m_blasSources.size())
        {
            m_evictedBlasCount -= m_blasSources[handle.blasId].evicted ? 1 : 0;
            m_blasSources[handle.blasId] = BlasSource{};
        }

        // Its streamed pages and BLAS index ranges go with the frames in flight (the handle's own ranges below).
        if (handle.streamingId != UINT32_MAX)
            m_geometryStreamer.Unregister(handle.streamingId);

        // Instances of this mesh stop drawing now; their entities register again (with the reloaded mesh).
        if (handle.gpuSceneMesh != GpuScene::InvalidSlot)
        {
            std::vector<uint32_t> deactivated;
            m_gpuScene.RemoveMesh(handle.gpuSceneMesh, deactivated);
            for (uint32_t instance : deactivated)
                m_invalidatedMeshEntities.push_back(m_gpuScene.GetInstanceEntity(instance));
        }

        // Defer returning the ranges so frames in flight finish reading them
        {
            std::scoped_lock lock(m_deferredReleasesMutex);
            m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, handle });
        }

    }

    void Renderer::updateBoneBuffer(uint32_t currentImage)
    {
        if (m_boneMatrices.empty())
            return;

        uint64_t requiredBoneSize = sizeof(glm::mat4) * m_boneMatrices.size();
        if (requiredBoneSize > m_BoneBufferCapacity)
        {
            m_BoneBufferCapacity = requiredBoneSize * 2;

            for (auto& oldBuffer : m_boneBuffers)
            {
                if (oldBuffer)
                {
                    {
                        std::scoped_lock lock(m_deferredReleasesMutex);
                        m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(oldBuffer) });
                    }
                }
            }

            createBoneBuffer(m_BoneBufferCapacity);
        }

        memcpy(m_boneBuffersMapped[currentImage], m_boneMatrices.data(), requiredBoneSize);
    }

    void Renderer::createMorphWeightBuffers(uint64_t size)
    {
        m_morphWeightBuffers.clear();
        m_morphWeightBuffersMapped.clear();
        for (uint32_t slot = 0; slot < MAX_FRAMES_IN_FLIGHT; ++slot)
        {
            nri::Buffer buffer = m_device.createBuffer(nri::BufferDesc{ .size = size, .usage = NRI_BUFFER_USAGE_UNIFORM });
            m_morphWeightBuffersMapped.push_back(buffer.map(0, size));
            m_morphWeightBuffers.push_back(std::move(buffer));
        }
    }

    void Renderer::updateMorphWeightBuffer(uint32_t currentImage)
    {
        if (m_morphWeights.empty())
            return;
        const uint64_t required = sizeof(float) * m_morphWeights.size();
        if (required > m_morphWeightBufferCapacity)
        {
            for (nri::Buffer& buffer : m_morphWeightBuffers)
            {
                std::scoped_lock lock(m_deferredReleasesMutex);
                m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(buffer) });
            }
            m_morphWeightBufferCapacity = required * 2;
            createMorphWeightBuffers(m_morphWeightBufferCapacity);
        }
        memcpy(m_morphWeightBuffersMapped[currentImage], m_morphWeights.data(), required);
    }

    void Renderer::createBoneBuffer(uint64_t size)
    {
        m_boneBuffers.clear();
        m_boneBuffersMapped.clear();

        // Reserve memory in vectors to prevent reallocation overhead
        m_boneBuffers.reserve(MAX_FRAMES_IN_FLIGHT);
        m_boneBuffersMapped.reserve(MAX_FRAMES_IN_FLIGHT);

        for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++)
        {
            nri::Buffer uboBuffer = m_device.createBuffer(nri::BufferDesc
                {
                    .size = size,
                    .usage = NRI_BUFFER_USAGE_UNIFORM
                });

            void* mappedMemory = uboBuffer.map(0, size);

            m_boneBuffers.emplace_back(std::move(uboBuffer));
            m_boneBuffersMapped.emplace_back(mappedMemory);
        }
    }

    void Renderer::createSkinningBuffers(uint64_t skinnedVertexSize, uint64_t workItemSize)
    {
        m_skinnedVertexBuffers.clear();
        m_skinningWorkItemBuffers.clear();
        m_skinningWorkItemBuffersMapped.clear();
        m_skinnedVertexBuffers.reserve(MAX_FRAMES_IN_FLIGHT);
        m_skinningWorkItemBuffers.reserve(MAX_FRAMES_IN_FLIGHT);
        m_skinningWorkItemBuffersMapped.reserve(MAX_FRAMES_IN_FLIGHT);

        for (uint32_t slot = 0; slot < MAX_FRAMES_IN_FLIGHT; ++slot)
        {
            m_skinnedVertexBuffers.emplace_back(m_device.createBuffer(nri::BufferDesc{
                .size = skinnedVertexSize,
                .usage = NRI_BUFFER_USAGE_STORAGE_STATIC
            }));

            nri::Buffer workItems = m_device.createBuffer(nri::BufferDesc{
                .size = workItemSize,
                .usage = NRI_BUFFER_USAGE_UNIFORM
            });
            m_skinningWorkItemBuffersMapped.push_back(workItems.map(0, workItemSize));
            m_skinningWorkItemBuffers.emplace_back(std::move(workItems));
        }
    }

    void Renderer::updateSkinningLayout(uint32_t currentImage)
    {
        // The skinned instances only, in slot order (the others keep NoSkinnedVertices: their default, set again when one stops being
        // skinned). Walking the whole draw list for them -- copied and sorted every frame -- cost 1.4 ms with 65k instances.
        // Every drawn bucket reads the deformed vertices (the visibility / G-buffer passes and the forward ones), and the ray tracing
        // builds the animated BLAS from them.
        const std::set<uint32_t>& skinned = m_gpuScene.GetSkinnedInstances();
        std::vector<SkinningLayoutEntry> layout;
        std::vector<shaderio::SkinningWorkItem> workItems;
        layout.reserve(skinned.size());
        workItems.reserve(skinned.size());

        uint32_t destinationVertexOffset = 0;
        for (uint32_t instanceSlot : skinned)
        {
            const shaderio::GpuInstance& instance = m_gpuScene.GetInstances().Get(instanceSlot);
            // Every drawn bucket: the forward passes read the deformed vertices too (Material_PBR_Mesh.slang), so morph targets show
            // on transparent and unlit surfaces as well.
            if (m_gpuScene.GetBucket(instanceSlot) == RenderBucket::Count) // (not drawn)
            {
                m_gpuScene.SetSkinnedVertexOffset(instanceSlot, shaderio::NoSkinnedVertices);
                continue;
            }

            const shaderio::GpuMesh& mesh = m_gpuScene.GetMeshes().Get(instance.meshIndex);
            if (mesh.vertexCount == 0 || mesh.verticesOffset == shaderio::NoGeometryRange)
            {
                m_gpuScene.SetSkinnedVertexOffset(instanceSlot, shaderio::NoSkinnedVertices);
                continue;
            }

            // Its morph weights: set this frame, else its targets' defaults.
            uint32_t morphWeightOffset = shaderio::NoMorphWeights;
            if (const MorphTargetInfo* morphs = m_gpuScene.GetInstanceMorphs(instanceSlot))
            {
                morphWeightOffset = m_gpuScene.GetMorphWeightOffset(instanceSlot);
                if (morphWeightOffset == shaderio::NoMorphWeights)
                {
                    morphWeightOffset = static_cast<uint32_t>(m_morphWeights.size());
                    m_morphWeights.insert(m_morphWeights.end(), morphs->DefaultWeights.begin(), morphs->DefaultWeights.end());
                }
            }

            layout.push_back({ instanceSlot, mesh.verticesOffset, destinationVertexOffset, mesh.vertexCount });
            for (uint32_t firstVertex = 0; firstVertex < mesh.vertexCount; firstVertex += shaderio::SKINNING_VERTICES_PER_WORK_ITEM)
            {
                const uint32_t vertexCount = std::min(shaderio::SKINNING_VERTICES_PER_WORK_ITEM, mesh.vertexCount - firstVertex);
                workItems.push_back({ mesh.verticesOffset + firstVertex, destinationVertexOffset + firstVertex,
                                      vertexCount, instance.boneMatrixOffset, morphWeightOffset });
            }
            m_gpuScene.SetSkinnedVertexOffset(instanceSlot, destinationVertexOffset);
            destinationVertexOffset += mesh.vertexCount;
        }

        const bool sameLayout = layout == m_skinningLayout;
        const uint64_t requiredVertexBytes = uint64_t(destinationVertexOffset) * sizeof(shaderio::SkinnedVertex);
        const uint64_t requiredWorkBytes = uint64_t(workItems.size()) * sizeof(shaderio::SkinningWorkItem);
        bool buffersRecreated = false;
        if (requiredVertexBytes > 0 &&
            (requiredVertexBytes > m_skinnedVertexBufferCapacity || requiredWorkBytes > m_skinningWorkItemBufferCapacity))
        {
            for (nri::Buffer& buffer : m_skinnedVertexBuffers)
            {
                if (buffer)
                {
                    std::scoped_lock lock(m_deferredReleasesMutex);
                    m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(buffer) });
                }
            }
            for (nri::Buffer& buffer : m_skinningWorkItemBuffers)
            {
                if (buffer)
                {
                    std::scoped_lock lock(m_deferredReleasesMutex);
                    m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(buffer) });
                }
            }

            m_skinnedVertexBufferCapacity = std::max<uint64_t>(requiredVertexBytes * 2, sizeof(shaderio::SkinnedVertex));
            m_skinningWorkItemBufferCapacity = std::max<uint64_t>(requiredWorkBytes * 2, sizeof(shaderio::SkinningWorkItem));
            createSkinningBuffers(m_skinnedVertexBufferCapacity, m_skinningWorkItemBufferCapacity);
            buffersRecreated = true;
        }

        const bool buffersReady = currentImage < m_skinnedVertexBuffers.size() && m_skinnedVertexBuffers[currentImage] &&
                                  currentImage < m_skinningWorkItemBuffers.size() && m_skinningWorkItemBuffers[currentImage];
        m_skinnedVertexHistoryValid = m_hasSkinnedVertexHistory && sameLayout && !buffersRecreated && buffersReady;

        m_skinningLayout = std::move(layout);
        m_skinningWorkItems = std::move(workItems);
        if (buffersReady && !m_skinningWorkItems.empty())
        {
            memcpy(m_skinningWorkItemBuffersMapped[currentImage], m_skinningWorkItems.data(), requiredWorkBytes);
            m_hasSkinnedVertexHistory = static_cast<bool>(m_computeSkinningPipeline);
        }
        else
        {
            m_hasSkinnedVertexHistory = false;
            m_skinnedVertexHistoryValid = false;
        }
    }

    bool Renderer::updateRayTracingOffsetLayout(uint32_t currentImage, bool skinningReady)
    {
        m_rayTracingOffsetLayout.clear();
        m_rayTracingOffsetWorkItems.clear();
        if (!m_rayTracingOffsetGraphPipeline)
            return false;
        m_gpuScene.GetVertexOffsetInstances(m_rayTracingOffsetSlots);
        uint32_t destinationVertexOffset = 0;
        for (uint32_t instanceSlot : m_rayTracingOffsetSlots)
        {
            const shaderio::GpuInstance& instance = m_gpuScene.GetInstances().Get(instanceSlot);
            const shaderio::GpuMesh& mesh = m_gpuScene.GetMeshes().Get(instance.meshIndex);
            if (mesh.vertexCount == 0 || mesh.verticesOffset == shaderio::NoGeometryRange || mesh.indicesOffset == shaderio::NoGeometryRange ||
                mesh.triangleCount == 0)
                continue;
            // A skinned (or morphed) instance moves from this frame's skinned vertices, as the raster passes move it.
            const uint32_t skinnedVertexOffset = skinningReady ? instance.skinnedVertexOffset : shaderio::NoSkinnedVertices;
            m_rayTracingOffsetLayout.push_back({ instanceSlot, destinationVertexOffset, mesh.vertexCount,
                                                 skinnedVertexOffset != shaderio::NoSkinnedVertices });
            for (uint32_t firstVertex = 0; firstVertex < mesh.vertexCount; firstVertex += shaderio::SKINNING_VERTICES_PER_WORK_ITEM)
            {
                m_rayTracingOffsetWorkItems.push_back({ instanceSlot, firstVertex,
                                                        std::min(shaderio::SKINNING_VERTICES_PER_WORK_ITEM, mesh.vertexCount - firstVertex),
                                                        destinationVertexOffset, skinnedVertexOffset });
            }
            destinationVertexOffset += mesh.vertexCount;
        }
        if (m_rayTracingOffsetWorkItems.empty())
            return false;

        const uint64_t vertexBytes = uint64_t(destinationVertexOffset) * sizeof(shaderio::SkinnedVertex);
        const uint64_t workBytes = uint64_t(m_rayTracingOffsetWorkItems.size()) * sizeof(shaderio::RayTracingOffsetWorkItem);
        if (vertexBytes > m_rayTracingOffsetVertexCapacity || workBytes > m_rayTracingOffsetWorkItemCapacity)
        {
            {
                std::scoped_lock lock(m_deferredReleasesMutex);
                for (nri::Buffer& buffer : m_rayTracingOffsetVertexBuffers)
                    if (buffer)
                        m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(buffer) });
                for (nri::Buffer& buffer : m_rayTracingOffsetWorkItemBuffers)
                    if (buffer)
                        m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(buffer) });
            }
            m_rayTracingOffsetVertexCapacity = std::max<uint64_t>(vertexBytes * 2, sizeof(shaderio::SkinnedVertex));
            m_rayTracingOffsetWorkItemCapacity = std::max<uint64_t>(workBytes * 2, sizeof(shaderio::RayTracingOffsetWorkItem));
            m_rayTracingOffsetVertexBuffers.clear();
            m_rayTracingOffsetWorkItemBuffers.clear();
            m_rayTracingOffsetWorkItemBuffersMapped.clear();
            for (uint32_t slot = 0; slot < MAX_FRAMES_IN_FLIGHT; ++slot)
            {
                // (read as BLAS build input as well: the skinned vertices' usage)
                m_rayTracingOffsetVertexBuffers.emplace_back(m_device.createBuffer(nri::BufferDesc{
                    .size = m_rayTracingOffsetVertexCapacity,
                    .usage = NRI_BUFFER_USAGE_STORAGE_STATIC
                }));
                nri::Buffer workItems = m_device.createBuffer(nri::BufferDesc{
                    .size = m_rayTracingOffsetWorkItemCapacity,
                    .usage = NRI_BUFFER_USAGE_UNIFORM
                });
                m_rayTracingOffsetWorkItemBuffersMapped.push_back(workItems.map(0, m_rayTracingOffsetWorkItemCapacity));
                m_rayTracingOffsetWorkItemBuffers.emplace_back(std::move(workItems));
            }
        }
        if (currentImage >= m_rayTracingOffsetWorkItemBuffers.size() || !m_rayTracingOffsetWorkItemBuffersMapped[currentImage])
        {
            m_rayTracingOffsetLayout.clear();
            m_rayTracingOffsetWorkItems.clear();
            return false;
        }
        memcpy(m_rayTracingOffsetWorkItemBuffersMapped[currentImage], m_rayTracingOffsetWorkItems.data(), workBytes);
        return true;
    }

    void Renderer::updateAnimatedBLAS(uint32_t currentImage)
    {
        m_animatedBLASUpdates.clear();
        m_rayTracingOffsetLayout.clear(); // (filled again below while ray tracing runs: no Ray Tracing Offset pass otherwise)
        m_rayTracingOffsetWorkItems.clear();

        const bool isPathTracing = m_pathTracingEnabled || m_debugMode == 18 || m_debugMode == 19;
        const bool isDDGI = m_rayTracingEnabled && (m_ddgiEnabled || m_debugMode == 16 || m_debugMode == 17);
        const bool isReSTIRGI = m_rayTracingEnabled && isReSTIRGIRequested();
        const bool isScreenProbeGI = m_rayTracingEnabled && m_diffuseGIMode == 3;
        const bool isHybridRT = m_rayTracingEnabled && (getRayTracedShadowsActive() || m_rayTracingReflections || m_rtaoEnabled);
        if (!isPathTracing && !isDDGI && !isReSTIRGI && !isScreenProbeGI && !isHybridRT)
            return;

        auto retire = [this](uint32_t instanceSlot, AnimatedBLAS& animated)
        {
            m_gpuScene.SetInstanceRayTracingGeometry(instanceSlot, 0, 0);
            if (animated.Resource.as || animated.Resource.storageBuffer)
            {
                std::scoped_lock lock(m_deferredReleasesMutex);
                m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(animated.Resource) });
            }
            animated = {};
        };

        const bool skinningReady = m_computeSkinningPipeline && currentImage < m_skinnedVertexBuffers.size() &&
                                   m_skinnedVertexBuffers[currentImage] && !m_skinningLayout.empty();
        // World Position Offset (material graph step 4c part 4): the instances a graph moves get their vertices moved for ray tracing
        // (the Ray Tracing Offset pass) and a BLAS of their own refit from them, as skinned instances do.
        const bool offsetsReady = updateRayTracingOffsetLayout(currentImage, skinningReady);
        if (!skinningReady && !offsetsReady)
        {
            for (uint32_t instanceSlot = 0; instanceSlot < m_animatedBLASes.size(); ++instanceSlot)
            {
                if (m_animatedBLASes[instanceSlot].Resource.as)
                    retire(instanceSlot, m_animatedBLASes[instanceSlot]);
            }
            return;
        }

        // Each deformed instance with the vertices its BLAS is built from (hardware GPU VA) and the shader BufferRef its hits read.
        struct DeformedInstance
        {
            uint32_t instanceSlot;
            uint64_t vertexAddress;
            uint64_t shaderVertexRef;
        };
        std::vector<DeformedInstance> deformed;
        deformed.reserve(m_skinningLayout.size() + m_rayTracingOffsetLayout.size());
        const uint32_t refOffsetShift = (m_device.getAPI() == NRI_GRAPHICS_API_D3D12 || m_device.getAPI() == NRI_GRAPHICS_API_METAL) ? 32u : 0u;
        const uint64_t offsetVertexBase = offsetsReady ? m_rayTracingOffsetVertexBuffers[currentImage].getDeviceAddress() : 0;
        const uint64_t offsetVertexRefBase = offsetsReady ? bufferReadRef(m_rayTracingOffsetVertexBuffers[currentImage]) : 0;
        auto offsetEntry = [&](uint32_t instanceSlot) -> std::pair<uint64_t, uint64_t>
        {
            const auto found = std::lower_bound(m_rayTracingOffsetLayout.begin(), m_rayTracingOffsetLayout.end(), instanceSlot,
                                                [](const RayTracingOffsetEntry& entry, uint32_t slot) { return entry.instanceSlot < slot; });
            if (offsetsReady && found != m_rayTracingOffsetLayout.end() && found->instanceSlot == instanceSlot)
            {
                const uint64_t byteOffset = uint64_t(found->destinationVertexOffset) * sizeof(shaderio::SkinnedVertex);
                return { offsetVertexBase + byteOffset, offsetVertexRefBase + (byteOffset << refOffsetShift) };
            }
            return { 0ull, 0ull };
        };
        if (skinningReady)
        {
            const uint64_t skinnedVertexBase = m_skinnedVertexBuffers[currentImage].getDeviceAddress();
            const uint64_t skinnedVertexRefBase = bufferReadRef(m_skinnedVertexBuffers[currentImage]);
            for (const SkinningLayoutEntry& layout : m_skinningLayout)
            {
                const auto [movedAddr, movedRef] = offsetEntry(layout.instanceSlot);
                const uint64_t byteOffset = uint64_t(layout.destinationVertexOffset) * sizeof(shaderio::SkinnedVertex);
                deformed.push_back({ layout.instanceSlot,
                                     movedAddr != 0 ? movedAddr : skinnedVertexBase + byteOffset,
                                     movedAddr != 0 ? movedRef : skinnedVertexRefBase + (byteOffset << refOffsetShift) });
            }
        }
        if (offsetsReady)
        {
            for (const RayTracingOffsetEntry& entry : m_rayTracingOffsetLayout)
            {
                if (!entry.skinned) // (a skinned one is above)
                {
                    const uint64_t byteOffset = uint64_t(entry.destinationVertexOffset) * sizeof(shaderio::SkinnedVertex);
                    deformed.push_back({ entry.instanceSlot,
                                         offsetVertexBase + byteOffset,
                                         offsetVertexRefBase + (byteOffset << refOffsetShift) });
                }
            }
        }

        uint32_t maximumInstanceSlot = 0;
        for (const DeformedInstance& entry : deformed)
            maximumInstanceSlot = std::max(maximumInstanceSlot, entry.instanceSlot);
        if (m_animatedBLASes.size() <= maximumInstanceSlot)
            m_animatedBLASes.resize(size_t(maximumInstanceSlot) + 1);
        for (AnimatedBLAS& animated : m_animatedBLASes)
            animated.active = false;

        const uint64_t indexBase = m_rtIndexStream.GetDeviceAddress();
        uint64_t requiredScratchSize = 0;

        for (const DeformedInstance& layout : deformed)
        {
            const shaderio::GpuInstance& instance = m_gpuScene.GetInstances().Get(layout.instanceSlot);
            const shaderio::GpuMesh& mesh = m_gpuScene.GetMeshes().Get(instance.meshIndex);
            if (mesh.vertexCount == 0 || mesh.indicesOffset == shaderio::NoGeometryRange || mesh.triangleCount == 0)
                continue;

            const shaderio::GpuMaterial& material = m_gpuScene.GetMaterials().Get(instance.materialIndex);
            const bool isOpaque = material.alphaMode == static_cast<uint32_t>(AlphaMode::Opaque);
            const uint64_t skinnedVertexAddress = layout.vertexAddress;
            ASBuildDesc buildDesc{
                .type = NRI_ACCELERATION_STRUCTURE_BOTTOM_LEVEL,
                .flags = NRI_AS_BUILD_ALLOW_UPDATE | NRI_AS_BUILD_PREFER_FAST_BUILD,
                .triangles = {
                    nri::AccelerationStructureTrianglesDesc{
                        .vertexBufferAddress = skinnedVertexAddress,
                        .vertexStride = sizeof(shaderio::SkinnedVertex),
                        .maxVertex = mesh.vertexCount - 1,
                        .indexBufferAddress = indexBase + uint64_t(mesh.indicesOffset) * sizeof(uint32_t),
                        .primitiveCount = mesh.triangleCount,
                        .primitiveOffset = 0,
                        .firstVertex = 0,
                        .isOpaque = isOpaque
                    }
                }
            };

            AnimatedBLAS& animated = m_animatedBLASes[layout.instanceSlot];
            const bool incompatible = !animated.Resource.as || animated.meshSlot != instance.meshIndex ||
                                      animated.vertexCount != mesh.vertexCount || animated.indexOffset != mesh.indicesOffset ||
                                      animated.triangleCount != mesh.triangleCount || animated.isOpaque != isOpaque;
            if (incompatible)
            {
                if (animated.Resource.as || animated.Resource.storageBuffer)
                    retire(layout.instanceSlot, animated);

                const NriAccelerationStructureBuildDesc buildDescC = buildDesc.toNri();
                const nri::AccelerationStructureBuildSizes sizes = nriGetAccelerationStructureBuildSizes(m_device.handle(), &buildDescC);
                nri::Buffer storage = m_device.createBuffer(nri::BufferDesc{
                    .size = sizes.accelerationStructureSize,
                    .usage = NRI_BUFFER_USAGE_ACCELERATION_STRUCTURE
                });
                const NriAccelerationStructureDesc asDesc{
                    .type = NRI_ACCELERATION_STRUCTURE_BOTTOM_LEVEL,
                    .storageBuffer = storage.handle(),
                    .bufferOffset = 0,
                    .size = sizes.accelerationStructureSize
                };
                NriAccelerationStructure rawAs = nullptr;
                nri::checkResult(nriCreateAccelerationStructure(m_device.handle(), &asDesc, &rawAs), "nriCreateAccelerationStructure");
                nri::AccelerationStructure accelerationStructure(rawAs);

                animated.Resource = {
                    .storageBuffer = std::move(storage),
                    .as = std::move(accelerationStructure),
                    .serial = ++m_blasSerial
                };
                animated.meshSlot = instance.meshIndex;
                animated.vertexCount = mesh.vertexCount;
                animated.indexOffset = mesh.indicesOffset;
                animated.triangleCount = mesh.triangleCount;
                animated.buildScratchSize = sizes.buildScratchSize;
                animated.updateScratchSize = sizes.updateScratchSize;
                animated.isOpaque = isOpaque;
                animated.built = false;
            }

            animated.active = true;
            m_gpuScene.SetInstanceRayTracingGeometry(layout.instanceSlot, animated.Resource.as.getDeviceAddress(), layout.shaderVertexRef);
            m_animatedBLASUpdates.push_back({ layout.instanceSlot, std::move(buildDesc), !animated.built });
            requiredScratchSize = std::max(requiredScratchSize,
                                           animated.built ? animated.updateScratchSize : animated.buildScratchSize);
        }

        for (uint32_t instanceSlot = 0; instanceSlot < m_animatedBLASes.size(); ++instanceSlot)
        {
            AnimatedBLAS& animated = m_animatedBLASes[instanceSlot];
            if (animated.Resource.as && !animated.active)
                retire(instanceSlot, animated);
        }

        if (requiredScratchSize > m_animatedBLASScratchCapacity)
        {
            if (m_animatedBLASScratch)
            {
                std::scoped_lock lock(m_deferredReleasesMutex);
                m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(m_animatedBLASScratch) });
            }
            m_animatedBLASScratch = m_device.createBuffer(nri::BufferDesc{
                .size = requiredScratchSize,
                .usage = NRI_BUFFER_USAGE_ACCELERATION_STRUCTURE_SCRATCH
            });
            m_animatedBLASScratchCapacity = requiredScratchSize;
        }
    }

    void Renderer::createUniformBuffers()
    {
        uint64_t bufferSize = sizeof(shaderio::UniformBufferObject);
        // Reserve memory in vectors to prevent reallocation overhead
        m_uniformBuffers.reserve(MAX_FRAMES_IN_FLIGHT);
        m_uniformBuffersMapped.reserve(MAX_FRAMES_IN_FLIGHT);

        for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++)
        {
            nri::Buffer uboBuffer = m_device.createBuffer(nri::BufferDesc
                {
                    .size = bufferSize,
                    .usage = NRI_BUFFER_USAGE_UNIFORM
                });

            void* mappedMemory = uboBuffer.map(0, bufferSize);

            m_uniformBuffers.emplace_back(std::move(uboBuffer));
            m_uniformBuffersMapped.emplace_back(mappedMemory);
        }
    }

    void Renderer::createDrawListBuffers(uint64_t bufferSize)
    {
        m_drawListBuffers.clear();
        for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++)
        {
            m_drawListBuffers.emplace_back(m_device.createBuffer(nri::BufferDesc{
                .size = bufferSize,
                .usage = NRI_BUFFER_USAGE_UNIFORM
            }));
        }
        m_drawListStale.fill(true);
    }

    void Renderer::createSelectedEntityIDBuffers()
    {
        constexpr uint32_t maxSelectedEntities = 4096;

        uint64_t bufferSize =
            maxSelectedEntities * sizeof(int32_t);

        m_selectedEntityIDBuffers.reserve(MAX_FRAMES_IN_FLIGHT);
        m_selectedEntityIDBuffersMapped.reserve(MAX_FRAMES_IN_FLIGHT);

        for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i)
        {
            auto buffer = m_device.createBuffer(
                nri::BufferDesc{
                    .size = bufferSize,
                    .usage = NRI_BUFFER_USAGE_UNIFORM
                }
            );




            void* mapped = buffer.map(0, bufferSize);

            m_selectedEntityIDBuffers.emplace_back(std::move(buffer));
            m_selectedEntityIDBuffersMapped.emplace_back(mapped);

            // The selection mask's draw list: GPU scene instance slots of the selected entities (as many as entity IDs).
            auto instances = m_device.createBuffer(nri::BufferDesc{ .size = maxSelectedEntities * sizeof(uint32_t), .usage = NRI_BUFFER_USAGE_UNIFORM });
            m_selectionInstanceBuffersMapped.emplace_back(instances.map(0, maxSelectedEntities * sizeof(uint32_t)));
            m_selectionInstanceBuffers.emplace_back(std::move(instances));

            constexpr size_t maxEditorProxyInstances = 1024;
            auto proxyInstances = m_device.createBuffer(nri::BufferDesc{ .size = maxEditorProxyInstances * sizeof(uint32_t), .usage = NRI_BUFFER_USAGE_UNIFORM });
            m_editorProxyInstanceBuffersMapped.emplace_back(proxyInstances.map(0, maxEditorProxyInstances * sizeof(uint32_t)));
            m_editorProxyInstanceBuffers.emplace_back(std::move(proxyInstances));
        }
    }

    void Renderer::createLightBuffer(uint64_t bufferSize)
    {
        m_lightBuffers.clear();
        m_lightBuffersMapped.clear();
        m_lightBuffers.reserve(MAX_FRAMES_IN_FLIGHT);
        m_lightBuffersMapped.reserve(MAX_FRAMES_IN_FLIGHT);

        for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++)
        {
            nri::Buffer lightBuffer = m_device.createBuffer(nri::BufferDesc
                {
                    .size = bufferSize,
                    .usage = NRI_BUFFER_USAGE_UNIFORM
                });

            void* mappedMemory = lightBuffer.map(0, bufferSize);
            m_lightBuffers.emplace_back(std::move(lightBuffer));
            m_lightBuffersMapped.emplace_back(mappedMemory);
        }
    }

    void Renderer::createDescriptorHeaps()
    {
        /*// Create sampler skybox sampelr from sascha williams ?????????
                VkSamplerCreateInfo samplerCreateInfo{};
                samplerCreateInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
                samplerCreateInfo.magFilter = VK_FILTER_LINEAR;
                samplerCreateInfo.minFilter = VK_FILTER_LINEAR;
                samplerCreateInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
                samplerCreateInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                samplerCreateInfo.addressModeV = samplerCreateInfo.addressModeU;
                samplerCreateInfo.addressModeW = samplerCreateInfo.addressModeU;
                samplerCreateInfo.mipLodBias = 0.0f;
                samplerCreateInfo.maxAnisotropy = device->enabledFeatures.samplerAnisotropy ? device->properties.limits.maxSamplerAnisotropy : 1.0f;
                samplerCreateInfo.anisotropyEnable = device->enabledFeatures.samplerAnisotropy;
                samplerCreateInfo.compareOp = VK_COMPARE_OP_NEVER;
                samplerCreateInfo.minLod = 0.0f;
                samplerCreateInfo.maxLod = (float)mipLevels;
                samplerCreateInfo.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
                VK_CHECK_RESULT(vkCreateSampler(device->logicalDevice, &samplerCreateInfo, nullptr, &sampler));*/
        std::vector<nri::SamplerDesc> samplers(shaderio::SamplerCount);

        // SAMPLER_LINEAR_REPEAT = 0
        samplers[shaderio::SAMPLER_LINEAR_REPEAT] = nri::SamplerDesc
        {
            .magFilter = NRI_FILTER_LINEAR,
            .minFilter = NRI_FILTER_LINEAR,
            .mipmapMode = NRI_SAMPLER_MIPMAP_LINEAR,
            .addressModeU = NRI_SAMPLER_ADDRESS_REPEAT,
            .addressModeV = NRI_SAMPLER_ADDRESS_REPEAT,
            .addressModeW = NRI_SAMPLER_ADDRESS_REPEAT,
            .mipLodBias = 0.0f,
            .anisotropyEnable = true,
            .maxAnisotropy = 16.0f,
            .compareEnable = false,
            .compareOp = NRI_COMPARE_NEVER,
            .minLod = 0.0f,
            .maxLod = 1000.0f
        };

        samplers[shaderio::SAMPLER_NEAREST_REPEAT] = nri::SamplerDesc
        {
            .magFilter = NRI_FILTER_NEAREST,
            .minFilter = NRI_FILTER_NEAREST,
            .mipmapMode = NRI_SAMPLER_MIPMAP_NEAREST,
            .addressModeU = NRI_SAMPLER_ADDRESS_REPEAT,
            .addressModeV = NRI_SAMPLER_ADDRESS_REPEAT,
            .addressModeW = NRI_SAMPLER_ADDRESS_REPEAT,
            .mipLodBias = 0.0f,
            .anisotropyEnable = true,
            .maxAnisotropy = 1.0f,
            .compareEnable = true,
            .compareOp = NRI_COMPARE_ALWAYS,
            .minLod = 0.0f,
            .maxLod = 1000.0f
        };

        samplers[shaderio::SAMPLER_BRDFLUT] = nri::SamplerDesc
        {
            .magFilter = NRI_FILTER_LINEAR,
            .minFilter = NRI_FILTER_LINEAR,
            .mipmapMode = NRI_SAMPLER_MIPMAP_NEAREST,
            .addressModeU = NRI_SAMPLER_ADDRESS_CLAMP_TO_EDGE,
            .addressModeV = NRI_SAMPLER_ADDRESS_CLAMP_TO_EDGE,
            .addressModeW = NRI_SAMPLER_ADDRESS_CLAMP_TO_EDGE,
            .mipLodBias = 0.0f,
            .maxAnisotropy = 1.0f,
            .minLod = 0.0f,
            .maxLod = 1.0f,
            .borderColor = NRI_BORDER_COLOR_FLOAT_OPAQUE_WHITE
        };

        samplers[shaderio::SAMPLER_IRRADIANCE] = nri::SamplerDesc
        {
            .magFilter = NRI_FILTER_LINEAR,
            .minFilter = NRI_FILTER_LINEAR,
            .mipmapMode = NRI_SAMPLER_MIPMAP_LINEAR,
            .addressModeU = NRI_SAMPLER_ADDRESS_CLAMP_TO_EDGE,
            .addressModeV = NRI_SAMPLER_ADDRESS_CLAMP_TO_EDGE,
            .addressModeW = NRI_SAMPLER_ADDRESS_CLAMP_TO_EDGE,
            .mipLodBias = 0.0f,
            .maxAnisotropy = 1.0f,
            .minLod = 0.0f,
            .maxLod = static_cast<float>(static_cast<uint32_t>(floor(log2(64))) + 1),
            .borderColor = NRI_BORDER_COLOR_FLOAT_OPAQUE_WHITE
        };

        samplers[shaderio::SAMPLER_PREFILTER] = nri::SamplerDesc
        {
            .magFilter = NRI_FILTER_LINEAR,
            .minFilter = NRI_FILTER_LINEAR,
            .mipmapMode = NRI_SAMPLER_MIPMAP_LINEAR,
            .addressModeU = NRI_SAMPLER_ADDRESS_CLAMP_TO_EDGE,
            .addressModeV = NRI_SAMPLER_ADDRESS_CLAMP_TO_EDGE,
            .addressModeW = NRI_SAMPLER_ADDRESS_CLAMP_TO_EDGE,
            .mipLodBias = 0.0f,
            .maxAnisotropy = 1.0f,
            .minLod = 0.0f,
            .maxLod = static_cast<float>(static_cast<uint32_t>(floor(log2(512))) + 1),
            .borderColor = NRI_BORDER_COLOR_FLOAT_OPAQUE_WHITE
        };

        samplers[shaderio::SAMPLER_LINEAR_CLAMP] = nri::SamplerDesc
        {
            .magFilter = NRI_FILTER_LINEAR,
            .minFilter = NRI_FILTER_LINEAR,
            .mipmapMode = NRI_SAMPLER_MIPMAP_LINEAR,
            .addressModeU = NRI_SAMPLER_ADDRESS_CLAMP_TO_EDGE,
            .addressModeV = NRI_SAMPLER_ADDRESS_CLAMP_TO_EDGE,
            .addressModeW = NRI_SAMPLER_ADDRESS_CLAMP_TO_EDGE,
            .mipLodBias = 0.0f,
            .maxAnisotropy = 1.0f,
            .compareEnable = false,
            .compareOp = NRI_COMPARE_NEVER,
            .minLod = 0.0f,
            .maxLod = 1000.0f,
            .borderColor = NRI_BORDER_COLOR_FLOAT_OPAQUE_WHITE
        };

        samplers[shaderio::SAMPLER_NEAREST_CLAMP] = nri::SamplerDesc
        {
            .magFilter = NRI_FILTER_NEAREST,
            .minFilter = NRI_FILTER_NEAREST,
            .mipmapMode = NRI_SAMPLER_MIPMAP_NEAREST,
            .addressModeU = NRI_SAMPLER_ADDRESS_CLAMP_TO_EDGE,
            .addressModeV = NRI_SAMPLER_ADDRESS_CLAMP_TO_EDGE,
            .addressModeW = NRI_SAMPLER_ADDRESS_CLAMP_TO_EDGE,
            .mipLodBias = 0.0f,
            .maxAnisotropy = 1.0f,
            .compareEnable = false,
            .compareOp = NRI_COMPARE_NEVER,
            .minLod = 0.0f,
            .maxLod = 1000.0f,
            .borderColor = NRI_BORDER_COLOR_FLOAT_OPAQUE_WHITE
        };

        // todo: imgui needs more space to if you want to register it
        // currently 1000 in initimgui devicevk.cpp

        //hardcoded samplerinfos inside descriptorheapvk cosntructor
        m_samplerHeap = m_device.createDescriptorHeap(nri::DescriptorHeapDesc{
            .type = NRI_DESCRIPTOR_HEAP_SAMPLER,
            .maxSamplerDescriptors = shaderio::SamplerCount,
            .samplers = std::move(samplers)
        });

        m_resourceHeap = m_device.createDescriptorHeap(nri::DescriptorHeapDesc{
            .type = NRI_DESCRIPTOR_HEAP_RESOURCE,
            .maxBufferDescriptors = 4096,
            .maxImageDescriptors = 4096 // a streamed texture's old and new image coexist until the old one is released
        });
    }

    uint64_t Renderer::bufferReadRef(const nri::Buffer& buffer)
    {
        return buffer ? bufferReadRef(buffer.handle()) : 0ull;
    }

    uint64_t Renderer::bufferReadRef(NriBuffer buffer)
    {
        if (!buffer)
            return 0ull;
        if (m_device.getAPI() != NRI_GRAPHICS_API_D3D12 && m_device.getAPI() != NRI_GRAPHICS_API_METAL)
            return nriGetBufferDeviceAddress(buffer);
        {
            std::shared_lock lock(m_bufferRefMutex);
            if (auto it = m_bufferReadSlots.find(buffer); it != m_bufferReadSlots.end())
                return static_cast<uint64_t>(it->second);
        }
        std::unique_lock lock(m_bufferRefMutex);
        if (auto it = m_bufferReadSlots.find(buffer); it != m_bufferReadSlots.end())
            return static_cast<uint64_t>(it->second);
        const uint32_t slot = nriRegisterBuffer(m_resourceHeap.handle(), buffer, nriGetBufferSize(buffer));
        m_bufferReadSlots.emplace(buffer, slot);
        return static_cast<uint64_t>(slot);
    }

    uint64_t Renderer::bufferWriteRef(const nri::Buffer& buffer)
    {
        return buffer ? bufferWriteRef(buffer.handle()) : 0ull;
    }

    uint64_t Renderer::bufferWriteRef(NriBuffer buffer)
    {
        if (!buffer)
            return 0ull;
        if (m_device.getAPI() != NRI_GRAPHICS_API_D3D12 && m_device.getAPI() != NRI_GRAPHICS_API_METAL)
            return nriGetBufferDeviceAddress(buffer);
        {
            std::shared_lock lock(m_bufferRefMutex);
            if (auto it = m_bufferWriteSlots.find(buffer); it != m_bufferWriteSlots.end())
                return static_cast<uint64_t>(it->second);
        }
        std::unique_lock lock(m_bufferRefMutex);
        if (auto it = m_bufferWriteSlots.find(buffer); it != m_bufferWriteSlots.end())
            return static_cast<uint64_t>(it->second);
        const uint32_t slot = nriRegisterStorageBuffer(m_resourceHeap.handle(), buffer, nriGetBufferSize(buffer));
        m_bufferWriteSlots.emplace(buffer, slot);
        return static_cast<uint64_t>(slot);
    }

    void Renderer::releaseBufferRefs(NriBuffer buffer)
    {
        if (!buffer || !m_resourceHeap || (m_device.getAPI() != NRI_GRAPHICS_API_D3D12 && m_device.getAPI() != NRI_GRAPHICS_API_METAL))
            return;
        std::unique_lock lock(m_bufferRefMutex);
        if (auto it = m_bufferReadSlots.find(buffer); it != m_bufferReadSlots.end())
        {
            m_resourceHeap.unregisterBuffer(it->second);
            m_bufferReadSlots.erase(it);
        }
        if (auto it = m_bufferWriteSlots.find(buffer); it != m_bufferWriteSlots.end())
        {
            m_resourceHeap.unregisterBuffer(it->second);
            m_bufferWriteSlots.erase(it);
        }
    }

    uint64_t Renderer::tlasRef() const
    {
        if (!m_sceneTLAS)
            return 0ull;
        if (m_device.getAPI() == NRI_GRAPHICS_API_D3D12 || m_device.getAPI() == NRI_GRAPHICS_API_METAL)
            return static_cast<uint64_t>(m_tlasHeapSlot);
        return m_sceneTLAS.getDeviceAddress();
    }

    nri::CommandBuffer Renderer::beginSingleTimeCommands()
    {
        nri::CommandBuffer commandBuffer = m_commandAllocator.allocateCommandBuffer(1);
        commandBuffer.begin(0, true);

        return commandBuffer;
    }

    void Renderer::endSingleTimeCommands(nri::CommandBuffer&& commandBuffer)
    {
        commandBuffer.end(0);

        // Startup and tool work that may read what was just uploaded on the transfer queue (IBL precompute reads the
        // environment texture): it already blocks, so it waits for pending uploads first.
        m_uploads.GetTimeline().wait(m_uploads.Flush());
        m_device.submitAndWait(commandBuffer, 0);
    }

    std::span<const RGSubmission> Renderer::recordFrame(uint32_t imageIndex)
    {
        {
            NOX_PROFILE_SCOPE("Build Frame Graph");
            prepareFrameGraph(imageIndex);

            // Frame order (§5.4.8). Each add* contributes its feature's passes only when the feature runs.
            m_frame.only2D = drawsOnly2D();
            if (m_frame.only2D)
            {
                // The tables other passes write into still take this frame's changes, so nothing is missing once 3D content appears.
                addGpuSceneUpdatePass();
                addGeometryPagesUpdatePass();
                add2DBackgroundPass();
            }
            else
            {
                addProceduralSkyPass(); // before anything reads the environment
                addPreviewEnvironmentPass(); // (the asset previews' own, before their views)
                addCloudShadowPass();
                addGpuSceneUpdatePass();
                addGeometryPagesUpdatePass();
                addGeometryFeedbackPass();
                addComputeSkinningPass();
                addRayTracingOffsetPass();
                addAnimatedBLASPass();
                addBLASBuildPass();
                addVoxelRayBuildPass();
                addTLASBuildPass();
                addEmissiveLightGridPass();
                addInstanceCullingPass();
                addVisibilityPass();
                // The voxel world into the same visibility buffer and depth (Passes/VoxelPasses.cpp): before the Hi-Z build, so the depth
                // pyramid -- the meshes' phase 2 and next frame's phase 1 -- holds the voxels too.
                addVoxelCullingPass();
                addVoxelBrickPass(false);
                addVoxelRayPasses();
                addHiZBuildPass();
                addInstanceCullingLatePass();
                addVoxelCullingLatePass();
                addVisibilityLatePass();
                addVoxelBrickPass(true);
                addClusterStatsReadbackPass();
                addGBufferPass();
                // The GI right after what it reads (the G-buffer, the TLAS, DDGI's atlases for its second bounce): with async compute the
                // screen probes then run on the compute queue beside the passes below, which neither read nor write what they use.
                addDDGIPasses();
                addScreenProbeGIPasses();
                addSSAOPass();
                addRTAOPass();
                addOcclusionBlurPass();
                addNRDGuidesPass();
                // The sun's shadow mask: its cascaded shadow maps (Settings > Sun Shadows) or, without them, its RT shadow rays.
                addShadowMapPasses();
                addLocalShadowPasses(); // local lights' shadow maps (the rest keep their rays in the lighting passes)
                addRTShadowPasses();
                // After the GI: reflection hits on screen take its light (SceneGI.slang), off screen this frame's DDGI.
                addRTReflectionPasses();
                addSSRPass(); // where the RT reflections do not run (last frame's lit scene)
                addSSGIPasses(); // with the environment / raster probe volume GI (last frame's lit scene)
                addReflectionProbePasses(); // the probe table, and one probe's capture when one needs it
                addIrradianceVolumePasses(); // Diffuse GI: Raster Probe Volume (a few probes' captures a frame)
                addVolumetricFogPass(); // after the shadow maps it samples, before everything that looks through the fog
                addLightPresamplingPasses();
                addReSTIRGIPasses();
                addReSTIRDIPasses();
                addReSTIRPTPasses();
                // All ReSTIR temporal passes must read the previous snapshot before this frame replaces it.
                addPreviousFrameCopyPass();
                addPathTracerPasses();
                addLightProbeGatherPass(); // what the lighting takes from the raster probe volume
                addLampShadowPasses(); // the lamps' shadows at every pixel, for the lighting
                addDeferredLightingPass();
                addVfxDecalPass(); // Projected VFX decals (step V3a) onto opaque surfaces before transparents & particles
                addVfxSimulatePass(); // GPU compute particles (step V1): simulates and appends indirect batches before AVBOIT / Forward 3D / Particles
                addForward3DPass(); // (with addSSRHistoryPass between the solid scene and the transparent surfaces)
                addParticlePass(); // the alpha-blended ones into the OIT targets (with OIT), then their resolve, then the rest
                addVfxMeshParticlePass(); // GPU-instanced 3D mesh particles (step V3b)
                addVfxRibbonPass(); // Camera-facing VFX ribbons, trails & lightning beams (step V3a)
                addHeterogeneousVolumePass(); // Heterogeneous .nvdb / OpenVDB volume ray-marcher (step N2)
                addVfxDistortionPass(); // Screen-space shockwaves, heat haze & portal warping (step V3b)
                addSceneOutlinePass(); // outlines (Post Process Volume) into the lit scene, before TAA / DLSS smooth them
                addDLSSPass();
                addTAAPass();
                addEntityDepthBlitPass();
                addPostProcessPass();
            }
            addWorldUIPasses();
            addEditorProxyPass();
            addLight2DShadowPass();
            addOverlay2DPass();
            addGameUIPass();
            addSelectionMaskPass();
            addOutlinePass();
            addExtraViewPasses();
            addMipFeedbackReadbackPass(); // after the extra views: they ask for mips too (an asset preview's textures are not in sight)
            addPresentPass();
            addPickReadbackPass();
            addEditorRaycastPass();
            addTextureReadbackPasses();
            addTextureInspection();
        }

        {
            NOX_PROFILE_SCOPE("Compile Frame Graph");
            m_renderGraph.Compile();
            resolveFrameUniforms();
            updateShadowMapUniforms();
            updateLocalShadowUniforms();
            updateReflectionProbeUniforms();
            updateIrradianceVolumeUniforms();
            updateExtraViewUniforms();
            // Read back only what this frame's inspector actually probes.
            m_inspectionProbePending[frameIndex] = m_frame.inspectionProbe && m_renderGraph.IsInspecting() ? 1 : 0;
        }

        // Every value the GPU reads from the uniforms is final once the passes are set up; the GPU reads the buffer only
        // after submission.
        memcpy(m_uniformBuffersMapped[frameIndex], &uniformData, sizeof(shaderio::UniformBufferObject));

        std::span<const RGSubmission> submissions;
        {
            NOX_PROFILE_SCOPE("Execute Frame Graph");
            submissions = m_renderGraph.Execute(frameIndex);
#if NOX_PROFILE_STATS
            m_renderGraphReportProfilerFrame = Profiler::Get().GetFrameNumber();
#endif
        }
        size_t commandBufferCount = 0;
        for (const RGSubmission& submission : submissions)
            commandBufferCount += submission.CommandBuffers.size();
        NOX_PROFILE_COUNTER("Command Buffers", commandBufferCount);
        NOX_PROFILE_COUNTER("Async Compute Passes", m_renderGraph.GetAsyncComputePassCount());
        m_takenExtraViewImages.clear();
        // An extra view draws in the frames it is submitted in. What it drew is shown from the next frame on (this frame's ImGui
        // still shows the previous texture, released once the frames in flight are done with it).
        for (ExtraView& view : m_extraViews)
        {
            view.Submitted = false;
            if (view.Recorded && view.Shown != view.Output)
            {
                if (view.Shown)
                    deferTextureRelease(view.Shown);
                view.Shown = view.Output;
            }
        }
        return submissions;
    }

    void Renderer::applyCommandBufferBaseline(nri::CommandBuffer& cmd) const
    {
        cmd.bindDescriptorHeaps(&m_resourceHeap, &m_samplerHeap);

        // Input assembly, for the passes that draw with a vertex shader (full-screen triangles: Scene Outlines, OIT Composite; mesh
        // shader pipelines ignore it). Without it such a draw in a chunk that set none ran with undefined vertex input, topology and
        // primitive restart: Vulkan validation's "vkCmdSetPrimitiveTopology / vkCmdSetVertexInputEXT never called", D3D12's
        // "primitive topology D3D_PRIMITIVE_TOPOLOGY_UNDEFINED" every frame. (Vertex fetch is by device address: the input is empty.)
        cmd.setVertexInput();
        cmd.setPrimitiveTopology(NRI_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        cmd.setPrimitiveRestartEnable(false);

        // Rasterization (most of these come from VK_EXT_extended_dynamic_state_3).
        cmd.setRasterizerDiscardEnable(false);
        cmd.setPolygonMode(NRI_POLYGON_MODE_FILL);
        cmd.setCullMode(NRI_CULL_MODE_BACK);
        cmd.setFrontFace(NRI_FRONT_FACE_COUNTER_CLOCKWISE);
        cmd.setDepthBiasEnable(false);
        cmd.setDepthClampEnable(false);
        cmd.setLineWidth(1.0f);

        // Multisampling.
        const uint32_t sampleCount = 1;
        cmd.setRasterizationSamples(sampleCount);
        const uint32_t sampleMask = 0xFFFFFFFF;
        cmd.setSampleMask(sampleCount, sampleMask);
        cmd.setAlphaToCoverageEnable(false);
        // alphaToOne is required by the spec when its device feature is enabled and a
        // shader object is bound, even if we don't actually use it.
        cmd.setAlphaToOneEnable(false);

        // Depth / stencil.
        cmd.setDepthTestEnable(true);
        cmd.setDepthWriteEnable(true);
        cmd.setDepthCompareOp(NRI_COMPARE_GREATER);
        cmd.setDepthBoundsTestEnable(false);
        cmd.setStencilTestEnable(false);

        // Color blend (for one color attachment); passes with more targets set theirs.
        const nri::ColorBlendEquation blendEquation
        {
            .srcColorBlendFactor = NRI_BLEND_FACTOR_SRC_ALPHA,
            .dstColorBlendFactor = NRI_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
            .colorBlendOp = NRI_BLEND_OP_ADD,
            .srcAlphaBlendFactor = NRI_BLEND_FACTOR_SRC_ALPHA,
            .dstAlphaBlendFactor = NRI_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
            .alphaBlendOp = NRI_BLEND_OP_ADD,
        };
        uint32_t colorWriteMask = nri::ColorComponent::R | nri::ColorComponent::G | nri::ColorComponent::B | nri::ColorComponent::A;
        cmd.setColorBlendEnable(0, false);
        cmd.setColorBlendEquation(0, blendEquation);
        cmd.setColorWriteMask(0, colorWriteMask);

        cmd.setLogicOpEnable(false);
    }

    void Renderer::prepareFrameGraph(uint32_t imageIndex)
    {
        RenderGraph& graph = m_renderGraph;

        FrameGraphState& frame = m_frame;
        frame = {};
        frame.imageIndex = imageIndex;
        frame.renderExtent = m_renderSize;
        frame.outputExtent = m_isEditor ? m_viewportSize : m_swapChainExtent;

        graph.Reset({ m_sceneFrameCounter, frame.renderExtent, frame.outputExtent });

        // Shared indirect meshlet drawing state (visibility, forward, selection mask, and editor proxy passes).
        if (!m_drawList.empty() || !m_gpuScene.GetEditorProxyInstances().empty())
        {
            // drawInstancesReference: the view's visible instances, a graph buffer (beginMeshletDraws).
            shaderio::PushConstantMeshlets& references = frame.meshletReferences;
            references.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
            bool hasBoneBuffers = frameIndex < m_boneBuffers.size() && static_cast<bool>(m_boneBuffers[frameIndex]);
            bool hasBones = !m_boneMatrices.empty();
            references.boneMatrixReference = (hasBones && hasBoneBuffers) ? bufferReadRef(m_boneBuffers[frameIndex]) : 0;
            const bool hasSkinnedVertices = m_computeSkinningPipeline && !m_skinningWorkItems.empty() && frameIndex < m_skinnedVertexBuffers.size() &&
                                            static_cast<bool>(m_skinnedVertexBuffers[frameIndex]);
            references.skinnedVertexReference = hasSkinnedVertices ? bufferReadRef(m_skinnedVertexBuffers[frameIndex]) : 0;
            // Real value (or left at "none") set later, in addForward3DPass, once SSAO/RTAO's result actually exists.
            references.ssaoTextureIndex = 0xFFFFFFFF;
            // Set by the pass that draws glass over a copy of the scene (addForward3DPass).
            references.refractionTextureIndex = 0xFFFFFFFF;
        }
        frame.skinningWorkCount = static_cast<uint32_t>(m_skinningWorkItems.size());
        frame.rayTracingOffsetWorkCount = static_cast<uint32_t>(m_rayTracingOffsetWorkItems.size());
        frame.skinnedHistoryValid = frame.skinningWorkCount > 0 && m_skinnedVertexHistoryValid;

        // Every hybrid-only feature skips itself while path tracing. ReSTIR DI/GI are the exception when explicitly
        // requested: the plain path tracer can consume their primary-surface lighting buffers (RTXPT-style hybrid).
        // Not without a TLAS: an empty scene (everything deleted) has none, and tracing a null or freed acceleration
        // structure is a device loss. The TLAS is prepared before the graph is built (drawFrame).
        // A path tracer whose pipeline did not build (a packaged game whose shader cache lacks it) leaves the frame to the hybrid
        // renderer, not black; so does one whose shaders are still loading.
        frame.runPathTracer = isPathTracingShown() && uniformData.tlasDeviceAddress != 0;
        frame.pathTracerUsesRTXDI = frame.runPathTracer && m_pathTracerUsesRTXDI;
        frame.totalDDGIProbes = getDDGIProbeCountTotal();

        // "A denoiser was toggled / the resolution changed": every NRD pass of this frame flushes its history.
        frame.resetNRD = graph.WasHistoryReset(NRDHistoryKey) || m_isFirstFrame;

        auto renderTarget = [](nri::ImageFormat format)
        {
            RGTextureDesc desc;
            desc.Format = format;
            return desc;
        };
        auto outputTarget = [](nri::ImageFormat format)
        {
            RGTextureDesc desc;
            desc.Size = RGSize::OutputResolution;
            desc.Format = format;
            return desc;
        };
        RGTextureDesc renderDepth;
        renderDepth.Usage = NRI_TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT;
        RGTextureDesc outputDepth = renderDepth;
        outputDepth.Size = RGSize::OutputResolution;

        // Frame-lifetime targets (allocated only when an executed pass uses them). Features that add resources of their
        // own (DDGI, RTXDI reservoirs, path tracer accumulation) create them in their add* functions.
        FrameGraphResources resources;
        resources.Visibility = graph.CreateTexture("Visibility", renderTarget(NRI_FORMAT_R32G32_UINT));
        resources.Depth = graph.CreateTexture("Depth", renderDepth);
        resources.DepthHi = graph.CreateTexture("Depth (Display)", outputDepth);
        resources.Entity = graph.CreateTexture("Entity IDs", renderTarget(NRI_FORMAT_R32_SINT));
        resources.EntityHi = graph.CreateTexture("Entity IDs (Display)", outputTarget(NRI_FORMAT_R32_SINT));
        resources.GBufferAlbedo = graph.CreateTexture("GBuffer Albedo", renderTarget(NRI_FORMAT_RGBA8));
        {
            // DLSS Ray Reconstruction guides (addDLSSPass): written by a compute pass, only allocated when it runs.
            RGTextureDesc guide = renderTarget(NRI_FORMAT_RGBA8);
            guide.Usage = NRI_TEXTURE_USAGE_STORAGE;
            resources.RRDiffuseAlbedo = graph.CreateTexture("RR Diffuse Albedo", guide);
            guide.Format = NRI_FORMAT_R16G16B16A16_SFLOAT; // dielectric specular albedo is a few percent
            resources.RRSpecularAlbedo = graph.CreateTexture("RR Specular Albedo", guide);
            resources.RRNormalRoughness = graph.CreateTexture("RR Normal Roughness", guide);
            // 32-bit: the path tracer keeps minus the scene length there until the reflection's hit (RTXPT's specHitT export), and a
            // reflection of the sky is far away (PathTracerBridge.slang rrSkySpecularDistance).
            guide.Format = NRI_FORMAT_R32_SFLOAT;
            resources.RRSpecularHitDistance = graph.CreateTexture("RR Specular Hit Distance", guide);
            resources.RRPathDepth = graph.CreateTexture("RR Path Depth", guide);
            guide.Format = NRI_FORMAT_R16G16_SFLOAT;
            resources.RRPathMotionVectors = graph.CreateTexture("RR Path Motion Vectors", guide);
            resources.RRSpecularMotionVectors = graph.CreateTexture("RR Specular Motion Vectors", guide);
            // DLSS-RR's Color Before Transparency guide (addForward3DPass): the HDR scene's format, as the guide requires.
            resources.RRColorBeforeTransparency = graph.CreateTexture("RR Color Before Transparency", renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT));
        }
        resources.GBufferNormal = graph.CreateTexture("GBuffer Normal", renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT));
        resources.GBufferMaterial = graph.CreateTexture("GBuffer Material", renderTarget(NRI_FORMAT_RGBA8));
        resources.GBufferEmission = graph.CreateTexture("GBuffer Emission", renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT));
        resources.GBufferLobes = graph.CreateTexture("GBuffer Lobes", renderTarget(NRI_FORMAT_R32G32B32A32_UINT));
        resources.GBufferSpecular = graph.CreateTexture("GBuffer Specular", renderTarget(NRI_FORMAT_RGBA8));
        resources.GBufferVelocity = graph.CreateTexture("GBuffer Velocity", renderTarget(NRI_FORMAT_R16G16_SFLOAT));
        RGTextureDesc hdrDesc = renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT);
        hdrDesc.ShaderWrite = m_variableRateLighting; // lit by compute shaders
        resources.HDRScene = graph.CreateTexture("HDR Scene", hdrDesc);
        resources.SSAORaw = graph.CreateTexture("SSAO Raw", renderTarget(NRI_FORMAT_R16_SFLOAT));
        RGTextureDesc autoExposureDesc;
        autoExposureDesc.Size = RGSize::Absolute;
        autoExposureDesc.Width = autoExposureDesc.Height = 256;
        autoExposureDesc.Format = NRI_FORMAT_R32_SFLOAT;
        autoExposureDesc.Usage = NRI_TEXTURE_USAGE_STORAGE;
        autoExposureDesc.MipLevels = 9;
        resources.AutoExposure = graph.CreateTexture("Auto Exposure", autoExposureDesc);
        resources.DLSSOutput = graph.CreateTexture(isUsingMetalFX() ? "MetalFX Output" : "DLSS Output", outputTarget(NRI_FORMAT_R16G16B16A16_SFLOAT));

        resources.RawShadowMask = graph.CreateTexture("Raw Shadow Mask", renderTarget(NRI_FORMAT_R16G16_SFLOAT));
        resources.DenoisedShadowMask = graph.CreateTexture("Denoised Shadow Mask", renderTarget(NRI_FORMAT_R16G16_SFLOAT));
        resources.RawReflection = graph.CreateTexture("Raw Reflection", renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT));
        resources.DenoisedReflection = graph.CreateTexture("Denoised Reflection", renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT));
        // NRD's view-Z and packed normal/roughness guides, written each frame any NRD denoiser runs (addNRDGuidesPass).
        // 32-bit: half floats end at 65504 world units (655 m in a centimeter project) and step by centimeters a few meters out.
        resources.ViewZ = graph.CreateTexture("NRD View Z", renderTarget(NRI_FORMAT_R32_SFLOAT));
        resources.NRDNormalRoughness = graph.CreateTexture("NRD Normal Roughness", renderTarget(NRI_FORMAT_R10G10B10A2_UNORM));

        resources.ReSTIRGIRaw = graph.CreateTexture("ReSTIR GI Diffuse", renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT));
        resources.ReSTIRGIDenoised = graph.CreateTexture("ReSTIR GI Denoised", renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT));
        resources.ReSTIRDIDiffuse = graph.CreateTexture("ReSTIR DI Diffuse", renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT));
        resources.ReSTIRDISpecular = graph.CreateTexture("ReSTIR DI Specular", renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT));
        resources.ReSTIRDIDiffuseDenoised = graph.CreateTexture("ReSTIR DI Diffuse Denoised", renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT));
        resources.ReSTIRDISpecularDenoised = graph.CreateTexture("ReSTIR DI Specular Denoised", renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT));
        {
            RGTextureDesc lightPDF;
            lightPDF.Size = RGSize::Absolute;
            lightPDF.Width = m_lightPDFTextureSize;
            lightPDF.Height = m_lightPDFTextureSize;
            // 32-bit: the lights' powers are in the project's units (a point light's intensity times (units per meter)^2, a
            // triangle's luminance times its area in square units) -- a half float's 65504 turned them into infinity, and RTXDI's
            // mip descent then divided infinities (no local light was picked correctly).
            lightPDF.Format = NRI_FORMAT_R32_SFLOAT;
            lightPDF.Usage = NRI_TEXTURE_USAGE_STORAGE;
            lightPDF.MipLevels = m_lightPDFMipLevels;
            resources.LightPDF = graph.CreateTexture("Light PDF", lightPDF);
        }

        resources.ReSTIRPTOutput = graph.CreateTexture("ReSTIR PT Output", renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT));
        resources.ReSTIRPTPrimaryDirect = graph.CreateTexture("ReSTIR PT Primary Direct", renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT));
        {
            // Storage: NRD writes it (ReSTIR PT), the in-place YCoCg decode and the path tracer's composite (PTComposite.slang)
            // write it through a storage slot.
            RGTextureDesc denoised = renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT);
            denoised.Usage = NRI_TEXTURE_USAGE_STORAGE;
            resources.PathTracerDenoised = graph.CreateTexture("Path Tracer Denoised", denoised);
        }
        // The path tracer's NRD signals (PathTracerSignals.slang) and their denoised versions.
        RGTextureDesc ptSignal = renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT);
        ptSignal.Usage = NRI_TEXTURE_USAGE_STORAGE;
        resources.PathTracerDiffuse = graph.CreateTexture("Path Tracer Diffuse", ptSignal);
        resources.PathTracerSpecular = graph.CreateTexture("Path Tracer Specular", ptSignal);
        resources.PathTracerDiffuseDenoised = graph.CreateTexture("Path Tracer Diffuse Denoised", renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT));
        resources.PathTracerSpecularDenoised = graph.CreateTexture("Path Tracer Specular Denoised", renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT));

        // Previous-frame G-buffer snapshots (depth/normal for ReSTIR GI/DI temporal validity, albedo/material for ReSTIR
        // PT's RandomReplay / RAB_AreMaterialsSimilar), copied every frame by the Previous Frame Copy pass.
        resources.PrevDepth = graph.GetHistoryTexture("Previous Depth", renderDepth, 1).Textures[0];
        resources.PrevNormal = graph.GetHistoryTexture("Previous Normal", renderTarget(NRI_FORMAT_R16G16B16A16_SFLOAT), 1).Textures[0];
        resources.PrevAlbedo = graph.GetHistoryTexture("Previous Albedo", renderTarget(NRI_FORMAT_RGBA8), 1).Textures[0];
        resources.PrevMaterial = graph.GetHistoryTexture("Previous Material", renderTarget(NRI_FORMAT_RGBA8), 1).Textures[0];

        // Renderer-owned resources.
        resources.Scene = graph.ImportTexture("Scene", m_sceneResource->GetHandle());
        if (m_environmentCubemap)
            resources.EnvironmentCubemap = graph.ImportTexture("Environment", m_environmentCubemap->GetHandle(), RGImportAccess::ReadOnly);
        if (m_restirGINeighborOffsetsBuffer)
            resources.NeighborOffsets = graph.ImportBuffer("RTXDI Neighbor Offsets", m_restirGINeighborOffsetsBuffer.handle(), RGImportAccess::ReadOnly);
        if (m_ssaoKernelBuffer)
            resources.SSAOKernel = graph.ImportBuffer("SSAO Kernel", m_ssaoKernelBuffer.handle(), RGImportAccess::ReadOnly);
        // Depth pyramid of the camera view: written from this frame's depth, read by the next frame's phase 1 (§5.6.4).
        {
            RGTextureDesc hiZ;
            hiZ.Size = RGSize::Absolute;
            hiZ.Width = std::max(frame.renderExtent.width / 2, 1u);
            hiZ.Height = std::max(frame.renderExtent.height / 2, 1u);
            hiZ.Format = NRI_FORMAT_R32_SFLOAT;
            hiZ.Usage = NRI_TEXTURE_USAGE_STORAGE;
            hiZ.MipLevels = 1;
            for (uint32_t size = std::max(hiZ.Width, hiZ.Height); size > 1; size >>= 1)
                ++hiZ.MipLevels;

            const RGTextureHistory history = graph.GetHistoryTexture("Camera Hi-Z", hiZ, 1);
            resources.CameraHiZ = history.Textures[0];
            frame.hiZReset = history.WasReset;
        }
        // Auto exposure's adapted average (AutoExposure.slang adaptMain, PostPasses.cpp): read before it is updated this frame by the
        // path tracer (its firefly filter follows the exposure, as RTXPT's), updated by the post process.
        if (m_autoExposure && m_autoExposureAdaptPipeline)
        {
            RGTextureDesc adaptedDesc;
            adaptedDesc.Size = RGSize::Absolute;
            adaptedDesc.Width = adaptedDesc.Height = 1;
            adaptedDesc.Format = NRI_FORMAT_R32_SFLOAT;
            adaptedDesc.Usage = NRI_TEXTURE_USAGE_STORAGE;
            const RGTextureHistory adaptedHistory = graph.GetHistoryTexture("Auto Exposure Adapted", adaptedDesc, 1);
            resources.AutoExposureAdapted = adaptedHistory.Textures[0];
            resources.AutoExposureAdaptedReset = adaptedHistory.WasReset;
        }

        if (m_tlasBuffer)
            resources.TLAS = graph.ImportBuffer("TLAS", m_tlasBuffer.handle());
        // GPU scene tables: written by GPU Scene Update, read through the uniforms by the passes that draw or trace the scene.
        if (const nri::Buffer* buffer = m_gpuScene.GetInstances().GetBuffer())
            resources.SceneInstances = graph.ImportBuffer("Scene Instances", buffer->handle());
        if (const nri::Buffer* buffer = m_gpuScene.GetTransforms().GetBuffer())
            resources.SceneTransforms = graph.ImportBuffer("Scene Transforms", buffer->handle());
        if (const nri::Buffer* buffer = m_gpuScene.GetMaterials().GetBuffer())
            resources.SceneMaterials = graph.ImportBuffer("Scene Materials", buffer->handle());
        if (const nri::Buffer* buffer = m_gpuScene.GetMeshes().GetBuffer())
            resources.SceneMeshes = graph.ImportBuffer("Scene Meshes", buffer->handle());
        if (const nri::Buffer* buffer = m_gpuScene.GetRayTracingInstances().GetBuffer())
            resources.SceneRayTracingInstances = graph.ImportBuffer("Scene Ray Tracing Instances", buffer->handle());
        if (m_emissiveGridBuffer && uniformData.emissiveGridReference != 0 && uniformData.emissiveTriangleCount > 0)
        {
            // Written by compute passes through RGPassContext::BufferWriteRef: on D3D12 that is a descriptor slot, which an imported
            // buffer has only when the import names it (Vulkan uses the address) -- without them DX12 threw "buffer has no D3D12 UAV
            // slot" at the first frame with emissive meshes (the Emissive Triangles pass; since 05ef35d6 it runs in the hybrid renderer
            // too, for ReSTIR DI's emissive lights). The slots come from the renderer's per-buffer table (released with the buffer).
            auto importStorage = [&](const char* name, const nri::Buffer& buffer)
            {
                if (m_device.getAPI() == NRI_GRAPHICS_API_D3D12 || m_device.getAPI() == NRI_GRAPHICS_API_METAL)
                    return graph.ImportBuffer(name, buffer.handle(), RGImportAccess::ReadWrite, static_cast<uint32_t>(bufferReadRef(buffer)),
                                              static_cast<uint32_t>(bufferWriteRef(buffer)));
                return graph.ImportBuffer(name, buffer.handle());
            };
            resources.EmissiveLightGrid = importStorage("Emissive Light Grid", m_emissiveGridBuffer);
            resources.EmissiveTriangles = importStorage("Emissive Triangles", m_emissiveTriangleBuffer);
            resources.EmissiveTriangleCdf = importStorage("Emissive Triangle CDF", m_emissiveTriangleCdfBuffer);
            resources.EmissiveEmitterList = importStorage("Emissive Emitter List", m_emissiveEmitterListBuffer);
        }
        if (frame.skinningWorkCount > 0 && frameIndex < m_skinnedVertexBuffers.size() &&
            frameIndex < m_skinningWorkItemBuffers.size() && frameIndex < m_boneBuffers.size())
        {
            const uint32_t previousFrame = (frameIndex + MAX_FRAMES_IN_FLIGHT - 1) % MAX_FRAMES_IN_FLIGHT;
            resources.SkinningSourceVertices = graph.ImportBuffer("Skinning Source Vertices", m_vertexStream.GetBuffer().handle(), RGImportAccess::ReadOnly);
            resources.SkinningBoneMatrices = graph.ImportBuffer("Skinning Bone Matrices", m_boneBuffers[frameIndex].handle(), RGImportAccess::ReadOnly);
            resources.SkinningWorkItems = graph.ImportBuffer("Skinning Work Items", m_skinningWorkItemBuffers[frameIndex].handle(), RGImportAccess::ReadOnly);
            resources.SkinnedVertices = graph.ImportBuffer("Skinned Vertices", m_skinnedVertexBuffers[frameIndex].handle());
            if (previousFrame < m_skinnedVertexBuffers.size())
                resources.PreviousSkinnedVertices = graph.ImportBuffer("Previous Skinned Vertices", m_skinnedVertexBuffers[previousFrame].handle(), RGImportAccess::ReadOnly);
        }
        if (frame.rayTracingOffsetWorkCount > 0 && frameIndex < m_rayTracingOffsetVertexBuffers.size() && frameIndex < m_rayTracingOffsetWorkItemBuffers.size())
        {
            resources.RayTracingOffsetWorkItems = graph.ImportBuffer("Ray Tracing Offset Work Items", m_rayTracingOffsetWorkItemBuffers[frameIndex].handle(), RGImportAccess::ReadOnly);
            resources.RayTracingOffsetVertices = graph.ImportBuffer("Ray Tracing Offset Vertices", m_rayTracingOffsetVertexBuffers[frameIndex].handle());
        }
        if (frameIndex < m_pickerStagingBuffers.size() && m_pickerStagingBuffers[frameIndex])
            resources.PickerStaging = graph.ImportBuffer("Picker Staging", m_pickerStagingBuffers[frameIndex].handle());
        if (frameIndex < m_pickerDepthStagingBuffers.size() && m_pickerDepthStagingBuffers[frameIndex])
            resources.PickerDepthStaging = graph.ImportBuffer("Picker Depth Staging", m_pickerDepthStagingBuffers[frameIndex].handle());
        resources.MipFeedback = graph.ImportBuffer("Mip Feedback", m_mipFeedbackBuffer.handle());
        if (m_voxelsDrawn && m_voxelHeader.occlusionCacheReference != 0)
            resources.VoxelOcclusionCache = graph.ImportBuffer("Voxel Occlusion Cache", m_voxelOcclusionCache.handle());
        resources.ClusterStats = graph.ImportBuffer("Cluster Stats", m_clusterStatsBuffer.handle());

        updateDDGIVolume();
        prepareDDGIFrame(resources);

        graph.GetBlackboard().Add(resources);
    }

    void Renderer::resolveFrameUniforms()
    {
        const RenderGraph& graph = m_renderGraph;
        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        const FrameGraphState& frame = m_frame;
        constexpr uint32_t NoTexture = 0xFFFFFFFF;

        uniformData.entityTextureIndex = graph.GetSlotOr(resources.EntityHi, 0);
        uniformData.entityGBufferTextureIndex = graph.GetSlotOr(resources.Entity, 0);
        // The G-buffer's lobe targets (gbuffer_load_lobes); a pass reading them declares the read (ReadGBufferLobes).
        uniformData.gbufferLobesTextureIndex = graph.GetSlotOr(resources.GBufferLobes, NoTexture);
        uniformData.gbufferSpecularTextureIndex = graph.GetSlotOr(resources.GBufferSpecular, NoTexture);
        uniformData.tracedDepthTextureIndex = resources.TracedDepth.IsValid() ? graph.GetSlotOr(resources.TracedDepth, NoTexture) : NoTexture;

        // The atlases this frame's DDGI blend writes (the lighting pass reads them).
        uniformData.ddgiIrradianceTextureIndex = frame.ddgiAdded ? graph.GetSlotOr(resources.DDGIIrradiance[frame.ddgiWriteIndex], NoTexture) : NoTexture;
        uniformData.ddgiDistanceTextureIndex = frame.ddgiAdded ? graph.GetSlotOr(resources.DDGIDistance[frame.ddgiWriteIndex], NoTexture) : NoTexture;
        uniformData.ddgiProbeOffsetsTextureIndex = frame.ddgiAdded && resources.DDGIProbeOffsets[frame.ddgiWriteIndex].IsValid()
                                                       ? graph.GetSlotOr(resources.DDGIProbeOffsets[frame.ddgiWriteIndex], NoTexture) : NoTexture;
        // The screen-probe GI's per-pixel result for forward and ray-hit shading (SceneGI.slang).
        uniformData.screenGITextureIndex = frame.screenProbeGIAdded ? graph.GetSlotOr(resources.ScreenProbeGI[frame.screenProbeGIWriteIndex], NoTexture)
                                                                    : NoTexture;
        uniformData.screenGIDistanceTextureIndex = frame.screenProbeGIAdded ? graph.GetSlotOr(resources.ScreenProbeGIDistance[frame.screenProbeGIWriteIndex], NoTexture) : NoTexture;
        // Last frame's, for the RT reflections' hits (SceneGI.slang screenGIPrevious; the matrices: addScreenProbeGIPasses).
        const bool previousScreenGI = frame.screenProbeGIAdded && frame.screenProbeGIHistoryValid;
        uniformData.screenGIPreviousTextureIndex = previousScreenGI ? graph.GetSlotOr(resources.ScreenProbeGI[frame.screenProbeGIReadIndex], NoTexture) : NoTexture;
        uniformData.screenGIPreviousDistanceTextureIndex = previousScreenGI ? graph.GetSlotOr(resources.ScreenProbeGIDistance[frame.screenProbeGIReadIndex], NoTexture) : NoTexture;
        // The SSGI for the forward passes (a decal takes its wall's).
        const bool ssgi = frame.ssgiAdded && resources.SSGI.IsValid() && resources.SSGIDepth.IsValid();
        uniformData.ssgiTextureIndex = ssgi ? graph.GetSlotOr(resources.SSGI, NoTexture) : NoTexture;
        uniformData.ssgiDepthTextureIndex = ssgi ? graph.GetSlotOr(resources.SSGIDepth, NoTexture) : NoTexture;
        if (uniformData.ssgiTextureIndex == NoTexture || uniformData.ssgiDepthTextureIndex == NoTexture)
            uniformData.ssgiTextureIndex = uniformData.ssgiDepthTextureIndex = NoTexture;
        // The air's camera volume, for the forward passes' fog (deferred lighting gets it in its push constants).
        uniformData.aerialPerspectiveTextureIndex = resources.AerialPerspective.IsValid() ? graph.GetSlotOr(resources.AerialPerspective, NoTexture) : NoTexture;
        uniformData.aerialPerspectiveKmPerUnit = WorldUnits::ToMeters(1.0f) / 1000.0f * glm::max(m_proceduralSky.AerialPerspectiveScale, 0.0f);
        // Opaque scene depth copy for transparent material graphs (Scene Depth / Depth Fade, step 4h).
        uniformData.transparentSceneDepthTextureIndex = resources.TransparentSceneDepth.IsValid()
                                                            ? graph.GetSlotOr(resources.TransparentSceneDepth, NoTexture) : NoTexture;
        // Raster glass's SSR (addTransparentReflectionInputs): the opaque depth copy and the normals it marches through.
        const bool transparentSSR = resources.TransparentReflectionDepth.IsValid();
        uniformData.transparentSSRDepthTextureIndex = transparentSSR ? graph.GetSlotOr(resources.TransparentReflectionDepth, NoTexture) : NoTexture;
        uniformData.transparentSSRNormalTextureIndex = transparentSSR ? graph.GetSlotOr(resources.GBufferNormal, NoTexture) : NoTexture;
        uniformData.transparentSSRHiZTextureIndex = transparentSSR && resources.TransparentReflectionHiZ.IsValid()
                                                        ? graph.GetSlotOr(resources.TransparentReflectionHiZ, NoTexture) : NoTexture;
        // AVBOIT's prepasses test each fragment against the scene depth (they draw at the volume's resolution, without it attached).
        uniformData.avboitDepthTextureIndex = frame.avboitAdded ? graph.GetSlotOr(resources.Depth, NoTexture) : NoTexture;
        if (!frame.avboitAdded)
        {
            uniformData.oitMode = shaderio::OIT_WEIGHTED_BLENDED;
            uniformData.avboitTransmittanceTextureIndex = NoTexture;
        }

        // ReSTIR GI: the denoised result when its NRD pass runs (NRD evaluation cannot fail once initialized), else raw.
        if (frame.restirGIAdded)
        {
            uniformData.diffuseGIMode = m_diffuseGIMode;
            uniformData.restirGIDiffuseTextureIndex = graph.GetSlotOr(frame.nrdGIAdded ? resources.ReSTIRGIDenoised : resources.ReSTIRGIRaw, NoTexture);
            uniformData.restirGIReservoirBufferIndex = 0;
            uniformData.restirGINeighborOffsetsBufferIndex = 0;
        }
        else if (m_diffuseGIMode == 2)
        {
            // Fallback to IBL ambient if ReSTIR GI cannot run yet (e.g. TLAS build pending)
            uniformData.diffuseGIMode = 0;
            uniformData.restirGIDiffuseTextureIndex = NoTexture;
        }
        else
        {
            uniformData.diffuseGIMode = m_diffuseGIMode;
            uniformData.restirGIDiffuseTextureIndex = NoTexture;
        }

        // ReSTIR DI: same pattern; the brute-force loop when it cannot run yet.
        if (frame.restirDIAdded)
        {
            uniformData.directLightingMode = m_directLightingMode;
            uniformData.restirDIDiffuseTextureIndex = graph.GetSlotOr(frame.nrdDIAdded ? resources.ReSTIRDIDiffuseDenoised : resources.ReSTIRDIDiffuse, NoTexture);
            uniformData.restirDISpecularTextureIndex = graph.GetSlotOr(frame.nrdDIAdded ? resources.ReSTIRDISpecularDenoised : resources.ReSTIRDISpecular, NoTexture);
        }
        else
        {
            uniformData.directLightingMode = 0;
            uniformData.restirDIDiffuseTextureIndex = NoTexture;
            uniformData.restirDISpecularTextureIndex = NoTexture;
        }
        // ReSTIR DI gives the emissive meshes' direct light only on a frame it runs with them among its lights: only then do the
        // screen probes, ReSTIR GI's hits and the reflections' hits leave it to it (UniformBufferObject::rtxdiEmissiveLights).
        uniformData.rtxdiEmissiveLights = frame.restirDIAdded && m_rtxdiEmissiveTriangles > 0 ? 1u : 0u;
    }

    Renderer::MeshletDrawCursor Renderer::beginMeshletDraws(const RGPassContext& context, const ViewDrawResources& draws, bool late) const
    {
        MeshletDrawCursor cursor;
        cursor.references = m_frame.meshletReferences;
        cursor.references.drawInstancesReference = context.BufferReadRef(late ? draws.LateInstances : draws.VisibleInstances);
        cursor.commands = context.Buffer(late ? draws.LateCommands : draws.Commands);
        cursor.counts = context.Buffer(draws.Counts);
        cursor.late = late;
        cursor.taskFlags = m_meshletCulling;
        return cursor;
    }

    void Renderer::drawMeshletBucket(nri::CommandBuffer& cmd, MeshletDrawCursor& cursor, RenderBucket bucket, const nri::Pipeline& pipeline, nri::CullMode cullMode, bool depthWrite, bool blendEnable) const
    {
        const uint32_t maxDrawCount = getBucketEntryCount(bucket);
        if (maxDrawCount == 0)
            return;

        // Visible instances of the bucket start at its draw list start.
        const uint32_t firstEntry = m_drawBucketStarts[static_cast<size_t>(bucket)];
        cursor.references.instanceBaseIndex = firstEntry;
        cursor.references.meshletCulling = cursor.taskFlags;

        // The pipeline first, then its push data: pushed while another pipeline was bound (the voxel bricks' -- they draw first in a
        // pass that draws both: Stable Entity/Depth, the probe captures, extra views), Vulkan (descriptor heap push data with shader
        // objects) may not keep it across the bind -- the mesh stage then read buffer address 0 and lost the device (2026-12-03,
        // Create > Shapes > Cube in a voxel scene). D3D12 keeps root constants across pipeline changes.
        if (cursor.boundPipeline != &pipeline)
        {
            cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            cursor.boundPipeline = &pipeline;
        }
        cmd.pushData(&cursor.references, sizeof(shaderio::PushConstantMeshlets));

        cmd.setCullMode(cullMode);
        cmd.setDepthWriteEnable(depthWrite);
        cmd.setColorBlendEnable(0, blendEnable);

        constexpr uint32_t CommandStride = sizeof(shaderio::MeshTasksIndirectCommand);
        const size_t countArray = cursor.late ? offsetof(shaderio::CullCounts, lateDrawCount) : offsetof(shaderio::CullCounts, drawCount);
        const uint64_t countOffset = countArray + sizeof(uint32_t) * static_cast<size_t>(bucket);
        nriCmdDrawMeshTasksIndirectCountWithDrawId(cmd.handle(), cursor.commands, static_cast<uint64_t>(firstEntry) * CommandStride, cursor.counts, countOffset, maxDrawCount, CommandStride);
    }

    void Renderer::updateEntityIDBuffer(uint32_t currentImage)
    {
        uint32_t selectedCount =
            static_cast<uint32_t>(
                std::min<size_t>(
                    m_SelectedEntityIDs.size(),
                    4096
                )
            );




        if (selectedCount > 0)
        {
            memcpy(
                m_selectedEntityIDBuffersMapped[currentImage],
                m_SelectedEntityIDs.data(),
                selectedCount * sizeof(int32_t)
            );



        }
    }

    void Renderer::updateUniformBuffer(uint32_t currentImage)
    {
        /*UniformBufferObject ubo{};*/
        /*uniformData.model = rotate(glm::mat4(1.0f), glm::radians(45.0f), glm::vec3(0.0f, 0.0f, 1.0f));*/
        /*uniformData.view = lookAt(glm::vec3(0.0f, 2.0f, 3.0f), glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f));
        uniformData.proj =
            glm::perspective(glm::radians(90.0f),
                             static_cast<float>(m_isEditor ? m_viewportSize.width : m_swapChainExtent.width) / static_cast<float>(m_isEditor ? m_viewportSize.height : m_swapChainExtent.height), 0.1f,
                             100.0f);
        uniformData.proj[1][1] *= -1;*/

        uniformData.jitterOffset = m_currentJitter;
        uniformData.prevJitterOffset = m_prevJitter;
        uniformData.samplerIndex = selectedSampler;
        uniformData.imageHeapIndexOffset = m_resourceHeap.getImageHeapIndexOffset();
        uniformData.mipFeedbackReference = bufferWriteRef(m_mipFeedbackBuffer);
        uniformData.virtualFeedbackReference = bufferWriteRef(m_mipFeedbackBuffer);
        uniformData.virtualTexturesReference = bufferReadRef(m_virtualTextureTable);
        uniformData.virtualPageTableReference = bufferReadRef(m_virtualPageTable);
        uniformData.virtualTileStampsReference = bufferWriteRef(m_virtualTileStamps);
        uniformData.mipFeedbackFrame = static_cast<uint32_t>(m_sceneFrameCounter);
        uniformData.lodErrorThreshold = m_lodErrorPixels / static_cast<float>(std::max(m_renderSize.height, 1u));
        uniformData.lodCameraNear = m_cameraNear;
        uniformData.lodFullDetail = (m_lodFullDetail || m_orthographic) ? shaderio::LOD_FULL_DETAIL : 0u; // the LOD cut assumes a perspective camera
        uniformData.clusterStatsReference = bufferWriteRef(m_clusterStatsBuffer);
        uniformData.unitsPerMeter = WorldUnits::PerMeter();
        {
            // Animated Custom Lit shaders (CustomLitSurface::time): seconds since the renderer started, wrapped every hour.
            static const auto start = std::chrono::steady_clock::now();
            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            uniformData.timeSeconds = static_cast<float>(std::fmod(seconds, 3600.0));
            // (a World Position Offset's motion vectors: the time of the frame before; none when the hour wrapped)
            uniformData.previousTimeSeconds = m_previousTimeSeconds >= 0.0f && m_previousTimeSeconds <= uniformData.timeSeconds ? m_previousTimeSeconds : uniformData.timeSeconds;
            m_previousTimeSeconds = uniformData.timeSeconds;
        }
        uniformData.renderOrigin = glm::vec3(m_renderOrigin); // (a material graph's World Position)
        {
            // Texture LOD biases (shaderIO.h): textures as sharp as the shown resolution wants when DLSS renders fewer pixels; the
            // path tracer one mip sharper still (RTXPT's TexLODBias), and the streaming asked for the finest of what samples.
            const nri::Extent2D shown = m_isEditor ? m_viewportSize : m_swapChainExtent;
            const float upscaleBias = std::min(std::log2(static_cast<float>(std::max(m_renderSize.width, 1u)) /
                                                         static_cast<float>(std::max(shown.width, 1u))), 0.0f);
            uniformData.textureLodBias = upscaleBias;
            uniformData.pathTracerTexLodBias = upscaleBias - 1.0f;
            uniformData.mipFeedbackLodBias = isPathTracingShown() ? uniformData.pathTracerTexLodBias : uniformData.textureLodBias;
            uniformData.rayReconstructionActive = isUpscalerDenoiserActive() ? 1u : 0u;
        }
        {
            // Ray tracing resolution: which pixel of each block the reduced RT passes trace this frame (all four over four frames).
            static constexpr uint32_t BlockOrder[4][2] = { { 0, 0 }, { 1, 1 }, { 1, 0 }, { 0, 1 } };
            // Full resolution when an upsample pipeline is missing (a pass would then trace its full extent with the reduced
            // pattern: garbage), and under upscaler denoising (DLSS-RR / MetalFX Denoised want per-pixel noise, not 2x2-upsampled input).
            const bool upsampleReady = m_rayTracingReady && m_rtUpsamplePipelines[0] && m_rtUpsamplePipelines[1] && m_rtUpsamplePipelines[2];
            const bool rayReconstruction = isUpscalerDenoiserActive();
            uniformData.rtSubsample = (upsampleReady && !rayReconstruction) ? std::max(m_rtSubsample, 1u) : 1u;
            const uint32_t* offset = BlockOrder[m_sceneFrameCounter % 4];
            uniformData.rtSubsampleOffset = uniformData.rtSubsample > 1 ? (offset[0] | (offset[1] << 16)) : 0u;
        }
        {
            const WaterSettings& water = m_water;
            const float unit = WorldUnits::FromMeters(1.0f);
            uniformData.waterEnabled = water.Enabled ? 1u : 0u;
            uniformData.waterMin = glm::vec3(water.Min - glm::dvec3(m_renderOrigin));
            uniformData.waterMax = glm::vec3(water.Max - glm::dvec3(m_renderOrigin));
            uniformData.waterExtinction = water.Extinction / unit;
            uniformData.waterColor = water.ScatterColor;
            uniformData.waterSunDirection = water.SunDirection;
            uniformData.waterSunColor = water.SunColor;
            uniformData.waterCaustics = water.Caustics;
            // (The caustics' pattern stays on the world while the render origin moves; it repeats every 2.5 m.)
            const double period = 2.5 * unit;
            uniformData.waterPatternOffset = glm::vec2(std::fmod(static_cast<double>(m_renderOrigin.x), period), std::fmod(static_cast<double>(m_renderOrigin.z), period));
        }
        {
            // Height fog in world units (the settings are per km).
            const HeightFogSettings& fog = m_heightFog;
            const float kmPerUnit = WorldUnits::ToMeters(1.0f) / 1000.0f;
            uniformData.heightFogDensity = fog.Enabled ? glm::max(fog.DensityPerKm, 0.0f) * kmPerUnit : 0.0f;
            uniformData.heightFogFalloff = glm::max(fog.FalloffPerKm, 0.0f) * kmPerUnit;
            uniformData.heightFogBaseY = static_cast<float>(static_cast<double>(fog.BaseHeight) - m_renderOrigin.y); // (relative to the render origin)
            uniformData.heightFogStartDistance = glm::max(fog.StartDistance, 0.0f);
            uniformData.heightFogMaxOpacity = glm::clamp(fog.MaxOpacity, 0.0f, 1.0f);
            uniformData.heightFogFromEnvironment = fog.FromEnvironment ? 1u : 0u;
            uniformData.heightFogSunExponent = glm::max(fog.SunExponent, 1.0f);
            uniformData.heightFogColor = glm::max(fog.Color, glm::vec3(0.0f));
            const float sunLength = glm::length(fog.SunDirection);
            uniformData.heightFogSunDirection = sunLength > 1e-6f ? fog.SunDirection / sunLength : glm::vec3(0.0f, 1.0f, 0.0f);
            uniformData.heightFogSunColor = glm::max(fog.SunColor, glm::vec3(0.0f));
        }

        // PBR IBL
        uniformData.irradianceMapIndex = m_irradianceCubemap ? m_irradianceCubemap->GetDescriptorIndexSlot() : ~0u;
        uniformData.prefilteredMapIndex = m_prefilteredEnvMap ? m_prefilteredEnvMap->GetDescriptorIndexSlot() : ~0u;
        uniformData.prefilteredCubeMipLevels = m_prefilteredEnvMap ? static_cast<float>(prefilterCubeMipLevels) : 0.0f;
        uniformData.brdfLutIndex = m_brdfLUT ? m_brdfLUT->GetDescriptorIndexSlot() : ~0u;
        // The base exposure: the manual EV100's without auto exposure (which brings its own, scene_exposure), and the viewport's
        // compensation on top.
        uniformData.exposure = (m_autoExposure ? 1.0f : ExposureFromEV100(m_manualEV100)) * std::exp2(m_viewportExposureCompensation);
        uniformData.gamma = m_gamma; // slider in the future in imgui
        uniformData.scaleIBLAmbient = m_scaleIBLAmbient; // slider in the future in imgui
        uniformData.skyDiscs = m_proceduralSkyActive ? 1u : 0u;
        uniformData.shadowRayLightLimit = m_shadowRayLightLimit;
        uniformData.frameIndex = static_cast<uint32_t>(m_sceneFrameCounter);

        memcpy(m_uniformBuffersMapped[currentImage], &uniformData, sizeof(uniformData));
    }

    void Renderer::updateGpuScene(uint32_t currentImage)
    {
        // (Scopes inside: the user's 1 m Chunk Meshes profile had 20 ms "GPU Scene" frames while streaming -- which part.)
        {
            NOX_PROFILE_SCOPE("GPU Materials");
            refreshGpuMaterials();
        }
        m_gpuScene.SetGeometryBases(bufferReadRef(m_vertexStream.GetBuffer()), bufferReadRef(m_rtIndexStream.GetBuffer()), bufferReadRef(m_colorStream.GetBuffer()));

        {
            NOX_PROFILE_SCOPE("Draw List");
            if (m_gpuScene.UpdateDrawList(glm::vec3(uniformData.cameraWorldPos), m_drawList, m_drawBucketStarts))
                m_drawListStale.fill(true);
            updateDrawListBuffers(currentImage);
        }
        updateSkinningLayout(currentImage);
        {
            NOX_PROFILE_SCOPE("Animated BLAS Update");
            updateAnimatedBLAS(currentImage);
        }

        // The camera view: the frozen frustum while culling is frozen (BeginScene keeps it equal to the camera otherwise).
        // The occlusion test compares against the pyramid of the previous frame, so it uses that frame's view; while the
        // culling view is frozen it does not match the drawn depth, so occlusion is skipped.
        shaderio::CullView view{};
        view.frustum = uniformData.frozenFrustum;
        view.viewProj = uniformData.nonJitteredProj * uniformData.view;
        view.previousViewProj = uniformData.prevProj * uniformData.prevView;
        std::copy(m_drawBucketStarts.begin(), m_drawBucketStarts.end(), view.bucketStart);
        view.entryCount = static_cast<uint32_t>(m_drawList.size());
        view.blockCount = (view.entryCount + shaderio::CULL_BLOCK_SIZE - 1) / shaderio::CULL_BLOCK_SIZE;
        view.flags = (m_instanceCullingEnabled ? shaderio::CULL_INSTANCES : 0u) |
                     (m_occlusionCullingEnabled && !m_frozen ? shaderio::CULL_OCCLUSION : 0u);
        memcpy(m_cullViewBuffers[currentImage].map(0, sizeof(view)), &view, sizeof(view));
        m_cullViewBuffers[currentImage].unmap();

        {
            NOX_PROFILE_SCOPE("Posed Bounds");
            m_gpuScene.UpdatePosedBounds(m_boneMatrices, m_morphWeights);
        }
        // What changed in the drawn scene since last frame (the views that keep what they drew redraw there).
        m_gpuScene.TakeChangedBounds(m_frameChangedBounds, m_frameChangedBoundsStatic, m_frameChangedBoundsStill, m_frameOriginMoved, m_frameBoundsLost);
        if (m_frameChangedBoundsStatic > 0)
            m_lastSceneChange = { m_frameChangedBoundsStatic, m_renderOrigin + glm::dvec3(glm::vec3(m_frameChangedBounds.front())), m_frameChangedBounds.front().w, 0 };
        else
            ++m_lastSceneChange.FramesAgo;

        std::vector<nri::Buffer> releasedBuffers;
        {
            NOX_PROFILE_SCOPE("GPU Scene Uploads");
            m_gpuScene.PrepareUploads(currentImage, releasedBuffers);
        }
        for (nri::Buffer& buffer : releasedBuffers)
            {
                std::scoped_lock lock(m_deferredReleasesMutex);
                m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(buffer) });
            }

        uniformData.sceneInstancesReference = m_gpuScene.GetInstances().GetBuffer() ? bufferReadRef(*m_gpuScene.GetInstances().GetBuffer()) : 0ull;
        uniformData.sceneTransformsReference = m_gpuScene.GetTransforms().GetBuffer() ? bufferReadRef(*m_gpuScene.GetTransforms().GetBuffer()) : 0ull;
        uniformData.sceneMaterialsReference = m_gpuScene.GetMaterials().GetBuffer() ? bufferReadRef(*m_gpuScene.GetMaterials().GetBuffer()) : 0ull;
        uniformData.sceneMeshesReference = m_gpuScene.GetMeshes().GetBuffer() ? bufferReadRef(*m_gpuScene.GetMeshes().GetBuffer()) : 0ull;
        uniformData.sceneRayTracingInstancesReference = m_gpuScene.GetRayTracingInstances().GetBuffer() ? bufferReadRef(*m_gpuScene.GetRayTracingInstances().GetBuffer()) : 0ull;

        uniformData.geometryVerticesReference = bufferReadRef(m_vertexStream.GetBuffer());
        uniformData.geometrySkinReference = bufferReadRef(m_skinStream.GetBuffer());
        uniformData.geometryColorsReference = bufferReadRef(m_colorStream.GetBuffer());
        uniformData.geometryMeshletDrawsReference = bufferReadRef(m_meshletDrawStream.GetBuffer());
        uniformData.geometryMeshletBoundsReference = bufferReadRef(m_meshletBoundsStream.GetBuffer());
        uniformData.geometryMeshletVerticesReference = bufferReadRef(m_meshletVertexStream.GetBuffer());
        uniformData.geometryMeshletTrianglesReference = bufferReadRef(m_meshletTriangleStream.GetBuffer());
        uniformData.geometryPagesReference = bufferWriteRef(m_geometryPageStream.GetBuffer());
        {
            NOX_PROFILE_SCOPE("Voxel World Upload");
            updateVoxelWorld(currentImage);
        }

    }

    void Renderer::updateDrawListBuffers(uint32_t currentImage)
    {
        const uint64_t byteCount = sizeof(uint32_t) * m_drawList.size();
        if (byteCount > m_DrawListBufferCapacity)
        {
            m_DrawListBufferCapacity = byteCount * 2;
            for (nri::Buffer& oldBuffer : m_drawListBuffers)
            {
                if (oldBuffer)
                    {
                        std::scoped_lock lock(m_deferredReleasesMutex);
                        m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(oldBuffer) });
                    }
            }
            createDrawListBuffers(m_DrawListBufferCapacity);
        }

        if (!std::exchange(m_drawListStale[currentImage], false) || byteCount == 0)
            return;
        memcpy(m_drawListBuffers[currentImage].map(0, byteCount), m_drawList.data(), byteCount);
        m_drawListBuffers[currentImage].unmap();
    }

    void Renderer::updateLightBuffer(uint32_t currentImage)
    {
        if (m_lightBuffers.empty())
        {
            m_LightBufferCapacity = sizeof(shaderio::LightData) * 16;
            createLightBuffer(m_LightBufferCapacity);
        }

        // ReSTIR DI needs local (point/spot) and infinite (directional) lights in separate
        // contiguous regions (RTXDI_LightBufferRegion is just a {firstIndex, count} range) --
        // partition once here so callers don't need to insert lights in any particular order.
        // (their fog scattering goes along, in the same new order)
        if (m_lightVolumetricScattering.size() == m_lightBufferObjects.size())
        {
            std::vector<float> infinite;
            size_t local = 0;
            for (size_t i = 0; i < m_lightBufferObjects.size(); ++i)
            {
                if (m_lightBufferObjects[i].position.w != 0.0f)
                    m_lightVolumetricScattering[local++] = m_lightVolumetricScattering[i];
                else
                    infinite.push_back(m_lightVolumetricScattering[i]);
            }
            std::ranges::copy(infinite, m_lightVolumetricScattering.begin() + static_cast<std::ptrdiff_t>(local));
        }
        auto infiniteStart = std::stable_partition(m_lightBufferObjects.begin(), m_lightBufferObjects.end(),
            [](const shaderio::LightData& light) { return light.position.w != 0.0f; }); // != Directional
        m_restirDIFirstLocalLight = 0;
        m_restirDINumLocalLights = static_cast<uint32_t>(std::distance(m_lightBufferObjects.begin(), infiniteStart));
        m_restirDIFirstInfiniteLight = m_restirDINumLocalLights;
        m_restirDINumInfiniteLights = static_cast<uint32_t>(m_lightBufferObjects.size()) - m_restirDINumLocalLights;

        // The light the RT shadow pass (soft, NRD SIGMA) works for: the first directional light, the sun. That pass used to take light
        // 0, which the partition above makes the first point light whenever there is one -- the sun then lost its soft shadow
        // and SIGMA got a point light's zero direction. None: every light gets its shadow rays in the deferred lighting.
        // Do not promote the moon or another directional light when the sun opts out.
        m_shadowMaskLightIndex = m_restirDINumInfiniteLights > 0 && m_lightBufferObjects[m_restirDIFirstInfiniteLight].spotParams.x == 0.f
            ? m_restirDIFirstInfiniteLight : ~0u;
        m_rectLightCount = static_cast<uint32_t>(std::count_if(m_lightBufferObjects.begin(), m_lightBufferObjects.end(),
            [](const shaderio::LightData& light) { return light.position.w == static_cast<float>(shaderio::LightType::Rect) ||
                                                          light.position.w == static_cast<float>(shaderio::LightType::Disc); }));
        uniformData.shadowMaskLightIndex = m_shadowMaskLightIndex;
        if (m_shadowMaskLightIndex != ~0u)
            m_shadowMaskLightDirection = glm::normalize(glm::vec3(m_lightBufferObjects[m_shadowMaskLightIndex].direction));

        uint64_t requiredLightSize = sizeof(shaderio::LightData) * m_lightBufferObjects.size();
        if (requiredLightSize > m_LightBufferCapacity)
        {
            m_LightBufferCapacity = requiredLightSize * 2;
            for (auto& oldBuffer : m_lightBuffers)
            {
                if (oldBuffer)
                {
                    {
                        std::scoped_lock lock(m_deferredReleasesMutex);
                        m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(oldBuffer) });
                    }
                }
            }
            createLightBuffer(m_LightBufferCapacity);
        }

        if (requiredLightSize > 0)
        {
            memcpy(m_lightBuffersMapped[currentImage], m_lightBufferObjects.data(), requiredLightSize);
        }

        uniformData.lightDataReference = bufferReadRef(m_lightBuffers[currentImage]);
        uniformData.lightCount = static_cast<uint32_t>(m_lightBufferObjects.size());

        // Which of them reach which part of the view (LightGrid.h).
        uniformData.lightGridReference = 0;
        if (m_lightGridEnabled)
        {
            NOX_PROFILE_SCOPE("Light Grid");
            const std::vector<uint32_t>& grid = m_lightGrid.Build(m_lightBufferObjects, uniformData.view, uniformData.nonJitteredProj);
            if (!grid.empty())
            {
                nri::Buffer& buffer = m_lightGridBuffers[currentImage];
                if (!buffer)
                {
                    constexpr uint64_t size = LightGrid::MaxWords * sizeof(uint32_t);
                    buffer = m_device.createBuffer(nri::BufferDesc{ .size = size, .usage = NRI_BUFFER_USAGE_UNIFORM });
                    m_lightGridBuffersMapped[currentImage] = buffer.map(0, size);
                }
                memcpy(m_lightGridBuffersMapped[currentImage], grid.data(), grid.size() * sizeof(uint32_t));
                uniformData.lightGridReference = bufferReadRef(buffer);
            }
        }

        // Emissive meshes as lights, for the path tracer and the screen-probe GI (they found them only by chance before: a lamp-lit
        // room or street came out black).
        uniformData.emissiveLightCount = 0;
        uniformData.emissiveLightTotalWeight = 0.0f;
        uniformData.emissiveLightsReference = 0;
        uniformData.emissiveGridReference = 0;
        uniformData.emissiveGridCellSize = 0.0f;
        uniformData.emissiveTrianglesReference = 0;
        uniformData.emissiveTriangleCdfReference = 0;
        uniformData.emissiveEmitterListReference = 0;
        uniformData.emissiveTriangleCount = 0;
        // The hybrid passes' rays (screen-probe GI, reflections, traced glass) sample them as well.
        if (m_pathTracingEnabled || m_rayTracingEnabled)
        {
            const float total = m_gpuScene.CollectEmissiveLights(m_emissiveLights);
            const uint64_t required = sizeof(shaderio::EmissiveLightInstance) * m_emissiveLights.size();
            if (required > 0 && total > 0.0f)
            {
                if (required > m_emissiveLightBufferCapacity)
                {
                    m_emissiveLightBufferCapacity = required * 2;
                    for (auto& buffer : m_emissiveLightBuffers)
                    {
                        if (buffer)
                        {
                            std::scoped_lock lock(m_deferredReleasesMutex);
                            m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(buffer) });
                        }
                    }
                    for (size_t frame = 0; frame < MAX_FRAMES_IN_FLIGHT; ++frame)
                    {
                        m_emissiveLightBuffers[frame] = m_device.createBuffer(nri::BufferDesc{ .size = m_emissiveLightBufferCapacity,
                                                                                                .usage = NRI_BUFFER_USAGE_UNIFORM });
                        m_emissiveLightBuffersMapped[frame] = m_emissiveLightBuffers[frame].map(0, m_emissiveLightBufferCapacity);
                    }
                }
                memcpy(m_emissiveLightBuffersMapped[currentImage], m_emissiveLights.data(), required);
                uniformData.emissiveLightCount = static_cast<uint32_t>(m_emissiveLights.size());
                uniformData.emissiveLightTotalWeight = total;
                uniformData.emissiveLightsReference = bufferReadRef(m_emissiveLightBuffers[currentImage]);

                // The local grid around the camera, snapped to its cells (EmissiveLightGrid.slang builds it this frame), for the path
                // tracer and the screen-probe GI alike.
                uint32_t triangleCount = 0;
                for (const shaderio::EmissiveLightInstance& light : m_emissiveLights)
                    triangleCount += light.triangleCount;
                if (m_emissiveGridPipeline && m_emissiveTrianglesPipeline && m_emissiveScanPipeline && triangleCount > 0)
                {
                    // The emissive triangle lights (EmissiveLightGrid.slang trianglesMain / scanMain), grown as needed.
                    if (triangleCount > m_emissiveTriangleCapacity)
                    {
                        for (nri::Buffer* buffer : { &m_emissiveTriangleBuffer, &m_emissiveTriangleCdfBuffer, &m_emissiveEmitterListBuffer })
                        {
                            if (*buffer)
                            {
                                std::scoped_lock lock(m_deferredReleasesMutex);
                                m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(*buffer) });
                            }
                        }
                        m_emissiveTriangleCapacity = triangleCount + triangleCount / 2;
                        m_emissiveTriangleBuffer = m_device.createBuffer(nri::BufferDesc{
                            .size = sizeof(shaderio::EmissiveTriangle) * m_emissiveTriangleCapacity, .usage = NRI_BUFFER_USAGE_STORAGE });
                        m_emissiveTriangleCdfBuffer = m_device.createBuffer(nri::BufferDesc{
                            .size = sizeof(float) * m_emissiveTriangleCapacity, .usage = NRI_BUFFER_USAGE_STORAGE });
                        // The emitting triangles' count and indices (EmissiveLightGrid.slang scanMain).
                        m_emissiveEmitterListBuffer = m_device.createBuffer(nri::BufferDesc{
                            .size = sizeof(uint32_t) * (m_emissiveTriangleCapacity + 1), .usage = NRI_BUFFER_USAGE_STORAGE });
                    }
                    uniformData.emissiveTrianglesReference = bufferReadRef(m_emissiveTriangleBuffer);
                    uniformData.emissiveTriangleCdfReference = bufferReadRef(m_emissiveTriangleCdfBuffer);
                    uniformData.emissiveEmitterListReference = bufferReadRef(m_emissiveEmitterListBuffer);
                    uniformData.emissiveTriangleCount = triangleCount;

                    if (!m_emissiveGridBuffer)
                        m_emissiveGridBuffer = m_device.createBuffer(nri::BufferDesc{
                            .size = sizeof(uint32_t) * shaderio::EmissiveGridSizeX * shaderio::EmissiveGridSizeY * shaderio::EmissiveGridSizeZ *
                                    shaderio::EmissiveGridEntries,
                            .usage = NRI_BUFFER_USAGE_STORAGE });
                    const float cellSize = shaderio::EmissiveGridCellMeters * uniformData.unitsPerMeter;
                    const glm::vec3 halfGrid = 0.5f * cellSize * glm::vec3(shaderio::EmissiveGridSizeX, shaderio::EmissiveGridSizeY, shaderio::EmissiveGridSizeZ);
                    uniformData.emissiveGridReference = bufferReadRef(m_emissiveGridBuffer);
                    uniformData.emissiveGridOrigin = glm::floor((glm::vec3(uniformData.cameraWorldPos) - halfGrid) / cellSize) * cellSize;
                    uniformData.emissiveGridCellSize = cellSize;
                }
            }
        }

        // RTXDI's lights (RTXDI/RTXDILights.slang): the emissive triangles join the analytic local lights when ReSTIR DI lights the
        // hybrid renderer (not the path tracer, whose own light sampling has them: PathTracerNEE / ReSTIR PT) -- one light per
        // emissive triangle, as RTXDI's sample prepares mesh lights (Doc/Integration.md). Their records come from the emissive light
        // grid's pass (EmissiveLightGrid.slang trianglesMain), which runs whenever there are emissive triangles in the hybrid renderer.
        const bool rtxdiEmissive = m_directLightingMode == 1 && m_rayTracingEnabled && !isPathTracingShown() &&
                                   uniformData.emissiveTriangleCount > 0 && uniformData.emissiveTrianglesReference != 0;
        m_rtxdiEmissiveTriangles = rtxdiEmissive ? uniformData.emissiveTriangleCount : 0u;
        uniformData.rtxdiAnalyticLocalLights = m_restirDINumLocalLights;
        uniformData.rtxdiEmissiveTriangleLights = m_rtxdiEmissiveTriangles;
        uniformData.rtxdiEmissiveLights = m_rtxdiEmissiveTriangles > 0 ? 1u : 0u;
        // The index space changed (a light or an emissive mesh came, went or changed its triangles): RTXDI's temporal reuse would
        // read last frame's reservoirs with other lights at their indices -- RAB_TranslateLightIndex drops them this frame.
        uint64_t signature = 1469598103934665603ull;
        auto mix = [&signature](uint64_t value) { signature = (signature ^ value) * 1099511628211ull; };
        mix(m_restirDINumLocalLights);
        mix(m_restirDINumInfiniteLights);
        mix(m_rtxdiEmissiveTriangles);
        if (m_rtxdiEmissiveTriangles > 0)
        {
            for (const shaderio::EmissiveLightInstance& light : m_emissiveLights)
            {
                mix(light.instanceSlot);
                mix(light.triangleCount);
            }
        }
        uniformData.rtxdiLightsChanged = signature != m_rtxdiLightSignature ? 1u : 0u;
        m_rtxdiLightSignature = signature;

        // The light PDF texture (ReSTIRDIWriteLightPDF.slang): a power-of-two square with a texel per local light, 128 x 128 at least
        // (RTXDI: "at least one pixel per light"; the mips' box filter needs the power of two).
        uint32_t pdfSize = 128;
        while (pdfSize < 4096 && static_cast<uint64_t>(pdfSize) * pdfSize < rtxdiLocalLightCount())
            pdfSize *= 2;
        m_lightPDFTextureSize = pdfSize;
        m_lightPDFMipLevels = static_cast<uint32_t>(std::log2(static_cast<double>(pdfSize)));
    }

    void Renderer::processDeferredReleases()
    {
        // Releasing one entry can queue another: dropping the last reference to a mesh asset runs its destructor, which
        // unloads its geometry and pushes that onto this queue. So the due entries are moved out first and released
        // afterwards, with nothing iterating the queue.
        std::vector<DeferredRelease> due;
        {
            std::scoped_lock lock(m_deferredReleasesMutex);
            for (DeferredRelease& release : m_deferredReleases)
            {
                if (release.framesRemaining > 0)
                    --release.framesRemaining;

                // Checked after the decrement, not as its else: an entry reaching 0 in this pass must be moved out too,
                // or the erase below destroys it under the lock (a Mesh destructor queuing its geometry would then
                // lock this mutex again).
                if (release.framesRemaining == 0)
                    due.push_back(std::move(release));
            }
            std::erase_if(m_deferredReleases, [](const DeferredRelease& release) { return release.framesRemaining == 0; });
        }

        // A mesh hands its ranges back to the streams (the next load reuses them) and frees its BLAS id; buffers and
        // asset references are released when `due` goes out of scope.
        for (DeferredRelease& release : due)
        {
            if (const nri::Buffer* buf = std::get_if<nri::Buffer>(&release.payload))
            {
                releaseBufferRefs(buf->handle());
                continue;
            }
            if (const DeferredTextureSlot* texSlot = std::get_if<DeferredTextureSlot>(&release.payload))
            {
                if (texSlot->slot != ~0u && m_resourceHeap)
                    m_resourceHeap.unregisterTexture(texSlot->slot);
                continue;
            }
            const MeshHandle* mesh = std::get_if<MeshHandle>(&release.payload);
            if (!mesh)
                continue;

            if (mesh->skin)
                m_skinStream.Unreserve(mesh->vertices.offset, mesh->vertices.count);
            if (mesh->colors)
                m_colorStream.Unreserve(mesh->vertices.offset, mesh->vertices.count);
            if (mesh->morphRanges)
                m_morphRangeStream.Unreserve(mesh->vertices.offset, mesh->vertices.count);
            m_morphDeltaStream.Free(mesh->morphDeltas);
            m_vertexStream.Free(mesh->vertices);
            m_meshletDrawStream.Free(mesh->meshletDraws);
            m_meshletBoundsStream.Free(mesh->meshletBounds);
            m_meshletVertexStream.Free(mesh->meshletVertices);
            m_meshletTriangleStream.Free(mesh->meshletTriangles);
            m_rtIndexStream.Free(mesh->rtIndices);
            m_geometryPageStream.Free(mesh->geometryPages);

            // The GPU scene stopped tracing this mesh when it was unloaded. (An evicted BLAS has no structure left, its id is freed too.)
            if (mesh->blasId != UINT32_MAX && mesh->blasId < m_meshBLASes.size())
            {
                // The structure before the buffer it lives in (VUID-vkDestroyBuffer-buffer-00922); `= MeshBLAS{}` would move-assign the
                // members in declaration order and free the buffer first.
                MeshBLAS& blas = m_meshBLASes[mesh->blasId];
                blas.as.reset();
                blas.storageBuffer.reset();
                blas.serial = 0;
                m_freeBLASIds.push_back(mesh->blasId);
            }
        }
    }

    // with compute there might be a snyc issue idk
    // according to gpt no async since compute and graphics same commandbuffer and executed in order
    void Renderer::updateMemoryBudget()
    {
        ++m_memorySampleCount;
        m_memoryBudget.Update(m_memoryHeapStats);

        // Geometry: the streams hold their capacity (sparse ones: their committed pages), of which the live ranges are in use.
        uint64_t geometryCommitted = 0;
        uint64_t geometryUsed = 0;
        for (const GeometryArena* stream : { &m_vertexStream, &m_skinStream, &m_colorStream, &m_morphRangeStream, &m_morphDeltaStream,
                                             &m_meshletDrawStream, &m_meshletBoundsStream,
                                             &m_meshletVertexStream, &m_meshletTriangleStream, &m_rtIndexStream, &m_geometryPageStream })
        {
            geometryCommitted += stream->GetCapacityBytes();
            geometryUsed += stream->GetUsedBytes();
        }
        for (const nri::Buffer& buffer : m_skinnedVertexBuffers)
        {
            if (buffer)
                geometryCommitted += buffer.getSize();
        }
        for (const nri::Buffer& buffer : m_skinningWorkItemBuffers)
        {
            if (buffer)
                geometryCommitted += buffer.getSize();
        }
        uint64_t skinnedVerticesInUse = 0;
        if (!m_skinningLayout.empty())
        {
            const SkinningLayoutEntry& last = m_skinningLayout.back();
            skinnedVerticesInUse = uint64_t(last.destinationVertexOffset + last.vertexCount) * sizeof(shaderio::SkinnedVertex);
        }
        geometryUsed += (skinnedVerticesInUse + uint64_t(m_skinningWorkItems.size()) * sizeof(shaderio::SkinningWorkItem)) *
                        MAX_FRAMES_IN_FLIGHT;
        m_memoryBudget.SetCommitted(MemoryCategory::Geometry, geometryCommitted, geometryUsed);

        // Ray tracing: the acceleration structures and what builds them.
        uint64_t rayTracing = 0;
        for (const MeshBLAS& blas : m_meshBLASes)
        {
            if (blas.storageBuffer)
                rayTracing += blas.storageBuffer.getSize();
        }
        for (const AnimatedBLAS& animated : m_animatedBLASes)
        {
            if (animated.Resource.storageBuffer)
                rayTracing += animated.Resource.storageBuffer.getSize();
        }
        if (m_animatedBLASScratch)
            rayTracing += m_animatedBLASScratch.getSize();
        if (m_tlasBuffer)
            rayTracing += m_tlasBuffer.getSize();
        if (m_tlasScratchBuffer)
            rayTracing += m_tlasScratchBuffer.getSize();
        for (const nri::Buffer& buffer : m_rtInstanceBuffers)
        {
            if (buffer)
                rayTracing += buffer.getSize();
        }
        rayTracing += m_voxelRayScene.GetStats().Bytes;
        m_memoryBudget.SetCommitted(MemoryCategory::RayTracing, rayTracing, rayTracing);

        // Scene: the GPU scene tables.
        const uint64_t scene = m_gpuScene.GetDeviceBytes();
        m_memoryBudget.SetCommitted(MemoryCategory::Scene, scene, scene);

        // Transient: the render graph pool.
        const RGResourcePool& pool = m_renderGraph.GetResourcePool();
        const uint64_t transient = pool.GetTextureMemory() + pool.GetBufferMemory();
        m_memoryBudget.SetCommitted(MemoryCategory::Transient, transient, transient);

        // Textures: every image the device holds, minus the render graph's share of them.
        const uint64_t textures = m_device.getTextureBytes();
        m_memoryBudget.SetCommitted(MemoryCategory::Textures,
                                    textures > pool.GetTextureMemory() ? textures - pool.GetTextureMemory() : 0,
                                    textures > pool.GetTextureMemory() ? textures - pool.GetTextureMemory() : 0);
    }

    void Renderer::ReserveMemory(bool loading)
    {
        m_framesWithoutLoads = loading ? 0 : m_framesWithoutLoads + 1;
        if (!s_reserveMemory || m_framesWithoutLoads < 60)
            return;
        s_reserveMemory = false;
        const auto blocks = [&] { uint64_t bytes = 0; for (const nri::MemoryHeapStats& heap : m_device.getMemoryStats()) bytes += heap.deviceLocal ? heap.blockBytes : 0; return bytes >> 20; };
        const uint64_t before = blocks();
        m_device.reserveMemory();
        NOX_CORE_INFO("Video memory after loading: {} MB, with a reserve for later {} MB", before, blocks());
    }

    void Renderer::sampleMemoryStats()
    {
        // Memory changes slowly compared to frame time; a few samples per second are enough for the overlay/plots.
        constexpr auto SampleInterval = std::chrono::milliseconds(250);
        const auto now = std::chrono::steady_clock::now();
        if (now - m_lastMemoryStatsSample < SampleInterval)
            return;
        m_lastMemoryStatsSample = now;

        m_memoryHeapStats = m_device.getMemoryStats();
        updateMemoryBudget();
#if NOX_PROFILING_ENABLED
        Profiler::Get().SubmitMemoryStats(m_memoryHeapStats, m_device.isMemoryBudgetSupported(), Platform::QueryProcessMemory(),
                                          m_memoryBudget.GetCategories());
#endif
    }

    void Renderer::drawFrame()
    {
        NOX_PROFILE_SCOPE("Renderer::drawFrame");
        // Also when the frame is given up below (shaders reloaded, the window's size changed): what was submitted for it must not be
        // drawn a second time with the next one's.
        struct EndFrame2D
        {
            Renderer2D& Target;
            std::optional<glm::vec3>& Background;
            ~EndFrame2D()
            {
                Target.EndFrame();
                Background.reset();
            }
        } const endFrame2D{ *m_renderer2D, m_background2D };

        // Before any allocation of this frame: refreshes the VMA memory budget (VMA "Staying within budget").
        m_device.beginFrame(static_cast<uint32_t>(m_sceneFrameCounter));
        // Every build: the texture streaming pool is a share of the budget.
        sampleMemoryStats();

        // A Custom Lit build finished on its worker thread: its pipelines swapped in (CustomLitPasses.cpp).
        pollCustomLitBuild();
        updateVoxelRayVariants();
        // The path tracer's shaders, loaded when it is first wanted (once a frame, here: every pass of the frame sees the same answer).
        if (!m_rayTracingReady && (m_rayTracingWanted || m_pathTracingWanted || m_debugModeWanted != m_debugMode || m_qualityWhenReady != RenderQuality::Custom))
            prepareRayTracing();
        if (isPathTracingWanted() && m_rayTracingReady)
            preparePathTracerPipeline();

        // Process any queued shader hot-reloads
        if (!m_pendingReloads.empty())
        {
            NOX_PROFILE_SCOPE("Shader Hot Reload");
            m_device.waitIdle(); // Ensure GPU is idle before destroying and recreating pipelines!
            m_voxelVariantBuild.reset(); // (one still building has the old text: waited for, then begun again)
            m_voxelVariantsFailed = false;

            std::unordered_map<std::string, std::function<void()>> reloads;
            {
                std::scoped_lock lock(m_reloadMutex);
                reloads = std::move(m_pendingReloads);
            }

            for (auto& [pipelineName, reloadFn] : reloads)
            {
                NOX_CORE_INFO("Hot-reloading pipeline: {}", pipelineName);
                // A shader saved with an error: NoxRHI fails a hot reload's create (forceCompile) so the pipelines that work stay in
                // place -- an uncaught error here ended the editor on D3D12 (Vulkan falls back to the last working binary itself).
                try
                {
                    reloadFn();
                }
                catch (const std::exception& error)
                {
                    NOX_CORE_ERROR("Hot reload of {} failed; the pipeline keeps its last working build: {}", pipelineName, error.what());
                }
            }
            return;
        }

        if (m_renderer2D->BeginFrame())
        {
            return;
        }

        uint32_t imageIndex = 0;

        nri::FrameResult acquireResult;
        {
            // Includes waiting for this frame slot's previous submission (in-flight fence).
            NOX_PROFILE_WAIT_SCOPE("Wait GPU + Acquire");
            const auto waitStart = std::chrono::steady_clock::now();
            acquireResult = m_swapChain.acquireNextImage(frameIndex, imageIndex);
            m_acquireWait = std::chrono::duration<double>(std::chrono::steady_clock::now() - waitStart).count();
        }
        if (acquireResult == NRI_FRAME_RESULT_RESIZE_REQUIRED)
        {
            recreateSwapChain();
            return;
        }

        {
            // After the in-flight wait, so only the previous frame can still be on the GPU: a release that waits
            // MAX_FRAMES_IN_FLIGHT frames outlives every frame that used it. (Before the wait, two frames could still run
            // and a release came one frame early -- in Release builds the GPU was still reading freed stream buffers.)
            NOX_PROFILE_SCOPE("Deferred Deletions");
            processDeferredReleases();
            m_uploads.Poll();
        }

        {
            // acquireNextImage waited for this slot's previous submission, which recorded the slot's pick copy.
            NOX_PROFILE_SCOPE("Pick Readback");
            readPickResult(frameIndex);
            readRaycastResults(frameIndex);
            readTextureReadbacks(frameIndex);
            readInspectionProbe(frameIndex);
            readCullStats(frameIndex);
            readBlasCompactedSizes(frameIndex);
            readMipFeedback(frameIndex);
            readClusterStats(frameIndex);
            readGeometryFeedback(frameIndex);
            prepareGeometryPatches(frameIndex);
        }

        {
            NOX_PROFILE_SCOPE("Entity IDs + Lights");
            updateEntityIDBuffer(frameIndex);
            updateLightBuffer(frameIndex);
        }

        {
            NOX_PROFILE_SCOPE("GPU Scene");
            updateGpuScene(frameIndex);
        }
        NOX_PROFILE_COUNTER("Instances", m_gpuScene.GetInstanceCount());
        NOX_PROFILE_COUNTER("Draw List", m_drawList.size());
        NOX_PROFILE_COUNTER("Visible Instances", m_visibleInstanceCount);
        NOX_PROFILE_COUNTER("Occluded Candidates", m_lateCandidateCount);
        NOX_PROFILE_COUNTER("Phase 2 Drawn", m_lateDrawnCount);
        NOX_PROFILE_COUNTER("Visible Triangles", m_visibleTriangleCount);
        NOX_PROFILE_COUNTER("Drawn Clusters", m_clusterStats.drawnClusters);
        NOX_PROFILE_COUNTER("Drawn Triangles", m_clusterStats.drawnTriangles);
        NOX_PROFILE_COUNTER("Lights", m_lightBufferObjects.size());
        NOX_PROFILE_COUNTER("Skinned Instances", m_skinningLayout.size());
        NOX_PROFILE_COUNTER("Skinning Workgroups", m_skinningWorkItems.size());
        NOX_PROFILE_COUNTER("Animated BLAS", m_animatedBLASUpdates.size());

        {
            NOX_PROFILE_SCOPE("Bones Upload");
            updateBoneBuffer(frameIndex);
            updateMorphWeightBuffer(frameIndex);
            updateParticleBuffer(frameIndex);
        }

        {
            // Hardware Ray Tracing: CPU gathering, instance buffer upload, TLAS heap registration
            NOX_PROFILE_SCOPE("TLAS Prepare");
            updateSceneAccelerationStructure(frameIndex);
        }
        NOX_PROFILE_COUNTER("BLAS", m_meshBLASes.size() - m_freeBLASIds.size());

        {
            NOX_PROFILE_SCOPE("Uniforms");
            updateUniformBuffer(frameIndex);
        }

        {
            NOX_PROFILE_SCOPE("Renderer2D Update");
            m_renderer2D->Update(frameIndex, uniformData);
        }

        std::span<const RGSubmission> submissions;
        {
            NOX_PROFILE_SCOPE("Record Commands");
            submissions = recordFrame(imageIndex);
        }

        {
            NOX_PROFILE_SCOPE("Submit");
            // What the frame reads is copied before it runs: uploads published right away and stream growth wait on
            // the GPU; streamed loads were published after their copies completed, so their wait costs nothing and
            // only orders the transfer writes. Streamed copies still in flight are not waited for.
            m_uploads.Flush();
            const nri::TimelinePoint uploads{ m_uploads.GetTimeline(), m_uploads.GetFrameWaitValue() };
            // Pages of the sparse geometry streams bound so far (decision D5): the frame writes and reads ranges in them.
            const nri::TimelinePoint sparse = m_device.getSparseTimelinePoint();
            // With async compute the frame is several submissions on two queues, ordered by the graph's timeline points (each also
            // waits for the uploads); the last one is graphics and presents.
            for (size_t index = 0; index < submissions.size(); ++index)
            {
                const RGSubmission& submission = submissions[index];
                m_submitWaitScratch.assign(submission.Waits.begin(), submission.Waits.end());
                m_submitWaitScratch.push_back(uploads);
                if (sparse.semaphore && sparse.value > 0)
                    m_submitWaitScratch.push_back(sparse);
                if (index + 1 < submissions.size())
                    m_device.submit(submission.Queue, submission.CommandBuffers, m_submitWaitScratch, submission.Signals);
                else
                    m_device.submitCommandBuffers(submission.CommandBuffers, m_swapChain.handle(), frameIndex, imageIndex, m_submitWaitScratch);
            }
        }

        // Debounced -- see m_lastWindowResizeRequestTime's declaration in Renderer.h. A hard
        // ResizeRequired from present() (swapchain genuinely out of date) always recreates immediately;
        // the passive framebufferResized flag (set by every SDL resize event during a live window-border
        // drag) only triggers a recreate once no new resize event has arrived for a short settle window.
        nri::FrameResult presentResult;
        {
            NOX_PROFILE_WAIT_SCOPE("Present");
            presentResult = m_swapChain.present(frameIndex, imageIndex);
        }
        bool windowResizeSettled = framebufferResized &&
            (std::chrono::steady_clock::now() - m_lastWindowResizeRequestTime >= std::chrono::milliseconds(120));
        if (presentResult == NRI_FRAME_RESULT_RESIZE_REQUIRED || windowResizeSettled)
        {
            framebufferResized = false;
            recreateSwapChain();
        }

        frameIndex = (frameIndex + 1) % MAX_FRAMES_IN_FLIGHT;
        m_sceneFrameCounter++;

        m_lightBufferObjects.clear();
        m_lightVolumetricScattering.clear();
        m_probeSubmissions.clear();
        m_irradianceVolumeSubmission.Valid = false;
        m_particles.clear();
        m_particleBatches.clear();
        m_gpuVfxSubmissions.clear();
        m_vfxMeshBatches.clear();
        m_vfxRibbonNodes.clear();
        m_vfxRibbonBatches.clear();
        m_vfxDecals.clear();
        m_vfxDistortions.clear();
        m_vfxVolumeSubmissions.clear();
        m_localFogVolumes.clear();
    }

    bool Renderer::IsSceneTlasUsed() const
    {
        // (The same rules as updateSceneAccelerationStructure below.)
        const bool isPathTracing = m_pathTracingEnabled || (m_debugMode == 18 || m_debugMode == 19);
        const bool isDDGI = m_rayTracingEnabled && (m_ddgiEnabled || m_debugMode == 16 || m_debugMode == 17);
        const bool isReSTIRGI = m_rayTracingEnabled && isReSTIRGIRequested();
        const bool isScreenProbeGI = m_rayTracingEnabled && m_diffuseGIMode == 3;
        const bool isHybridRT = m_rayTracingEnabled && (getRayTracedShadowsActive() || m_rayTracingReflections || m_rtaoEnabled);
        return isPathTracing || isDDGI || isReSTIRGI || isScreenProbeGI || isHybridRT;
    }

    void Renderer::updateSceneAccelerationStructure(uint32_t currentFrameIndex)
    {
        bool isPathTracing = m_pathTracingEnabled || (m_debugMode == 18 || m_debugMode == 19);
        // DDGI and ReSTIR GI both ray-trace against this TLAS, so neither means anything without ray
        // tracing hardware access -- require the master toggle here too, matching runDDGI/runReSTIRGI,
        // so disabling "Enable Hybrid Ray Tracing" actually stops the TLAS rebuild cost as well.
        bool isDDGI = m_rayTracingEnabled && (m_ddgiEnabled || m_debugMode == 16 || m_debugMode == 17);
        bool isReSTIRGI = m_rayTracingEnabled && isReSTIRGIRequested();
        // The screen probes trace it too.
        bool isScreenProbeGI = m_rayTracingEnabled && m_diffuseGIMode == 3;
        // RTAO traces its own rays too (RTAO.slang), same as shadows/reflections do -- without it here, enabling
        // only RTAO (shadows and reflections both off) took the early-out below every frame, which explicitly
        // zeroes uniformData.tlasDeviceAddress: RTAO's own trace_occlusion_ray checks that and silently reports "no
        // hit" for every ray, which read as "RTAO does nothing" even though the TLAS itself was never the problem
        // (turning shadows or reflections on happened to keep a valid TLAS around for RTAO to piggyback on).
        bool isHybridRT = m_rayTracingEnabled && (getRayTracedShadowsActive() || m_rayTracingReflections || m_rtaoEnabled);

        if (!isPathTracing && !isDDGI && !isReSTIRGI && !isScreenProbeGI && !isHybridRT)
        {
            // Built once ray tracing is used again.
            m_hasTLASBuild = false;
            m_tlasNeedBuild = true;
            uniformData.tlasDeviceAddress = 0;
            uniformData.enableRTShadows = 0;
            uniformData.enableRTReflections = 0;
            return;
        }

        // Culling decides which ray traced instances the TLAS holds (a change rebuilds it) and which meshes ray tracing needs;
        // evicted BLAS needed again are queued, and over the budget unneeded ones go.
        m_gpuScene.UpdateTlasCulling({ .Enabled = m_rtCullingEnabled, .Camera = m_cameraPosition,
                                       .Radius = WorldUnits::FromMeters(m_rtCullRadiusMeters), .MinAngle = glm::radians(m_rtCullAngleDegrees) });
        manageBlasResidency();
        NOX_PROFILE_COUNTER("TLAS Culled", m_gpuScene.GetTlasCulledCount());
        NOX_PROFILE_COUNTER("BLAS Evicted", m_evictedBlasCount);

        // Instance records live in the GPU scene (instanceCustomIndex = instance slot).
        // (After them the voxel world's chunks, structures of boxes: VoxelRayScene.)
        const uint32_t meshInstanceCount = m_gpuScene.GetTlasBuildCount();
        const uint32_t instanceCount = meshInstanceCount + (m_voxelBoxesTraced ? m_voxelRayScene.InstanceCount() : 0u);
        if (instanceCount == 0)
        {
            // Nothing left to trace (the scene was deleted): the old TLAS still points at BLASes that are freed, so no pass
            // may keep using it -- the path tracer and ReSTIR only run with a non-zero address.
            m_hasTLASBuild = false;
            m_tlasNeedBuild = true;
            uniformData.tlasDeviceAddress = 0;
            uniformData.enableRTShadows = 0;
            uniformData.enableRTReflections = 0;
            return;
        }

        // Rebuilt in frames where ray traced instances changed. NVIDIA RT best practices: rebuild the TLAS instead of
        // refitting it; refits keep the tree of the old placement, so moving instances (Bistro's fans) degrade traversal.
        m_tlasNeedBuild |= m_gpuScene.ConsumeTlasChanged();

        if (m_tlasNeedBuild)
        {
            if (m_rtInstanceBuffers.size() < MAX_FRAMES_IN_FLIGHT)
                m_rtInstanceBuffers.resize(MAX_FRAMES_IN_FLIGHT);

            const uint64_t instanceBufferSize = sizeof(nri::AccelerationStructureInstance) * instanceCount;

            // 1. This frame slot's instance buffer (the build reads it on the GPU)
            if (!m_rtInstanceBuffers[currentFrameIndex] || m_rtInstanceBuffers[currentFrameIndex].getSize() < instanceBufferSize)
            {
                // With room to grow (twice the instances), so a scene that keeps adding instances does not make a new buffer
                // every frame.
                m_rtInstanceBuffers[currentFrameIndex] = m_device.createBuffer(nri::BufferDesc{
                    .size = std::max(instanceBufferSize * 2, static_cast<uint64_t>(64 * 1024)),
                    .usage = NRI_BUFFER_USAGE_ACCELERATION_STRUCTURE_INSTANCE
                });
            }
            auto* mapped = static_cast<nri::AccelerationStructureInstance*>(m_rtInstanceBuffers[currentFrameIndex].map(0, instanceBufferSize));
            m_gpuScene.WriteTlasInstances({ mapped, meshInstanceCount });
            if (instanceCount > meshInstanceCount)
                m_voxelRayScene.WriteInstances({ mapped + meshInstanceCount, instanceCount - meshInstanceCount });
            m_rtInstanceBuffers[currentFrameIndex].unmap();

            // 2. Query TLAS build sizes
            m_tlasBuildDesc = ASBuildDesc{
                .type = NRI_ACCELERATION_STRUCTURE_TOP_LEVEL,
                .flags = NRI_AS_BUILD_PREFER_FAST_TRACE,
                .instances = {
                    .instanceBufferAddress = m_rtInstanceBuffers[currentFrameIndex].getDeviceAddress(),
                    .instanceCount = instanceCount
                }
            };

            const NriAccelerationStructureBuildDesc tlasBuildDescC = m_tlasBuildDesc.toNri();
            nri::AccelerationStructureBuildSizes tlasSizes = nriGetAccelerationStructureBuildSizes(m_device.handle(), &tlasBuildDescC);

            // 3. Allocate / resize TLAS storage and scratch buffers
            if (!m_sceneTLAS || m_sceneTLASCapacity < instanceCount || !m_tlasBuffer || m_tlasBuffer.getSize() < tlasSizes.accelerationStructureSize)
            {
                m_device.waitIdle();

                // CRITICAL ORDER: Destroy VkAccelerationStructureKHR FIRST, then the backing VkBuffer!
                m_sceneTLAS.reset();
                m_tlasBuffer.reset();
                m_tlasScratchBuffer.reset();

                m_sceneTLASCapacity = std::max(instanceCount * 2, 64u);

                // Storage and scratch for the capacity, not for this frame's count: sized to the count, every added instance
                // that grew the structure's size went through here again -- a waitIdle and new buffers (a stall of 8-10 ms each
                // time a game spawned meshes, measured with belts adding an item every half second).
                ASBuildDesc capacityDesc = m_tlasBuildDesc;
                capacityDesc.instances.instanceCount = m_sceneTLASCapacity;
                const NriAccelerationStructureBuildDesc capacityDescC = capacityDesc.toNri();
                tlasSizes = nriGetAccelerationStructureBuildSizes(m_device.handle(), &capacityDescC);

                m_tlasBuffer = m_device.createBuffer(nri::BufferDesc{
                    .size = tlasSizes.accelerationStructureSize,
                    .usage = NRI_BUFFER_USAGE_ACCELERATION_STRUCTURE
                });

                const NriAccelerationStructureDesc tlasDesc{
                    .type = NRI_ACCELERATION_STRUCTURE_TOP_LEVEL,
                    .storageBuffer = m_tlasBuffer.handle(),
                    .bufferOffset = 0,
                    .size = tlasSizes.accelerationStructureSize
                };
                NriAccelerationStructure rawTlas = nullptr;
                nri::checkResult(nriCreateAccelerationStructure(m_device.handle(), &tlasDesc, &rawTlas), "nriCreateAccelerationStructure");
                m_sceneTLAS = nri::AccelerationStructure(rawTlas);

                m_tlasScratchBuffer = m_device.createBuffer(nri::BufferDesc{
                    .size = tlasSizes.buildScratchSize,
                    .usage = NRI_BUFFER_USAGE_ACCELERATION_STRUCTURE_SCRATCH
                });

                // Register TLAS into Descriptor Heap ONLY when newly created or resized
                m_tlasHeapSlot = nriRegisterAccelerationStructure(m_resourceHeap.handle(), m_sceneTLAS.handle(), m_tlasHeapSlot);
                m_tlasHeapIndex = m_tlasHeapSlot;
            }
        }

        // 4. Update UBO flags (ready for updateUniformBuffer!)
        uniformData.tlasDeviceAddress = tlasRef();
        uniformData.tlasHeapIndex = m_tlasHeapIndex;
        uniformData.enableRTShadows = getRayTracedShadowsActive() ? 1 : 0;
        uniformData.enableRTReflections = (m_rayTracingEnabled && m_rayTracingReflections) ? 1 : 0;

        m_hasTLASBuild = true;
    }

    void Renderer::manageBlasResidency()
    {
        const uint64_t frame = m_gpuScene.GetCullingFrame();

        // 1. Evicted BLAS a traced instance needs again: a new structure, built in a frame under the build budget (its instances
        //    trace from the TLAS after that build).
        for (uint32_t blasId = 0; blasId < m_blasSources.size(); ++blasId)
        {
            BlasSource& source = m_blasSources[blasId];
            if (!source.valid || !source.evicted || m_gpuScene.GetMeshLastTracedFrame(source.meshSlot) != frame)
                continue;
            if (source.streamingId != UINT32_MAX)
            {
                // Streamed geometry: from its leaf cut now, into a structure made when the build is recorded.
                source.evicted = false;
                --m_evictedBlasCount;
                m_blasBuilds.push_back({ .blasId = blasId, .meshSlot = source.meshSlot, .isOpaque = source.isOpaque,
                                         .streamingId = source.streamingId, .absolute = true });
                continue;
            }
            BlasBuild build{ blasId, source.meshSlot, source.vertices, source.indices, source.isOpaque };
            build.fastBuild = source.fastBuild;
            const ASBuildDesc buildDesc = blasBuildDesc(build);
            const NriAccelerationStructureBuildDesc buildDescC = buildDesc.toNri();
            const nri::AccelerationStructureBuildSizes sizes = nriGetAccelerationStructureBuildSizes(m_device.handle(), &buildDescC);
            MeshBLAS& blas = m_meshBLASes[blasId];
            blas.storageBuffer = m_device.createBuffer(nri::BufferDesc{ .size = sizes.accelerationStructureSize, .usage = NRI_BUFFER_USAGE_ACCELERATION_STRUCTURE });
            const NriAccelerationStructureDesc asDesc{
                .type = NRI_ACCELERATION_STRUCTURE_BOTTOM_LEVEL,
                .storageBuffer = blas.storageBuffer.handle(),
                .bufferOffset = 0,
                .size = sizes.accelerationStructureSize
            };
            NriAccelerationStructure rawBlas = nullptr;
            nri::checkResult(nriCreateAccelerationStructure(m_device.handle(), &asDesc, &rawBlas), "nriCreateAccelerationStructure");
            blas.as = nri::AccelerationStructure(rawBlas);
            blas.serial = ++m_blasSerial; // (compaction results measured before the eviction match no more)
            source.evicted = false;
            --m_evictedBlasCount;
            m_blasBuilds.push_back(build);
        }

        // 2. Over the ray tracing budget: judged once per memory sample (the committed bytes are measured again before the next
        //    pass), down to 90% of the budget.
        const MemoryCategoryStats& rayTracing = GetMemoryCategory(MemoryCategory::RayTracing);
        if (rayTracing.Budget == 0 || rayTracing.Committed <= rayTracing.Budget || m_blasEvictionSample == m_memorySampleCount)
            return;
        m_blasEvictionSample = m_memorySampleCount;

        std::unordered_set<uint32_t> pendingBuilds;
        for (const BlasBuild& build : m_blasBuilds)
            pendingBuilds.insert(build.blasId);
        std::vector<std::pair<uint64_t, uint32_t>> candidates; // (last traced frame, BLAS id)
        for (uint32_t blasId = 0; blasId < m_blasSources.size(); ++blasId)
        {
            const BlasSource& source = m_blasSources[blasId];
            if (!source.valid || source.evicted || !m_meshBLASes[blasId].as || pendingBuilds.contains(blasId))
                continue;
            const uint64_t lastTraced = m_gpuScene.GetMeshLastTracedFrame(source.meshSlot);
            if (lastTraced + BlasEvictionFrames < frame)
                candidates.emplace_back(lastTraced, blasId);
        }
        std::sort(candidates.begin(), candidates.end());

        uint64_t excess = rayTracing.Committed - rayTracing.Budget / 10 * 9;
        uint32_t evicted = 0;
        uint64_t freed = 0;
        for (const auto& [lastTraced, blasId] : candidates)
        {
            if (freed >= excess)
                break;
            MeshBLAS& blas = m_meshBLASes[blasId];
            freed += blas.storageBuffer ? blas.storageBuffer.getSize() : 0;
            // Out of this frame's TLAS; frames in flight may still trace it (as for a compaction's old BLAS).
            m_gpuScene.SetMeshBlas(m_blasSources[blasId].meshSlot, 0);
            {
                std::scoped_lock lock(m_deferredReleasesMutex);
                m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT + 1, std::move(blas) });
            }
            blas = MeshBLAS{};
            m_blasSources[blasId].evicted = true;
            ++m_evictedBlasCount;
            if (m_blasSources[blasId].streamingId != UINT32_MAX)
                m_geometryStreamer.OnBlasEvicted(m_blasSources[blasId].streamingId);
            ++evicted;
        }
        if (evicted > 0)
            NOX_CORE_INFO("Ray tracing memory over budget ({} of {} MB): {} BLAS of meshes not traced recently evicted ({} MB)",
                          rayTracing.Committed >> 20, rayTracing.Budget >> 20, evicted, freed >> 20);
    }

    void Renderer::BuildSceneAccelerationStructure(nri::CommandBuffer& cmd)
    {
        // Host instance writes -> AS build read, build, AS build write -> shader read.
        const NriAccelerationStructureBuildDesc tlasDescC = m_tlasBuildDesc.toNri();
        nriCmdAccelerationStructureBarrier(cmd.handle(), NRI_AS_BARRIER_TRANSFER_TO_BUILD);
        nriCmdBuildAccelerationStructure(cmd.handle(), &tlasDescC, m_tlasScratchBuffer.getDeviceAddress(), m_sceneTLAS.handle());
        nriCmdAccelerationStructureBarrier(cmd.handle(), NRI_AS_BARRIER_BUILD_TO_SHADER_READ);
    }

    void Renderer::readBlasCompactedSizes(uint32_t frameSlot)
    {
        std::vector<BlasCompactionQuery> queries = std::exchange(m_blasCompactionQueries[frameSlot], {});
        if (queries.empty())
            return;

        std::vector<uint64_t> sizes(queries.size());
        if (!m_blasCompactionQueryPools[frameSlot].getResults(0, sizes))
            return;

        for (size_t index = 0; index < queries.size(); ++index)
        {
            const BlasCompactionQuery& query = queries[index];
            // Unloaded (or its id reused) meanwhile, or nothing to gain.
            if (query.blasId >= m_meshBLASes.size() || m_meshBLASes[query.blasId].serial != query.serial || !m_meshBLASes[query.blasId].as)
                continue;
            if (sizes[index] == 0 || sizes[index] >= m_meshBLASes[query.blasId].as.getSize())
                continue;

            BlasCompaction compaction{ .blasId = query.blasId, .meshSlot = query.meshSlot };
            compaction.compacted.storageBuffer = m_device.createBuffer(nri::BufferDesc{
                .size = sizes[index],
                .usage = NRI_BUFFER_USAGE_ACCELERATION_STRUCTURE
            });
            const NriAccelerationStructureDesc asDesc{
                .type = NRI_ACCELERATION_STRUCTURE_BOTTOM_LEVEL,
                .storageBuffer = compaction.compacted.storageBuffer.handle(),
                .bufferOffset = 0,
                .size = sizes[index]
            };
            NriAccelerationStructure rawAs = nullptr;
            nri::checkResult(nriCreateAccelerationStructure(m_device.handle(), &asDesc, &rawAs), "nriCreateAccelerationStructure");
            compaction.compacted.as = nri::AccelerationStructure(rawAs);
            compaction.compacted.serial = query.serial;
            m_blasCompactions.push_back(std::move(compaction));
        }
    }

    void Renderer::readCullStats(uint32_t frameSlot)
    {
        if (!std::exchange(m_cullStatsPending[frameSlot], false))
            return;

        const auto* counts = static_cast<const shaderio::CullCounts*>(m_cullStatsBuffers[frameSlot].map(0, sizeof(shaderio::CullCounts)));
        m_visibleInstanceCount = 0;
        m_lateCandidateCount = 0;
        for (uint32_t drawCount : counts->drawCount)
            m_visibleInstanceCount += drawCount;
        for (uint32_t drawCount : counts->lateDrawCount)
            m_lateCandidateCount += drawCount;
        m_lateDrawnCount = counts->lateDrawn;
        m_visibleTriangleCount = counts->visibleTriangles + counts->lateTriangles;
        m_cullStatsBuffers[frameSlot].unmap();
    }

    void Renderer::readClusterStats(uint32_t frameSlot)
    {
        if (!std::exchange(m_clusterStatsPending[frameSlot], false))
            return;

        m_clusterStats = *static_cast<const shaderio::ClusterStats*>(m_clusterStatsReadback[frameSlot].map(0, sizeof(shaderio::ClusterStats)));
        m_clusterStatsReadback[frameSlot].unmap();
    }

    bool Renderer::RegisterVirtualTexture(Texture2D& tail, const CookedTextureHeader& header)
    {
        // The buffers every virtual texture shares, with the first one (UniformBufferObject's references stay 0 until then).
        if (!m_virtualPageTable)
        {
            m_virtualPageTable = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(uint32_t) * uint64_t(shaderio::VirtualTileCapacity),
                                                                         .usage = NRI_BUFFER_USAGE_STORAGE_STATIC });
            m_virtualTileStamps = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(uint32_t) * uint64_t(shaderio::VirtualTileCapacity),
                                                                          .usage = NRI_BUFFER_USAGE_STORAGE_STATIC });
            m_virtualTextureTable = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::GpuVirtualTexture) * uint64_t(shaderio::MipFeedbackSlots),
                                                                            .usage = NRI_BUFFER_USAGE_STORAGE_STATIC });
        }
        const uint32_t slot = tail.GetDescriptorIndexSlot();
        if (!m_virtualTextures.Register(slot, header))
            return false;
        s_VirtualTextureSlots.insert(slot);
        InvalidateTextureDescriptorSlots({ slot }); // materials pick up the flagged index
        return true;
    }

    void Renderer::UnregisterVirtualTexture(uint32_t slot)
    {
        if (!s_VirtualTextureSlots.erase(slot))
            return;
        m_virtualTextures.Unregister(slot);
        InvalidateTextureDescriptorSlots({ slot });
    }

    bool Renderer::StreamsGeometryPages()
    {
        return s_Instance && s_Instance->m_geometryStreamer.IsEnabled();
    }

    void Renderer::readGeometryFeedback(uint32_t frameSlot)
    {
        if (!std::exchange(m_geometryFeedbackPending[frameSlot], false))
            return;
        const auto* feedback = static_cast<const shaderio::GeometryStreamingFeedback*>(
            m_geometryFeedbackReadback[frameSlot].map(0, sizeof(shaderio::GeometryStreamingFeedback)));
        m_geometryStreamer.ApplyFeedback(*feedback, m_sceneFrameCounter);
        m_geometryFeedbackReadback[frameSlot].unmap();
    }

    void Renderer::stageGeometryPatch(GeometryPatchTarget target, uint64_t destination, const void* data, uint64_t size)
    {
        if (size == 0)
            return;
        const uint64_t source = m_geometryPatchData.size();
        m_geometryPatchData.resize(source + size);
        memcpy(m_geometryPatchData.data() + source, data, size);
        m_geometryPatches.push_back({ target, destination, source, size });
    }

    void Renderer::prepareGeometryPatches(uint32_t frameSlot)
    {
        m_geometryDrawPatchRegions[frameSlot].clear();
        m_geometryPagePatchRegions[frameSlot].clear();
        m_virtualPagePatchRegions[frameSlot].clear();
        m_virtualTexturePatchRegions[frameSlot].clear();
        if (m_geometryPatches.empty())
            return;

        // The slot's previous submission is done (the caller waited for it): its staging buffer can be rewritten or replaced.
        const uint64_t bytes = m_geometryPatchData.size();
        nri::Buffer& staging = m_geometryPatchStaging[frameSlot];
        if (!staging || staging.getSize() < bytes)
            staging = m_device.createBuffer(nri::BufferDesc{ .size = std::max<uint64_t>(bytes + bytes / 2, 64 * 1024), .usage = NRI_BUFFER_USAGE_STAGING });
        memcpy(staging.map(0, bytes), m_geometryPatchData.data(), bytes);
        staging.unmap();
        for (const GeometryPatch& patch : m_geometryPatches)
        {
            std::vector<nri::BufferCopyRegion>* regions = nullptr;
            switch (patch.Target)
            {
            case GeometryPatchTarget::Draws: regions = &m_geometryDrawPatchRegions[frameSlot]; break;
            case GeometryPatchTarget::Pages: regions = &m_geometryPagePatchRegions[frameSlot]; break;
            case GeometryPatchTarget::VirtualPages: regions = &m_virtualPagePatchRegions[frameSlot]; break;
            case GeometryPatchTarget::VirtualTextures: regions = &m_virtualTexturePatchRegions[frameSlot]; break;
            }
            regions->push_back({ .srcOffset = patch.Source, .dstOffset = patch.Destination, .size = patch.Size });
        }
        m_geometryPatchData.clear();
        m_geometryPatches.clear();
    }

    void Renderer::createGeometryStreamingPipelines()
    {
        nri::PipelineDesc desc{};
        desc.type = NRI_PIPELINE_COMPUTE;
        desc.shaders.push_back({ NRI_SHADER_STAGE_COMPUTE, "computeMain", "assets/shaders/GeometryStreamingFeedback.slang" });
        m_geometryFeedbackPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
        desc.shaders.front().sourcePath = "assets/shaders/ClusterIndices.slang";
        m_clusterIndicesPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::readMipFeedback(uint32_t frameSlot)
    {
        if (!std::exchange(m_mipFeedbackPending[frameSlot], false))
            return;

        const auto* feedback = static_cast<const uint32_t*>(m_mipFeedbackReadback[frameSlot].map(0, MipFeedbackBytes));
        m_mipFeedback.assign(feedback, feedback + shaderio::MipFeedbackSlots);
        // The virtual texture tiles the same pixels asked for, after the mips.
        m_virtualTextures.ApplyFeedback(*reinterpret_cast<const shaderio::VirtualTextureFeedback*>(feedback + shaderio::MipFeedbackSlots));
        m_mipFeedbackReadback[frameSlot].unmap();
        ++m_mipFeedbackSerial;
    }

    void Renderer::ReadbackTexture(Ref<Texture2D> texture, TextureReadbackCallback done)
    {
        if (!texture || !done || texture->GetWidth() == 0 || texture->GetHeight() == 0)
            return;
        TextureReadback readback;
        readback.Width = texture->GetWidth();
        readback.Height = texture->GetHeight();
        readback.Staging = m_device.createBuffer(nri::BufferDesc{
            .size = static_cast<uint64_t>(readback.Width) * readback.Height * 4,
            .usage = NRI_BUFFER_USAGE_READBACK
        });
        readback.Texture = std::move(texture);
        readback.Done = std::move(done);
        m_textureReadbacks.push_back(std::move(readback));
    }

    void Renderer::readTextureReadbacks(uint32_t frameSlot)
    {
        // This slot's previous frame has finished (the in-flight wait): its copies are complete. Taken out first, the callbacks
        // may ask for more.
        std::vector<TextureReadback> finished;
        for (auto it = m_textureReadbacks.begin(); it != m_textureReadbacks.end();)
        {
            if (it->FrameSlot == frameSlot)
            {
                finished.push_back(std::move(*it));
                it = m_textureReadbacks.erase(it);
            }
            else
                ++it;
        }
        for (TextureReadback& readback : finished)
        {
            const size_t size = static_cast<size_t>(readback.Width) * readback.Height * 4;
            std::vector<uint8_t> pixels;
            if (const void* mapped = readback.Staging.map(0, size))
            {
                pixels.assign(static_cast<const uint8_t*>(mapped), static_cast<const uint8_t*>(mapped) + size);
                readback.Staging.unmap();
            }
            readback.Done(std::move(pixels), readback.Width, readback.Height);
        }
    }

    void Renderer::readInspectionProbe(uint32_t frameSlot)
    {
        if (!m_inspectionProbePending[frameSlot])
            return;
        m_inspectionProbePending[frameSlot] = 0;

        void* mappedMemory = m_inspectionProbeBuffers[frameSlot].map(0, sizeof(float) * 4);
        if (!mappedMemory)
            return;
        memcpy(&m_inspectionProbeValue, mappedMemory, sizeof(float) * 4);
        m_inspectionProbeBuffers[frameSlot].unmap();
        m_inspectionProbeValid = true;
    }

    void Renderer::RequestRaycast(const glm::dvec3& origin, const glm::vec3& direction, float maxDistance, RaycastCallback callback)
    {
        PendingRaycast pending;
        pending.Origin = origin;
        pending.Ray.direction = glm::length(direction) > 1e-8f ? glm::normalize(direction) : glm::vec3(0.0f, -1.0f, 0.0f);
        pending.Ray.maxDistance = std::max(maxDistance, 0.0f);
        pending.Ray.hitDistance = -1.0f;
        pending.Callback = std::move(callback);
        m_raycastQueue.push_back(std::move(pending));
    }

    void Renderer::createEmissiveGridPipelines()
    {
        // (what the rays sample emissive triangles with)
        nri::PipelineDesc desc{};
        desc.type = NRI_PIPELINE_COMPUTE;
        desc.shaders.push_back({ NRI_SHADER_STAGE_COMPUTE, "buildMain", "assets/shaders/EmissiveLightGrid.slang" });
        m_emissiveGridPipeline = createRayTracingHelper(desc);
        desc.shaders.front().entryPoint = "trianglesMain";
        m_emissiveTrianglesPipeline = createRayTracingHelper(desc);
        desc.shaders.front().entryPoint = "scanMain";
        m_emissiveScanPipeline = createRayTracingHelper(desc);
    }

    void Renderer::createEditorRaycastPipeline(bool forceCompile)
    {
        createRayTracingPass(RayTracingPass::EditorRaycast, forceCompile);
    }

    void Renderer::readRaycastResults(uint32_t frameSlot)
    {
        if (frameSlot >= m_raycastsInFlight.size() || m_raycastsInFlight[frameSlot].empty())
            return;
        std::vector<RaycastCallback> callbacks = std::move(m_raycastsInFlight[frameSlot]);
        m_raycastsInFlight[frameSlot].clear();
        std::vector<shaderio::EditorRay> rays(callbacks.size());
        const uint64_t bytes = sizeof(shaderio::EditorRay) * rays.size();
        memcpy(rays.data(), m_raycastBuffers[frameSlot].map(0, bytes), bytes);
        m_raycastBuffers[frameSlot].unmap();
        for (size_t index = 0; index < callbacks.size(); ++index)
        {
            const float distance = rays[index].hitDistance;
            if (callbacks[index])
                callbacks[index](distance >= 0.0f, distance);
        }
    }

    void Renderer::readPickResult(uint32_t frameSlot)
    {
        PickRequest& request = m_pickerReadbackRequests[frameSlot];
        if (!request.active)
            return;
        request.active = false;

        const size_t pixelCount = static_cast<size_t>(request.width) * request.height;
        if (pixelCount == 0)
            return;

        void* mappedMemory = m_pickerStagingBuffers[frameSlot].map(0, pixelCount * sizeof(int32_t));
        if (!mappedMemory)
            return;

        const int32_t* pixels = static_cast<const int32_t*>(mappedMemory);
        m_pickResult.request = request;
        m_pickResult.pixels.assign(pixels, pixels + pixelCount);
        m_pickerStagingBuffers[frameSlot].unmap();

        m_pickResult.hasDepth = false;
        const size_t patchCount = static_cast<size_t>(request.patchWidth) * request.patchHeight;
        if (patchCount > 0 && patchCount * sizeof(float) <= 1024 && frameSlot < m_pickerDepthStagingBuffers.size() && m_pickerDepthStagingBuffers[frameSlot])
        {
            void* depthMemory = m_pickerDepthStagingBuffers[frameSlot].map(0, patchCount * sizeof(float));
            if (depthMemory)
            {
                const float* values = static_cast<const float*>(depthMemory);
                m_pickResult.depthPatch.assign(values, values + patchCount);
                m_pickResult.hasDepth = true;
                m_pickerDepthStagingBuffers[frameSlot].unmap();
            }
        }
    }

    bool Renderer::getPickedDepth(int32_t& x, int32_t& y, float& depth, int32_t radius) const
    {
        if (!m_pickResult.hasDepth)
            return false;
        const PickRequest& request = m_pickResult.request;

        auto at = [&](int32_t px, int32_t py) -> float
        {
            const int32_t localX = px - request.patchX;
            const int32_t localY = py - request.patchY;
            if (localX < 0 || localY < 0 || localX >= static_cast<int32_t>(request.patchWidth) || localY >= static_cast<int32_t>(request.patchHeight))
                return 0.0f;
            return m_pickResult.depthPatch[static_cast<size_t>(localY) * request.patchWidth + localX];
        };

        x = request.x;
        y = request.y;
        depth = at(x, y);
        if (depth > 0.0f || radius <= 0)
            return true;

        // Nothing drawn under the cursor: the closest drawn pixel nearby (the silhouette of an object the cursor just missed).
        int32_t bestDistance = radius * radius + 1;
        for (int32_t dy = -radius; dy <= radius; ++dy)
        {
            for (int32_t dx = -radius; dx <= radius; ++dx)
            {
                const int32_t distance = dx * dx + dy * dy;
                if (distance >= bestDistance)
                    continue;
                const float candidate = at(request.x + dx, request.y + dy);
                if (candidate > 0.0f)
                {
                    bestDistance = distance;
                    x = request.x + dx;
                    y = request.y + dy;
                    depth = candidate;
                }
            }
        }
        return true;
    }

    int32_t Renderer::getPickedEntityID() const
    {
        return m_pickResult.pixels.empty() ? -1 : m_pickResult.pixels.front();
    }

    std::vector<int32_t> Renderer::getPickedEntityIDs() const
    {
        std::vector<int32_t> uniqueIDs;
        std::unordered_set<int32_t> seen;
        for (int32_t id : m_pickResult.pixels)
        {
            if (id >= 0 && seen.insert(id).second)
                uniqueIDs.push_back(id);
        }
        return uniqueIDs;
    }

    std::vector<char> Renderer::readFile(const std::string& filename)
    {
        std::ifstream file(filename, std::ios::ate | std::ios::binary);
        if (!file.is_open())
        {
            throw std::runtime_error("failed to open file!");
        }
        std::vector<char> buffer(file.tellg());
        file.seekg(0, std::ios::beg);
        file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        file.close();
        return buffer;
    }

    void Renderer::InitNoxUI(NoxUI::UIViewportManager* viewportManager)
    {
        if (m_noxUIInitialized)
            ShutdownNoxUI();
        if (!m_device || !m_resourceHeap || !m_samplerHeap)
            return;
        NoxUI_ImplNoxRHI_InitInfo info{};
        info.device = &m_device;
        info.resourceHeap = &m_resourceHeap;
        info.samplerHeap = &m_samplerHeap;
        info.samplerSlot = 0;
        info.colorFormat = NRI_FORMAT_SURFACE;
        info.framesInFlight = MAX_FRAMES_IN_FLIGHT;
        info.linearColorOutput = true;
        if (const char* basePath = SDL_GetBasePath())
            info.builtinShaderPath = (std::filesystem::path(basePath) / "shader_cache_noxui" / "noxui_primitives_builtin.slang").string();
        info.viewportManager = viewportManager;
        m_noxUIInitialized = NoxUI_ImplNoxRHI_Init(info);

        if (m_noxUIInitialized)
        {
            // Resolve NoxUI media paths against active project Assets/ first, then engine assets/, then raw path.
            auto resolveMediaPath = [](const std::filesystem::path& raw) -> std::filesystem::path
            {
                std::error_code ec;
                if (raw.is_absolute() && VFS::Exists(raw))
                    return raw;
                if (Project::GetActive())
                {
                    const std::filesystem::path projCand = Project::GetActiveAssetDirectory() / raw;
                    if (VFS::Exists(projCand))
                        return projCand;
                }
                if (VFS::Exists(raw))
                    return raw;
                const std::filesystem::path engCand = std::filesystem::path("assets") / raw;
                if (VFS::Exists(engCand))
                    return engCand;
                if (const char* basePath = SDL_GetBasePath())
                {
                    const std::filesystem::path exeCand = std::filesystem::path(basePath) / "assets" / raw;
                    if (VFS::Exists(exeCand))
                        return exeCand;
                }
                return raw;
            };

            struct CachedUITex { NoxUI::UITextureID id = NoxUI::kInvalidTextureID; uint32_t w = 0, h = 0; };
            auto texCache = std::make_shared<std::unordered_map<std::string, CachedUITex>>();

            NoxUI::UIImage::SetTextureLoader([resolveMediaPath, texCache](const std::string& path, NoxUI::UITextureID& outId, uint32_t& outW, uint32_t& outH) -> bool
            {
                if (path.empty())
                    return false;
                if (auto it = texCache->find(path); it != texCache->end() && it->second.id != NoxUI::kInvalidTextureID)
                {
                    outId = it->second.id;
                    outW = it->second.w;
                    outH = it->second.h;
                    return true;
                }

                const std::filesystem::path resolved = resolveMediaPath(std::filesystem::path(path));
                std::vector<char> bytes;
                if (!VFS::ReadBytes(resolved, bytes) || bytes.empty())
                    return false;

                std::string ext = resolved.extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

                if (ext == ".svg")
                {
                    NoxUI::UISvgImage svg;
                    if (!NoxUI::UISvg::RasterizeString(std::string_view(bytes.data(), bytes.size()), 512u, svg) || svg.PixelsRGBA8.empty())
                        return false;
                    outId = NoxUI::UIImage::UploadTextureRGBA8(svg.Width, svg.Height, svg.PixelsRGBA8.data(), true);
                    outW = svg.Width;
                    outH = svg.Height;
                }
                else
                {
                    int w = 0, h = 0, ch = 0;
                    unsigned char* pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()),
                                                                  static_cast<int>(bytes.size()), &w, &h, &ch, 4);
                    if (!pixels || w <= 0 || h <= 0)
                    {
                        if (pixels) stbi_image_free(pixels);
                        return false;
                    }
                    outId = NoxUI::UIImage::UploadTextureRGBA8(static_cast<uint32_t>(w), static_cast<uint32_t>(h), pixels, true);
                    outW = static_cast<uint32_t>(w);
                    outH = static_cast<uint32_t>(h);
                    stbi_image_free(pixels);
                }

                if (outId == NoxUI::kInvalidTextureID)
                    return false;
                (*texCache)[path] = CachedUITex{ outId, outW, outH };
                return true;
            });

            // A label's Font may be a file of the project: Font="Fonts/Pixel.ttf" (from the packed files in a shipped game).
            NoxUI::UIFont::SetPathResolver(resolveMediaPath);
            NoxUI::UIFont::SetBytesLoader([resolveMediaPath](const std::string& path, std::vector<uint8_t>& outBytes) -> bool
            {
                std::vector<char> bytes;
                if (!VFS::ReadBytes(resolveMediaPath(std::filesystem::path(path)), bytes))
                    return false;
                outBytes.assign(bytes.begin(), bytes.end());
                return true;
            });

            NoxUI::UILottie::SetPathResolver(resolveMediaPath);
            NoxUI::UILottie::SetBytesLoader([resolveMediaPath](const std::string& path, std::string& outBytes) -> bool
            {
                const std::filesystem::path resolved = resolveMediaPath(std::filesystem::path(path));
                return VFS::ReadText(resolved, outBytes) && !outBytes.empty();
            });
            NoxUI::UIVideo::SetPathResolver(resolveMediaPath);
#if NOX_HAS_NOXUI_FFMPEG
            NoxUI_VideoFFmpeg_Init(1920u);
#endif
        }
    }

    void Renderer::WaitDeviceIdle()
    {
        // Every queue's work done (the editor going back to the Project Manager: the frames in flight drew the project's assets).
        if (m_device)
            m_device.waitIdle();
    }

    void Renderer::ShutdownNoxUI()
    {
        if (!m_noxUIInitialized)
            return;
        if (m_device)
            m_device.waitIdle();
#if NOX_HAS_NOXUI_FFMPEG
        NoxUI_VideoFFmpeg_Shutdown();
#endif
        NoxUI::UIImage::SetTextureLoader({});
        NoxUI::UIFont::SetPathResolver({});
        NoxUI::UIFont::SetBytesLoader({});
        NoxUI::UILottie::SetPathResolver({});
        NoxUI::UILottie::SetBytesLoader({});
        NoxUI::UIVideo::SetPathResolver({});
        NoxUI_ImplNoxRHI_Shutdown();
        m_noxUIInitialized = false;
    }

    void Renderer::SubmitWorldUISurface(const NoxUI::UIDrawList* drawList, const Ref<Texture2D>& target, uint32_t viewportSlot)
    {
        if (!drawList || !target || viewportSlot == 0)
            return;
        m_worldUISurfaces.push_back(WorldUISurface{ drawList, target, viewportSlot });
    }

    void Renderer::ClearGameUISubmissions()
    {
        m_gameUILayers.clear();
        m_gameUIListsUsed = 0;
        m_worldUISurfaces.clear();
    }

    void Renderer::SubmitGameUILayer(const NoxUI::UIDrawList* drawList, const UIScreenEffect& effect)
    {
        if (drawList)
            m_gameUILayers.push_back(GameUILayer{ drawList, effect });
    }

    NoxUI::UIDrawList* Renderer::AddGameUILayer(const glm::vec2& viewport)
    {
        if (m_gameUIListsUsed == m_gameUILists.size())
            m_gameUILists.push_back(std::make_unique<NoxUI::UIDrawList>());
        NoxUI::UIDrawList* list = m_gameUILists[m_gameUIListsUsed++].get();
        list->Clear(viewport);
        SubmitGameUILayer(list, {});
        return list;
    }

    Ref<Texture2D> Renderer::CreateWorldUITexture(uint32_t width, uint32_t height)
    {
        if (!m_device || !m_resourceHeap)
            return nullptr;
        const uint32_t w = std::max(1u, width);
        const uint32_t h = std::max(1u, height);
        Ref<Texture2D> tex = CreateRef<Texture2D>(m_device.createTexture(nri::TextureDesc{
            .width = w,
            .height = h,
            .mipLevels = 1,
            .sampleCount = 1,
            .usage = static_cast<NriTextureUsage>(NRI_TEXTURE_USAGE_COLOR_ATTACHMENT | NRI_TEXTURE_USAGE_SHADER_RESOURCE),
            .format = NRI_FORMAT_SURFACE,
            .directFormat = UINT32_MAX
        }));
        if (tex && tex->GetDescriptorIndexSlot() == ~0u)
        {
            m_resourceHeap.registerTexture(*tex);
            uniformData.imageHeapIndexOffset = m_resourceHeap.getImageHeapIndexOffset();
        }
        return tex;
    }

    void Renderer::ReleaseGameUIViewportSlot(uint32_t viewportSlot)
    {
        if (m_noxUIInitialized && viewportSlot != 0)
            NoxUI_ImplNoxRHI_ReleaseViewportSlot(viewportSlot);
    }

    bool Renderer::beginNRDFrame(glm::vec2 mvScale, uint32_t frameIdx, bool resetHistory)
    {
        nri::DenoiserCommonSettings common{};
        std::memcpy(common.view, glm::value_ptr(uniformData.view), sizeof(float) * 16);
        std::memcpy(common.proj, glm::value_ptr(uniformData.nonJitteredProj), sizeof(float) * 16);
        std::memcpy(common.prevView, glm::value_ptr(uniformData.prevView), sizeof(float) * 16);
        std::memcpy(common.prevProj, glm::value_ptr(uniformData.prevProj), sizeof(float) * 16);
        common.motionVectorScale[0] = mvScale.x;
        common.motionVectorScale[1] = mvScale.y;
        // NRD's lengths are the scene's: it leaves every pixel farther than this untouched -- SIGMA's and REBLUR's last passes return
        // before writing their output there -- so it must reach past any surface, and the sky's view Z (nrd_sky_view_z, 4x this)
        // lies beyond it. NoxRHI's own default (5000) is 50 m in centimetre projects: every farther surface kept an earlier frame's
        // denoised value in the transient output (shadows sliding with the camera).
        common.denoisingRange = WorldUnits::FromMeters(shaderio::NRDDenoisingRangeMeters);
        common.frameIndex = frameIdx;
        common.resetHistory = resetHistory;
        return m_denoiser.beginFrame(common); // (once per frame: the first call's settings stand)
    }

    bool Renderer::evaluateNRDShadows(nri::CommandBuffer& cmd, NriTexture inPenumbra, NriTexture inMV, NriTexture inNormalRough,
                                      NriTexture inViewZ, NriTexture outShadow, const float lightDir[3], glm::vec2 mvScale,
                                      uint32_t frameIdx, bool resetHistory)
    {
        if (!m_denoiser)
            return false;
        if (!beginNRDFrame(mvScale, frameIdx, resetHistory))
            return false;
        nri::DenoiserSigmaSettings sigma{};
        sigma.lightDirection[0] = lightDir[0];
        sigma.lightDirection[1] = lightDir[1];
        sigma.lightDirection[2] = lightDir[2];
        m_denoiser.setSigmaSettings(NRI_DENOISER_SIGMA_SHADOW, sigma);
        nri::DenoiserResourcesDesc res{};
        res.inMotionVectors = inMV;
        res.inNormalRoughness = inNormalRough;
        res.inViewZ = inViewZ;
        res.inPenumbra = inPenumbra;
        res.outShadowTranslucent = outShadow;
        res.restoreInitialState = true;
        return m_denoiser.denoise(cmd, static_cast<uint32_t>(NRI_DENOISER_SIGMA_SHADOW), res);
    }

    bool Renderer::evaluateNRDReflections(nri::CommandBuffer& cmd, NRDReflectionDenoiser mode, NriTexture inSpec, NriTexture inMV,
                                          NriTexture inNormalRough, NriTexture inViewZ, NriTexture outSpec, glm::vec2 mvScale,
                                          uint32_t frameIdx, bool resetHistory)
    {
        if (!m_denoiser || mode == NRDReflectionDenoiser::Off)
            return false;
        if (!beginNRDFrame(mvScale, frameIdx, resetHistory))
            return false;
        const uint32_t id = (mode == NRDReflectionDenoiser::RELAX) ? NRI_DENOISER_RELAX_SPECULAR : NRI_DENOISER_REBLUR_SPECULAR;
        if (mode == NRDReflectionDenoiser::RELAX)
            m_denoiser.setRelaxSettings(id, nri::DenoiserRelaxSettings{});
        else
            m_denoiser.setReblurSettings(id, nri::DenoiserReblurSettings{});
        nri::DenoiserResourcesDesc res{};
        res.inMotionVectors = inMV;
        res.inNormalRoughness = inNormalRough;
        res.inViewZ = inViewZ;
        res.inSpecRadianceHitDist = inSpec;
        res.outSpecRadianceHitDist = outSpec;
        res.restoreInitialState = true;
        return m_denoiser.denoise(cmd, id, res);
    }

    bool Renderer::evaluateNRDDiffuseGI(nri::CommandBuffer& cmd, NRDDiffuseDenoiser mode, NriTexture inDiff, NriTexture inMV,
                                        NriTexture inNormalRough, NriTexture inViewZ, NriTexture outDiff, glm::vec2 mvScale,
                                        uint32_t frameIdx, bool resetHistory)
    {
        if (!m_denoiser || mode == NRDDiffuseDenoiser::Off)
            return false;
        if (!beginNRDFrame(mvScale, frameIdx, resetHistory))
            return false;
        const uint32_t id = (mode == NRDDiffuseDenoiser::RELAX) ? NRI_DENOISER_RELAX_DIFFUSE : NRI_DENOISER_REBLUR_DIFFUSE;
        if (mode == NRDDiffuseDenoiser::RELAX)
            m_denoiser.setRelaxSettings(id, nri::DenoiserRelaxSettings{});
        else
            m_denoiser.setReblurSettings(id, nri::DenoiserReblurSettings{});
        nri::DenoiserResourcesDesc res{};
        res.inMotionVectors = inMV;
        res.inNormalRoughness = inNormalRough;
        res.inViewZ = inViewZ;
        res.inDiffRadianceHitDist = inDiff;
        res.outDiffRadianceHitDist = outDiff;
        res.restoreInitialState = true;
        return m_denoiser.denoise(cmd, id, res);
    }

    bool Renderer::evaluateNRDDiffuseSpecular(nri::CommandBuffer& cmd, NRDDiffuseDenoiser mode, NriTexture inDiff, NriTexture inSpec,
                                              NriTexture inMV, NriTexture inNormalRough, NriTexture inViewZ, NriTexture outDiff,
                                              NriTexture outSpec, glm::vec2 mvScale, uint32_t frameIdx, bool resetHistory)
    {
        if (!m_denoiser || mode == NRDDiffuseDenoiser::Off)
            return false;
        if (!beginNRDFrame(mvScale, frameIdx, resetHistory))
            return false;
        const uint32_t id = (mode == NRDDiffuseDenoiser::RELAX) ? NRI_DENOISER_RELAX_DIFFUSE_SPECULAR : NRI_DENOISER_REBLUR_DIFFUSE_SPECULAR;
        if (mode == NRDDiffuseDenoiser::RELAX)
            m_denoiser.setRelaxSettings(id, nri::DenoiserRelaxSettings{});
        else
            m_denoiser.setReblurSettings(id, nri::DenoiserReblurSettings{});
        nri::DenoiserResourcesDesc res{};
        res.inMotionVectors = inMV;
        res.inNormalRoughness = inNormalRough;
        res.inViewZ = inViewZ;
        res.inDiffRadianceHitDist = inDiff;
        res.inSpecRadianceHitDist = inSpec;
        res.outDiffRadianceHitDist = outDiff;
        res.outSpecRadianceHitDist = outSpec;
        res.restoreInitialState = true;
        return m_denoiser.denoise(cmd, id, res);
    }

    // Inverse of proj * view, computed in double precision from the two matrices themselves. Shaders unproject the near
    // plane with it (the sky's ray direction, camera rays, world positions from depth); the reverse-Z projection makes
    // proj * view badly conditioned (entries from ~1e-5 to ~1e3), and inverting the float product lost enough digits that
    // the result changed by up to a pixel from one frame to the next while the camera moved -- steady when still, so the
    // image only jittered during camera motion.
    static glm::mat4 InvertViewProjection(const glm::mat4& proj, const glm::mat4& view)
    {
        return glm::mat4(glm::inverse(glm::dmat4(view)) * glm::inverse(glm::dmat4(proj)));
    }

    // RTXPT defaults to Donut's non-repeating R2 camera-jitter sequence because it is more stable
    // with DLSS Ray Reconstruction than the short Halton cycle previously used here.
    static glm::vec2 R2Jitter(uint32_t phase)
    {
        constexpr float g = 1.32471795724474602596f;
        constexpr float a1 = 1.0f / g;
        constexpr float a2 = 1.0f / (g * g);
        return glm::vec2(
            std::fmod(static_cast<float>(phase) * a1, 1.0f),
            std::fmod(static_cast<float>(phase) * a2, 1.0f)) - 0.5f;
    }

    glm::mat4 Renderer::ToRenderSpace(const glm::dmat4& world) const
    {
        return Math::RelativeTo(world, m_renderOrigin);
    }

    void Renderer::updateRenderOrigin(const glm::dvec3& cameraWorld)
    {
        // Large world coordinates (Engine_Architecture_Plan_2026.md §5.14a; Flax's LargeWorlds origin chunks): the origin moves only
        // once the camera is a whole step away along some axis, onto the step grid point nearest the camera -- the shift is a multiple
        // of the step, exact in float, and moving back and forth across a boundary does not move it every frame. Vertically too (a
        // flight, space): what works from a height -- the atmosphere's altitude, height fog, the cloud shadows, the ground grid -- is
        // given the origin's height on the CPU (skyViewerAltitudeKm, the aerial perspective's altitude, the fog's base, the cloud
        // shadow map's centre, the grid's plane).
        const double step = static_cast<double>(WorldUnits::FromMeters(RenderOriginStepMeters));
        const glm::dvec3 offset = glm::abs(cameraWorld - m_renderOrigin);
        if (std::max({ offset.x, offset.y, offset.z }) <= step)
            return;
        const glm::dvec3 origin = glm::round(cameraWorld / step) * step;
        // A position relative to the old origin plus this is the same position relative to the new one.
        const glm::vec3 shift = glm::vec3(m_renderOrigin - origin);
        m_renderOrigin = origin;
        m_gpuScene.SetRenderOrigin(origin);

        // Temporal state that holds positions in the GPU's world space (last frame's camera and view, which become this frame's
        // previous ones in BeginScene): moved over, so reprojection and motion vectors see no jump.
        const glm::mat4 toOldSpace = glm::translate(glm::mat4(1.0f), -shift);
        m_currentView = m_currentView * toOldSpace;
        m_prevView = m_prevView * toOldSpace;
        m_pathTracerPrevView = m_pathTracerPrevView * toOldSpace;
        m_currentCameraWorldPos += shift;
        m_prevCameraWorldPos += shift;
        m_prevPrevCameraWorldPos += shift;
        // The ReSTIR reservoirs hold sample positions in the old space: they start over (one frame of fresh samples; moving every
        // stored sample is not worth it for a step that comes at most once a kilometre). DDGI keeps its probes (updateDDGIVolume
        // places the cascades by world position), the screen-space histories reproject through the moved previous view.
        m_renderGraph.ResetHistory("ReSTIR GI Reservoirs");
        m_renderGraph.ResetHistory("ReSTIR DI Reservoirs");
        m_renderGraph.ResetHistory("ReSTIR PT Reservoirs");
        NOX_CORE_INFO("Render origin moved to ({:.0f}, {:.0f}, {:.0f}) m", origin.x / WorldUnits::PerMeter(), origin.y / WorldUnits::PerMeter(),
                      origin.z / WorldUnits::PerMeter());
    }

    void Renderer::BeginScene(const Camera& camera, const glm::dmat4& cameraWorldMatrix)
    {
        m_orthographic = camera.GetProjection()[2][3] == 0.0f;
        if (m_lastSceneFrameCounter != m_sceneFrameCounter)
            updateRenderOrigin(glm::dvec3(cameraWorldMatrix[3]));
        // The view must not inherit scale from the entity hierarchy: rigid camera transform only. In the GPU's world space.
        glm::mat4 transform(1.0f);
        transform[0] = glm::vec4(glm::normalize(glm::vec3(cameraWorldMatrix[0])), 0.0f);
        transform[1] = glm::vec4(glm::normalize(glm::vec3(cameraWorldMatrix[1])), 0.0f);
        transform[2] = glm::vec4(glm::normalize(glm::vec3(cameraWorldMatrix[2])), 0.0f);
        transform[3] = glm::vec4(ToRenderSpace(glm::dvec3(cameraWorldMatrix[3])), 1.0f);

        // DLSS/DLAA cannot function without jitter, so it's forced on whenever DLSS will actually
        // evaluate this frame - matching the exact gate in RecordCommandBuffer's evaluateDLSS() call,
        // not just "DLSS enabled" (mode == Off means evaluateDLSS never runs, so jitter shouldn't
        // either - the "Camera Subpixel Jitter" toggle only has an effect while DLSS is genuinely off).
        const bool enableJitter =
            !m_orthographic && // the jitter offsets the projection's perspective terms, which an ortho projection does not have
            (m_cameraJitterEnabled || isTAAActive() || doesUpscalerNeedJitter())
            && m_viewportSize.width > 0
            && m_viewportSize.height > 0;

        // Must run before anything this frame touches a render-resolution-dependent texture (G-buffer,
        // depth, entity, scene targets) - BeginScene runs during OnUpdate(), strictly before
        // OnImGuiRender() draws the Viewport window's ImGui::Image(), so applying a pending DLSS
        // enable/mode change here (rather than synchronously inside the Settings checkbox callback)
        // guarantees resources are never destroyed mid-ImGui-frame after already being referenced.
        applyPendingRenderResolutionIfNeeded();

        // Only advance temporal state once per frame (ignores secondary calls like OnOverlayRender)
        if (m_lastSceneFrameCounter != m_sceneFrameCounter)
        {
            m_lastSceneFrameCounter = m_sceneFrameCounter;
            const glm::vec3 newCameraWorldPos = glm::vec3(transform[3]);

            if (m_isFirstFrame)
            {
                m_prevView = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, -1.0f)) * glm::inverse(transform);
                m_prevNonJitteredProj = camera.GetProjection();
                m_prevPrevCameraWorldPos = newCameraWorldPos;
                m_prevCameraWorldPos = newCameraWorldPos;
                m_currentCameraWorldPos = newCameraWorldPos;
                m_isFirstFrame = false;
            }
            else
            {
                m_prevView = m_currentView;
                m_prevNonJitteredProj = m_currentNonJitteredProj;
                m_prevPrevCameraWorldPos = m_prevCameraWorldPos;
                m_prevCameraWorldPos = m_currentCameraWorldPos;
            }

            m_currentView = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, -1.0f)) * glm::inverse(transform);
            m_currentNonJitteredProj = camera.GetProjection();
            m_currentCameraWorldPos = newCameraWorldPos;

            // Same camera cache as the EditorCamera overload (DLSS / Ray Reconstruction inputs). Camera looks down -Z.
            m_cameraPosition = newCameraWorldPos;
            m_cameraRight = glm::vec3(transform[0]);
            m_cameraUp = glm::vec3(transform[1]);
            m_cameraForward = -glm::vec3(transform[2]);
            if (m_currentNonJitteredProj[2][3] != 0.0f)
            {
                // Reverse-Z infinite perspective: [1][1] = 1 / tan(fovY / 2), [3][2] = near.
                m_cameraFOV = glm::degrees(2.0f * std::atan(1.0f / m_currentNonJitteredProj[1][1]));
                m_cameraNear = m_currentNonJitteredProj[3][2];
            }

            m_prevJitter = m_currentJitter;
            if (enableJitter)
            {
                ++m_jitterPhase;
                m_currentJitter = R2Jitter(m_jitterPhase);
            }
            else
            {
                m_currentJitter = glm::vec2(0.0f);
            }
        }

        // Apply subpixel jitter to the rasterization projection matrix
        glm::mat4 rasterProj = m_currentNonJitteredProj;
        if (enableJitter)
        {
            // The jitter is a pixel offset of the render resolution (x right, y down) -- what DLSS is told. The viewport is
            // flipped (RGViewport::FlippedY): NDC y points up, so a pixel offset down is a negative NDC y offset.
            float deltaNdcX = (2.0f * m_currentJitter.x) / static_cast<float>(m_renderSize.width);
            float deltaNdcY = (-2.0f * m_currentJitter.y) / static_cast<float>(m_renderSize.height);
            rasterProj[2][0] += deltaNdcX;
            rasterProj[2][1] += deltaNdcY;
        }

        uniformData.proj = rasterProj;
        uniformData.view = m_currentView;
        uniformData.nonJitteredProj = m_currentNonJitteredProj;
        uniformData.prevProj = m_prevNonJitteredProj;
        uniformData.prevView = m_prevView;
        uniformData.invViewProj = InvertViewProjection(uniformData.proj, uniformData.view);
        uniformData.cameraWorldPos = glm::vec4(glm::vec3(transform[3]), 0.0f);
        uniformData.frustum = shaderio::Frustum{uniformData.proj * uniformData.view};

        // DDGI
        uniformData.enableDDGI = m_ddgiEnabled ? 1 : 0;
        uniformData.ddgiGridOrigin = glm::vec4(m_ddgiGridOrigin, static_cast<float>(m_ddgiProbeCountX));
        uniformData.ddgiGridSpacing = glm::vec4(m_ddgiGridSpacing, static_cast<float>(m_ddgiProbeCountY));
        uniformData.ddgiGridParams = glm::vec4(
            static_cast<float>(m_ddgiProbeCountZ),
            static_cast<float>(m_ddgiRaysPerProbe),
            m_ddgiHysteresis,
            m_ddgiNormalBias
        );



        uint32_t ddgiTotalProbes = getDDGIProbeCountTotal();
        uint32_t ddgiProbeRows = (ddgiTotalProbes + DDGIProbesPerRow - 1) / DDGIProbesPerRow;
        uniformData.ddgiAtlasParams = glm::vec4(
            static_cast<float>(DDGIProbesPerRow * 10),
            static_cast<float>(ddgiProbeRows * 10),
            static_cast<float>(DDGIProbesPerRow * 18),
            static_cast<float>(ddgiProbeRows * 18)
        );




        // ReSTIR GI
        uniformData.diffuseGIMode = m_diffuseGIMode;
        uniformData.restirGIReservoirBufferIndex = 0;
        uniformData.restirGINeighborOffsetsBufferIndex = 0;

        if (m_frozen)
        {
            if (!m_frozenDone)
            {
                frozenUniformData = uniformData;
                m_frozenDone = true;
            }

            uniformData.frozenProj = frozenUniformData.proj;
            uniformData.frozenView = frozenUniformData.view;
            uniformData.frozenCameraWorldPos = frozenUniformData.cameraWorldPos;
            uniformData.frozenFrustum = frozenUniformData.frustum;
        }
        else
        {
            uniformData.frozenProj = uniformData.proj;
            uniformData.frozenView = uniformData.view;
            uniformData.frozenCameraWorldPos = uniformData.cameraWorldPos;
            uniformData.frozenFrustum = uniformData.frustum;
        }

        m_renderer2D->BeginScene(m_currentNonJitteredProj * m_currentView, m_cameraForward);
    }

    void Renderer::BeginScene(const EditorCamera& camera)
    {
        m_orthographic = camera.IsOrthographic();
        if (m_lastSceneFrameCounter != m_sceneFrameCounter)
            updateRenderOrigin(camera.GetPosition());
        const glm::vec3 cameraPosition = ToRenderSpace(camera.GetPosition());
        // See comment in the other BeginScene overload - must run before this frame's Viewport
        // ImGui::Image() call, which happens during OnUpdate() -> BeginScene(), before OnImGuiRender().
        applyPendingRenderResolutionIfNeeded();

        // Camera Subpixel Jitter checkbox only matters while DLSS is genuinely off (disabled, or mode
        // == Off) - DLSS/DLAA cannot function without jitter, so it's forced on whenever evaluateDLSS()
        // will actually run this frame, matching that exact gate in RecordCommandBuffer.
        const bool enableJitter =
            !m_orthographic && // the jitter offsets the projection's perspective terms, which an ortho projection does not have
            (m_cameraJitterEnabled || isTAAActive() || doesUpscalerNeedJitter())
            && m_viewportSize.width > 0
            && m_viewportSize.height > 0;
        // Only advance temporal state once per frame (ignores secondary calls like OnOverlayRender)
        if (m_lastSceneFrameCounter != m_sceneFrameCounter)
        {
            m_lastSceneFrameCounter = m_sceneFrameCounter;
            const glm::vec3 newCameraWorldPos = cameraPosition;

            if (m_isFirstFrame)
            {
                m_prevView = camera.GetViewMatrix(m_renderOrigin);
                m_prevNonJitteredProj = camera.GetProjection();
                m_prevPrevCameraWorldPos = newCameraWorldPos;
                m_prevCameraWorldPos = newCameraWorldPos;
                m_currentCameraWorldPos = newCameraWorldPos;
                m_isFirstFrame = false;
            }
            else
            {
                m_prevView = m_currentView;
                m_prevNonJitteredProj = m_currentNonJitteredProj;
                m_prevPrevCameraWorldPos = m_prevCameraWorldPos;
                m_prevCameraWorldPos = m_currentCameraWorldPos;
            }

            m_currentView = camera.GetViewMatrix(m_renderOrigin);
            m_currentNonJitteredProj = camera.GetProjection();
            m_currentCameraWorldPos = newCameraWorldPos;

            m_cameraPosition = cameraPosition;
            m_cameraUp = camera.GetUpDirection();
            m_cameraRight = camera.GetRightDirection();
            m_cameraForward = camera.GetForwardDirection();
            m_cameraNear = camera.GetNearClip();
            m_cameraFOV = camera.GetFOV();

            // Apply subpixel jitter to the rasterization projection matrix
            m_prevJitter = m_currentJitter;
            if (enableJitter)
            {
                ++m_jitterPhase;
                m_currentJitter = R2Jitter(m_jitterPhase);
            }
            else
            {
                m_currentJitter = glm::vec2(0.0f);
            }
        }

        // Apply subpixel jitter to the rasterization projection matrix
        glm::mat4 rasterProj = m_currentNonJitteredProj;
        if (enableJitter)
        {
            // The jitter is a pixel offset of the render resolution (x right, y down) -- what DLSS is told. The viewport is
            // flipped (RGViewport::FlippedY): NDC y points up, so a pixel offset down is a negative NDC y offset.
            float deltaNdcX = (2.0f * m_currentJitter.x) / static_cast<float>(m_renderSize.width);
            float deltaNdcY = (-2.0f * m_currentJitter.y) / static_cast<float>(m_renderSize.height);
            rasterProj[2][0] += deltaNdcX;
            rasterProj[2][1] += deltaNdcY;
        }

        uniformData.proj = rasterProj;
        uniformData.view = m_currentView;
        uniformData.nonJitteredProj = m_currentNonJitteredProj;
        uniformData.prevProj = m_prevNonJitteredProj;
        uniformData.prevView = m_prevView;

        uniformData.invViewProj = InvertViewProjection(uniformData.proj, uniformData.view);
        uniformData.cameraWorldPos = glm::vec4(cameraPosition, 0.0f);
        uniformData.frustum = shaderio::Frustum{uniformData.proj * uniformData.view};
        uniformData.frameIndex = static_cast<uint32_t>(m_sceneFrameCounter);

        // DDGI
        uniformData.enableDDGI = m_ddgiEnabled ? 1 : 0;
        uniformData.ddgiGridOrigin = glm::vec4(m_ddgiGridOrigin, static_cast<float>(m_ddgiProbeCountX));
        uniformData.ddgiGridSpacing = glm::vec4(m_ddgiGridSpacing, static_cast<float>(m_ddgiProbeCountY));
        uniformData.ddgiGridParams = glm::vec4(
            static_cast<float>(m_ddgiProbeCountZ),
            static_cast<float>(m_ddgiRaysPerProbe),
            m_ddgiHysteresis,
            m_ddgiNormalBias
        );



        uint32_t ddgiTotalProbes = getDDGIProbeCountTotal();
        uint32_t ddgiProbeRows = (ddgiTotalProbes + DDGIProbesPerRow - 1) / DDGIProbesPerRow;
        uniformData.ddgiAtlasParams = glm::vec4(
            static_cast<float>(DDGIProbesPerRow * 10),
            static_cast<float>(ddgiProbeRows * 10),
            static_cast<float>(DDGIProbesPerRow * 18),
            static_cast<float>(ddgiProbeRows * 18)
        );




        // ReSTIR GI
        uniformData.diffuseGIMode = m_diffuseGIMode;
        uniformData.restirGIReservoirBufferIndex = 0;
        uniformData.restirGINeighborOffsetsBufferIndex = 0;

        if (m_frozen)
        {
            if (!m_frozenDone)
            {
                frozenUniformData = uniformData;
                m_frozenDone = true;
            }

            uniformData.frozenProj = frozenUniformData.proj;
            uniformData.frozenView = frozenUniformData.view;
            uniformData.frozenCameraWorldPos = frozenUniformData.cameraWorldPos;
            uniformData.frozenFrustum = frozenUniformData.frustum;
        }
        else
        {
            uniformData.frozenProj = uniformData.proj;
            uniformData.frozenView = uniformData.view;
            uniformData.frozenCameraWorldPos = uniformData.cameraWorldPos;
            uniformData.frozenFrustum = uniformData.frustum;
        }

        m_renderer2D->BeginScene(m_currentNonJitteredProj * m_currentView, m_cameraForward);
    }

    void Renderer::EndScene()
    {
        m_renderer2D->EndScene();
        if (!m_settingsLogFor.empty())
        {
            static constexpr const char* giNames[] = { "Environment (IBL)", "DDGI", "ReSTIR GI", "Screen Probes", "Raster Probe Volume" };
            const PostProcessSettings& post = activePostEffects();
            NOX_CORE_INFO("Renderer settings in effect ({}): quality {}, ray tracing {}, Diffuse GI {}, shadows {}; exposure {} (camera "
                          "compensation {:+.1f} EV, Manual EV100 {:.1f}; Renderer Settings: Auto Exposure {}, Exposure Compensation {:+.1f} EV); "
                          "tonemapping {}, gamma {:.2f}, IBL Ambient Scale {:.2f}; post effects from {} (bloom {}); render {} x {}, output {} x {}",
                          m_settingsLogFor, GetQualityName(GetCurrentQuality()), m_rayTracingEnabled ? "on" : "off",
                          m_diffuseGIMode < 5 ? giNames[m_diffuseGIMode] : "?", m_shadowsEnabled ? "on" : "off",
                          m_autoExposure ? "auto" : "manual", m_exposureCompensation, m_manualEV100, m_viewportAutoExposure ? "on" : "off",
                          m_viewportExposureCompensation, m_tonemapMode, m_gamma, m_scaleIBLAmbient,
                          m_hasScenePostProcess ? "the scene's Post Process Volume" : "Renderer Settings", post.Bloom ? "on" : "off",
                          m_renderSize.width, m_renderSize.height, getOutputSize().width, getOutputSize().height);
            m_settingsLogFor.clear();
        }
    }

    void Renderer::SubmitExtraView(uint32_t index, const EditorCamera& camera, nri::Extent2D size, const shaderio::PushConstantGrid* grid, bool preview,
                                   uint32_t flags)
    {
        if (!m_isEditor || index >= MaxExtraViews || size.width == 0 || size.height == 0)
            return;

        ExtraView& view = m_extraViews[index];
        if (view.UniformBuffers.empty())
        {
            for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i)
            {
                nri::Buffer uniforms = m_device.createBuffer(nri::BufferDesc{
                    .size = sizeof(shaderio::UniformBufferObject),
                    .usage = NRI_BUFFER_USAGE_UNIFORM
                });
                view.UniformBuffersMapped.push_back(uniforms.map(0, sizeof(shaderio::UniformBufferObject)));
                view.UniformBuffers.push_back(std::move(uniforms));
                view.CullViewBuffers.push_back(m_device.createBuffer(nri::BufferDesc{
                    .size = sizeof(shaderio::CullView),
                    .usage = NRI_BUFFER_USAGE_UNIFORM
                }));
            }
        }

        // A new size is a new texture; the old one stays on screen until the new one has been drawn (recordFrame swaps them).
        if (!view.Output || view.Size.width != size.width || view.Size.height != size.height)
        {
            if (view.Output && view.Output != view.Shown)
                deferTextureRelease(view.Output);
            view.Output = CreateRef<Texture2D>(m_device.createTexture(nri::TextureDesc{
                .width = size.width,
                .height = size.height,
                .mipLevels = 1,
                .sampleCount = 1,
                .usage = NRI_TEXTURE_USAGE_COLOR_ATTACHMENT,
                .format = NRI_FORMAT_SURFACE,
                .directFormat = UINT32_MAX
            }));
            if (view.Output && m_resourceHeap)
                m_resourceHeap.registerTexture(*view.Output);
            view.Size = size;
        }

        view.View = camera.GetViewMatrix(m_renderOrigin);
        view.Projection = camera.GetProjection();
        view.Position = ToRenderSpace(camera.GetPosition());
        view.NearClip = camera.GetNearClip();
        view.Orthographic = camera.IsOrthographic();
        view.HasGrid = grid != nullptr;
        if (grid)
            view.Grid = *grid;
        view.Preview = preview;
        view.Flags = flags;
        view.Submitted = true;
        if ((flags & ExtraViewNoOverlay) == 0)
            m_renderer2D->AddView(view.Projection * view.View);
    }

    void Renderer::SubmitExtraView(uint32_t index, const Camera& camera, const glm::dmat4& cameraWorldMatrix, nri::Extent2D size,
                                   float nearClip, bool orthographic, uint32_t flags)
    {
        if (!m_isEditor || index >= MaxExtraViews || size.width == 0 || size.height == 0)
            return;

        ExtraView& view = m_extraViews[index];
        if (view.UniformBuffers.empty())
        {
            for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i)
            {
                nri::Buffer uniforms = m_device.createBuffer(nri::BufferDesc{
                    .size = sizeof(shaderio::UniformBufferObject),
                    .usage = NRI_BUFFER_USAGE_UNIFORM
                });
                view.UniformBuffersMapped.push_back(uniforms.map(0, sizeof(shaderio::UniformBufferObject)));
                view.UniformBuffers.push_back(std::move(uniforms));
                view.CullViewBuffers.push_back(m_device.createBuffer(nri::BufferDesc{
                    .size = sizeof(shaderio::CullView),
                    .usage = NRI_BUFFER_USAGE_UNIFORM
                }));
            }
        }

        if (!view.Output || view.Size.width != size.width || view.Size.height != size.height)
        {
            if (view.Output && view.Output != view.Shown)
                deferTextureRelease(view.Output);
            view.Output = CreateRef<Texture2D>(m_device.createTexture(nri::TextureDesc{
                .width = size.width,
                .height = size.height,
                .mipLevels = 1,
                .sampleCount = 1,
                .usage = NRI_TEXTURE_USAGE_COLOR_ATTACHMENT,
                .format = NRI_FORMAT_SURFACE,
                .directFormat = UINT32_MAX
            }));
            if (view.Output && m_resourceHeap)
                m_resourceHeap.registerTexture(*view.Output);
            view.Size = size;
        }

        glm::mat4 transform(1.0f);
        auto safeNorm = [](const glm::vec3& v, const glm::vec3& fallback) -> glm::vec3
        {
            const float l = glm::length(v);
            return l > 1e-6f ? (v / l) : fallback;
        };
        transform[0] = glm::vec4(safeNorm(glm::vec3(cameraWorldMatrix[0]), glm::vec3(1, 0, 0)), 0.0f);
        transform[1] = glm::vec4(safeNorm(glm::vec3(cameraWorldMatrix[1]), glm::vec3(0, 1, 0)), 0.0f);
        transform[2] = glm::vec4(safeNorm(glm::vec3(cameraWorldMatrix[2]), glm::vec3(0, 0, 1)), 0.0f);
        transform[3] = glm::vec4(ToRenderSpace(glm::dvec3(cameraWorldMatrix[3])), 1.0f);

        // Reverse-Z infinite projection expects +Z forward in view space while scene cameras look along -Z (matches BeginScene).
        view.View = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, -1.0f)) * glm::inverse(transform);
        view.Projection = camera.GetProjection();
        view.Position = glm::vec3(transform[3]);
        view.NearClip = nearClip;
        view.Orthographic = orthographic;
        view.HasGrid = false;
        view.Preview = false;
        view.Flags = flags;
        view.Submitted = true;
        if ((flags & ExtraViewNoOverlay) == 0)
            m_renderer2D->AddView(view.Projection * view.View);
    }

    Ref<Texture2D> Renderer::TakeExtraViewTexture(uint32_t index)
    {
        if (index >= MaxExtraViews)
            return nullptr;
        ExtraView& view = m_extraViews[index];
        Ref<Texture2D> image = view.Shown;
        if (view.Output && view.Output != view.Shown)
            deferTextureRelease(view.Output);
        view.Output = nullptr;
        view.Shown = nullptr;
        view.Size = { 0, 0 };
        if (image)
            m_takenExtraViewImages.push_back(image);
        return image;
    }

    void Renderer::ReleaseExtraView(uint32_t index)
    {
        if (index >= MaxExtraViews)
            return;
        ExtraView& view = m_extraViews[index];
        if (view.Output)
            deferTextureRelease(view.Output);
        if (view.Shown && view.Shown != view.Output)
            deferTextureRelease(view.Shown);
        view.Output = nullptr;
        view.Shown = nullptr;
        view.Size = { 0, 0 };
        view.Submitted = false;
    }

    void Renderer::SetExtraViewLights(uint32_t index, std::span<const ExtraViewLight> lights)
    {
        if (!m_isEditor || index >= MaxExtraViews)
            return;
        ExtraView& view = m_extraViews[index];
        const uint32_t count = static_cast<uint32_t>(std::min<size_t>(lights.size(), MaxExtraViewLights));
        if (count > 0 && view.LightBuffers.empty())
        {
            constexpr uint64_t size = sizeof(shaderio::LightData) * MaxExtraViewLights;
            for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i)
            {
                nri::Buffer buffer = m_device.createBuffer(nri::BufferDesc{ .size = size, .usage = NRI_BUFFER_USAGE_UNIFORM });
                view.LightBuffersMapped.push_back(buffer.map(0, size));
                view.LightBuffers.push_back(std::move(buffer));
            }
        }
        for (uint32_t i = 0; i < count; ++i)
        {
            // As SubmitLight writes a Directional Light: no source size (a hard-edged sun), one shadow sample.
            shaderio::LightData& light = view.Lights[i];
            light = {};
            light.position = glm::vec4(0.0f, 0.0f, 0.0f, static_cast<float>(shaderio::LightType::Directional));
            light.direction = glm::vec4(glm::normalize(lights[i].Direction), 0.0f);
            light.color = glm::vec4(lights[i].Color, lights[i].Intensity);
            light.spotParams = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        }
        view.LightCount = count;
    }

    void Renderer::SetExtraViewScene(uint32_t index, const ExtraViewScene& scene)
    {
        if (!m_isEditor || index >= MaxExtraViews)
            return;
        ExtraViewScene& own = m_extraViews[index].Scene;
        own = scene;
        own.SkyLightIntensity = std::clamp(scene.SkyLightIntensity, 0.0f, 100.0f);
        own.ShadowRadius = std::max(scene.ShadowRadius, 0.0f);
    }

    void Renderer::SetExtraViewLod(uint32_t index, const ExtraViewLod& lod)
    {
        if (!m_isEditor || index >= MaxExtraViews)
            return;
        ExtraViewLod& own = m_extraViews[index].Lod;
        own = lod;
        own.ErrorPixels = std::clamp(lod.ErrorPixels, 0.0f, 64.0f);
    }

    void Renderer::updateExtraViewUniforms()
    {
        for (ExtraView& view : m_extraViews)
        {
            if (!view.Recorded)
                continue;

            // The frame's uniforms (lights, scene tables, environment, the bindless slots resolveFrameUniforms just wrote) with
            // this view's camera: no jitter, no history (previous = current), the live frustum even while culling is frozen.
            shaderio::UniformBufferObject uniforms = uniformData;
            uniforms.view = uniforms.prevView = uniforms.frozenView = view.View;
            uniforms.proj = uniforms.nonJitteredProj = uniforms.prevProj = uniforms.frozenProj = view.Projection;
            uniforms.invViewProj = InvertViewProjection(view.Projection, view.View);
            uniforms.cameraWorldPos = uniforms.frozenCameraWorldPos = glm::vec4(view.Position, 0.0f);
            uniforms.frustum = uniforms.frozenFrustum = shaderio::Frustum{ view.Projection * view.View };
            uniforms.jitterOffset = glm::vec2(0.0f);
            uniforms.prevJitterOffset = glm::vec2(0.0f);
            // (in the pixels it is drawn at: twice the height when supersampled)
            const uint32_t drawnHeight = view.Size.height * ((view.Flags & ExtraViewSupersample) != 0 && m_previewResolvePipeline ? 2u : 1u);
            // (the view's own settings when it has them: SetExtraViewLod)
            const float lodErrorPixels = view.Lod.Own ? view.Lod.ErrorPixels : m_lodErrorPixels;
            const bool lodFullDetail = view.Lod.Own ? view.Lod.FullDetail : m_lodFullDetail;
            uniforms.lodErrorThreshold = lodErrorPixels / static_cast<float>(std::max(drawnHeight, 1u));
            uniforms.lodCameraNear = view.NearClip;
            uniforms.lodFullDetail = (lodFullDetail || view.Orthographic) ? shaderio::LOD_FULL_DETAIL : 0u;
            if ((view.Flags & ExtraViewClusterLod) != 0)
                uniforms.lodFullDetail |= shaderio::LOD_SHOW_LEVELS;
            // Texture streaming feedback is shared (what a viewport or an asset preview shows is streamed in too); cluster statistics
            // are the camera's.
            uniforms.clusterStatsReference = 0;
            // The sun's shadow cascades cover the camera's view, not this one's (its forward pass keeps the RT shadow rays).
            uniforms.sunShadowCascadesReference = 0;
            uniforms.localShadowsReference = 0; // (its forward pass does not declare the atlas: the RT rays there)
            uniforms.reflectionProbesReference = 0; // (its forward pass has no probe lookup; keep it out of a preview)
            uniforms.reflectionProbeCount = 0;
            uniforms.irradianceVolumeReference = 0;
            uniforms.volumetricFogTextureIndex = 0xFFFFFFFF; // the main camera's froxels
            uniforms.localShadowLightViewsReference = 0;
            // The atlases are only read (and declared) when DDGI ran this frame.
            if (!m_frame.ddgiAdded)
                uniforms.enableDDGI = 0;
            // The screen-probe GI is the camera's pixels: another view's points would land on the wrong ones.
            uniforms.screenGITextureIndex = 0xFFFFFFFF;
            uniforms.screenGIDistanceTextureIndex = 0xFFFFFFFF;
            uniforms.screenGIPreviousTextureIndex = 0xFFFFFFFF;
            uniforms.screenGIPreviousDistanceTextureIndex = 0xFFFFFFFF;
            uniforms.ssgiTextureIndex = 0xFFFFFFFF;
            uniforms.ssgiDepthTextureIndex = 0xFFFFFFFF;
            uniforms.transparentSceneDepthTextureIndex = 0xFFFFFFFF;
            uniforms.transparentSSRDepthTextureIndex = 0xFFFFFFFF;
            // So is the air's volume (built along the camera's rays): another view's forward fog is the height fog alone.
            uniforms.aerialPerspectiveTextureIndex = 0xFFFFFFFF;
            // An asset preview stands far below the scene: its shadow rays would hit the world above, its DDGI lookups the grid's edge.
            if (view.Preview)
            {
                uniforms.enableRTShadows = 0;
                uniforms.enableDDGI = 0;
                // Nor the scene's height fog: it thickens downwards, and the stage is 10 km under the scene's ground.
                uniforms.heightFogDensity = 0.0f;
                uniforms.waterEnabled = 0;
            }
            // An asset preview keeps its own brightness (the exposure its lighting was set up for), an unlit view shows base colors
            // as they are: neither takes the scene camera's exposure.
            if (view.Preview || (view.Flags & (ExtraViewUnlit | ExtraViewClusterLod)) != 0)
                uniforms.exposure = 1.0f;
            // Its own lights in place of the scene's (SetExtraViewLights): no light of the scene is the sun any more (its cloud
            // shadow, ShaderHelpers' cloud_shadow, keys on that index) and the sky shows no light's disc. With them, the previews' own
            // environment (SetPreviewEnvironment) for its ambient light and reflections, once it has been rendered.
            if (view.LightCount > 0 && frameIndex < view.LightBuffersMapped.size())
            {
                // (the preview scene's environment when it has one: SetExtraViewScene, SetPreviewSceneEnvironment)
                const PreviewEnvironment& environment = view.Scene.SceneEnvironment && m_previewSceneEnvironment.Ready ? m_previewSceneEnvironment
                                                                                                                       : m_previewEnvironment;
                if (environment.Ready)
                {
                    uniforms.irradianceMapIndex = environment.Irradiance->GetDescriptorIndexSlot();
                    uniforms.prefilteredMapIndex = environment.Prefiltered->GetDescriptorIndexSlot();
                    uniforms.prefilteredCubeMipLevels = static_cast<float>(MipCount(SkyPrefilteredSize));
                    uniforms.brdfLutIndex = m_brdfLUT ? m_brdfLUT->GetDescriptorIndexSlot() : ~0u;
                }
                memcpy(view.LightBuffersMapped[frameIndex], view.Lights.data(), sizeof(shaderio::LightData) * view.LightCount);
                uniforms.lightDataReference = bufferReadRef(view.LightBuffers[frameIndex]);
                uniforms.lightCount = view.LightCount;
                uniforms.lightGridReference = 0; // (the grid is about the scene's lights)
                uniforms.shadowMaskLightIndex = ~0u;
                uniforms.skyDiscs = 0;
                // The scene's cloud shadow is not the preview's (its own lights have none).
                uniforms.cloudShadowTextureIndex = ~0u;
                // The preview scene (UE's Use Sky Lighting, Sky Light Intensity): the environment's light on the asset (the picture
                // behind it is scaled by Sky Light Intensity alone: PushConstantSkybox::environmentScale). Thumbnails keep the renderer's.
                if (view.Preview && view.Scene.SceneEnvironment)
                    uniforms.scaleIBLAmbient = view.Scene.SkyLighting ? view.Scene.SkyLightIntensity : 0.0f;
                // Its shadow map (addExtraViewShadowPasses): looked up for its first light as the sun's cascades are (ShadowMaps.slang).
                if (view.ShadowMap.IsValid() && frameIndex < view.ShadowCascadeBuffersMapped.size())
                {
                    shaderio::GpuShadowCascades cascades = view.ShadowCascades;
                    cascades.textureIndex[0] = m_renderGraph.GetSlotOr(view.ShadowMap, 0xFFFFFFFFu);
                    if (cascades.textureIndex[0] != 0xFFFFFFFFu)
                    {
                        memcpy(view.ShadowCascadeBuffersMapped[frameIndex], &cascades, sizeof(cascades));
                        uniforms.sunShadowCascadesReference = bufferReadRef(view.ShadowCascadeBuffers[frameIndex]);
                        uniforms.shadowMaskLightIndex = 0;
                        uniforms.contactShadowLength = 0.0f; // (the camera's contact shadows are sized for the scene)
                    }
                }
                // The shadow pass's uniforms: these, seen from the light (the cluster LOD stays this view's, so the asset shadows
                // with the triangles it is drawn with).
                if (view.ShadowMap.IsValid() && frameIndex < view.ShadowUniformBuffersMapped.size())
                {
                    shaderio::UniformBufferObject shadowUniforms = uniforms;
                    shadowUniforms.view = shadowUniforms.prevView = view.ShadowView;
                    shadowUniforms.proj = shadowUniforms.nonJitteredProj = shadowUniforms.prevProj = view.ShadowProjection;
                    shadowUniforms.invViewProj = glm::inverse(view.ShadowProjection * view.ShadowView);
                    shadowUniforms.frustum = shadowUniforms.frozenFrustum = shaderio::Frustum{ view.ShadowProjection * view.ShadowView };
                    shadowUniforms.jitterOffset = glm::vec2(0.0f);
                    shadowUniforms.prevJitterOffset = glm::vec2(0.0f);
                    shadowUniforms.clusterStatsReference = 0;
                    shadowUniforms.sunShadowCascadesReference = 0;
                    memcpy(view.ShadowUniformBuffersMapped[frameIndex], &shadowUniforms, sizeof(shaderio::UniformBufferObject));
                }
            }
            memcpy(view.UniformBuffersMapped[frameIndex], &uniforms, sizeof(shaderio::UniformBufferObject));
        }
    }

    bool Renderer::BindGpuScene(uint64_t sceneID)
    {
        // Joint matrices and morph weights are collected again every frame.
        m_boneMatrices.clear();
        m_morphWeights.clear();
        m_gpuScene.ResetMorphWeightOffsets();
        // A registry change may resolve texture paths that were missing: re-pack the materials.
        if (RefreshTextureDescriptorMisses())
            m_gpuMaterialsDirty = true;

        if (m_gpuSceneOwner == sceneID)
            return false;

        m_gpuScene.RemoveAllInstances();
        m_invalidatedMeshEntities.clear();
        m_gpuSceneOwner = sceneID;
        return true;
    }

    bool Renderer::AddMeshInstances(const glm::dmat4& world, const MeshComponent& component, const MaterialComponent* material, int32_t entityID,
                                    std::vector<uint32_t>& outInstances, std::vector<AssetHandle>& outMissingAssets, bool hidden, bool rayTracedOnly, bool editorProxy, bool distant)
    {
        if (component.Mesh == 0)
            return true;

        const AssetType type = AssetManager::GetAssetType(component.Mesh);
        if (type == AssetType::Mesh)
        {
            if (const Mesh* mesh = AssetManager::FindLoadedAsset<Mesh>(component.Mesh))
                return addSubmeshInstances(world, *mesh, component, material, entityID, outInstances, outMissingAssets, hidden, rayTracedOnly, editorProxy, distant);
        }
        else if (type == AssetType::StaticMesh)
        {
            if (const StaticMesh* mesh = AssetManager::FindLoadedAsset<StaticMesh>(component.Mesh))
                return addSubmeshInstances(world, *mesh, component, material, entityID, outInstances, outMissingAssets, hidden, rayTracedOnly, editorProxy, distant);
        }
        else
        {
            return true; // not a drawable mesh asset
        }

        outMissingAssets.push_back(component.Mesh);
        return false;
    }

    void Renderer::RemoveMeshInstances(std::span<const uint32_t> instances)
    {
        for (uint32_t instance : instances)
            m_gpuScene.RemoveInstance(instance);
    }

    void Renderer::SetMeshInstancesRayTracedOnly(std::span<const uint32_t> instances, bool rayTracedOnly)
    {
        for (uint32_t instance : instances)
            m_gpuScene.SetInstanceRayTracedOnly(instance, rayTracedOnly);
    }

    void Renderer::SetMeshInstancesHidden(std::span<const uint32_t> instances, bool hidden)
    {
        for (uint32_t instance : instances)
            m_gpuScene.SetInstanceHidden(instance, hidden);
    }

    void Renderer::SetMeshInstancesTransform(std::span<const uint32_t> instances, const glm::dmat4& world)
    {
        for (uint32_t instance : instances)
            m_gpuScene.SetTransform(instance, world);
    }

    void Renderer::SetMeshInstancesBones(std::span<const uint32_t> instances, std::span<const glm::mat4> bones)
    {
        // The entity's submeshes share its joint matrices.
        uint32_t boneMatrixOffset = GpuScene::NoBoneMatrices;
        if (!bones.empty())
        {
            boneMatrixOffset = static_cast<uint32_t>(m_boneMatrices.size());
            m_boneMatrices.insert(m_boneMatrices.end(), bones.begin(), bones.end());
        }

        for (uint32_t instance : instances)
            m_gpuScene.SetBoneMatrixOffset(instance, boneMatrixOffset);
    }

    void Renderer::SetMeshInstancesMorphWeights(std::span<const uint32_t> instances, const std::map<std::string, float>& weights)
    {
        for (uint32_t instance : instances)
        {
            const MorphTargetInfo* morphs = m_gpuScene.GetInstanceMorphs(instance);
            if (!morphs)
                continue;
            m_gpuScene.SetMorphWeightOffset(instance, static_cast<uint32_t>(m_morphWeights.size()));
            for (size_t target = 0; target < morphs->Names.size(); ++target)
            {
                const auto found = weights.find(morphs->Names[target]);
                m_morphWeights.push_back(found != weights.end() ? found->second : morphs->DefaultWeights[target]);
            }
        }
    }

    void Renderer::MarkMaterialChanged(AssetHandle material)
    {
        if (!s_Instance)
            return;

        GpuScene& gpuScene = s_Instance->m_gpuScene;
        const uint32_t slot = gpuScene.FindMaterial({ .Asset = static_cast<uint64_t>(material) });
        if (slot == GpuScene::InvalidSlot)
            return;
        if (const Material* loaded = AssetManager::FindLoadedAsset<Material>(material))
            gpuScene.UpdateMaterial(slot, PackMaterial(loaded->GetData()));
    }

    template <typename MeshAsset>
    bool Renderer::addSubmeshInstances(const glm::dmat4& world, const MeshAsset& mesh, const MeshComponent& component, const MaterialComponent* material,
                                       int32_t entityID, std::vector<uint32_t>& outInstances, std::vector<AssetHandle>& outMissingAssets, bool hidden,
                                       bool rayTracedOnly, bool editorProxy, bool distant)
    {
        // Per slot: the entity's override when it has one, the mesh's imported .nmat otherwise.
        const std::vector<AssetHandle>& meshMaterials = mesh.GetMaterialAssets();

        const uint64_t submeshTotal = mesh.GetSubMeshCount();
        const uint64_t first = std::min<uint64_t>(component.SubmeshIndex, submeshTotal);
        const uint64_t count = component.SubmeshCount == UINT32_MAX ? submeshTotal : std::max(component.SubmeshCount, 1u);
        const uint64_t last = std::min(first + count, submeshTotal);

        bool complete = true;
        for (uint64_t submesh = first; submesh < last; ++submesh)
        {
            const MeshHandle& handle = mesh.GetSubMesh(submesh);
            if (handle.gpuSceneMesh == GpuScene::InvalidSlot)
                continue;

            AssetHandle materialAsset = material && submesh < material->MaterialAssets.size() ? material->MaterialAssets[submesh] : AssetHandle(0);
            if (materialAsset == 0 && submesh < meshMaterials.size())
                materialAsset = meshMaterials[submesh];
            // An entity with material parameters draws this slot with a material record of its own (its parameters over the slot's
            // material), refreshed every frame (RefreshEntityMaterials); the others share the material's record.
            const uint32_t materialSlot = material && material->HasParameters()
                ? acquireEntityMaterial(entityID, static_cast<uint32_t>(submesh), entityMaterialData(mesh.GetMaterial(submesh), materialAsset, *material,
                                                                                                   static_cast<uint32_t>(submesh), complete, outMissingAssets))
                : acquireGpuMaterial(static_cast<uint64_t>(component.Mesh), static_cast<uint32_t>(submesh), mesh.GetMaterial(submesh),
                                     materialAsset, complete, outMissingAssets);
            outInstances.push_back(m_gpuScene.AddInstance(handle.gpuSceneMesh, materialSlot, world, entityID, hidden, rayTracedOnly, editorProxy, distant));
            if (handle.morphs)
                m_gpuScene.SetInstanceMorphs(outInstances.back(), handle.morphs);
        }
        return complete;
    }

    namespace
    {
        // The material record of one entity's slot (MaterialComponent::Parameters): apart from every asset's (the high bit).
        GpuMaterialKey EntityMaterialKey(int32_t entityID, uint32_t submesh)
        {
            return { .Asset = (1ull << 63) | static_cast<uint32_t>(entityID), .Submesh = submesh };
        }
    }

    MaterialData Renderer::entityMaterialData(const MaterialData& meshMaterial, AssetHandle materialAsset, const MaterialComponent& component,
                                              uint32_t submesh, bool& outComplete, std::vector<AssetHandle>& outMissingAssets)
    {
        // The slot's material (its .nmat once loaded, the mesh's embedded one until then), with the entity's parameters over it.
        MaterialData data = meshMaterial;
        if (materialAsset != 0 && AssetManager::IsAssetHandleValid(materialAsset))
        {
            if (const Material* loaded = AssetManager::FindLoadedAsset<Material>(materialAsset))
                data = loaded->GetData();
            else
            {
                outMissingAssets.push_back(materialAsset);
                outComplete = false;
            }
        }
        component.ApplyParameters(data, submesh);
        return data;
    }

    uint32_t Renderer::acquireEntityMaterial(int32_t entityID, uint32_t submesh, const MaterialData& data)
    {
        const GpuMaterialKey key = EntityMaterialKey(entityID, submesh);
        const shaderio::GpuMaterial packed = PackMaterial(data);
        if (const uint32_t slot = m_gpuScene.FindMaterial(key); slot != GpuScene::InvalidSlot)
        {
            m_gpuScene.UpdateMaterial(slot, packed);
            return slot;
        }
        return m_gpuScene.AddMaterial(key, packed);
    }

    template <typename MeshAsset>
    void Renderer::refreshEntityMaterials(const MeshAsset& mesh, const MeshComponent& component, const MaterialComponent& material, int32_t entityID)
    {
        const std::vector<AssetHandle>& meshMaterials = mesh.GetMaterialAssets();
        const uint64_t submeshTotal = mesh.GetSubMeshCount();
        const uint64_t first = std::min<uint64_t>(component.SubmeshIndex, submeshTotal);
        const uint64_t count = component.SubmeshCount == UINT32_MAX ? submeshTotal : std::max(component.SubmeshCount, 1u);
        const uint64_t last = std::min(first + count, submeshTotal);
        std::vector<AssetHandle> missing;
        bool complete = true;
        for (uint64_t submesh = first; submesh < last; ++submesh)
        {
            const uint32_t slot = m_gpuScene.FindMaterial(EntityMaterialKey(entityID, static_cast<uint32_t>(submesh)));
            if (slot == GpuScene::InvalidSlot)
                continue;
            AssetHandle materialAsset = submesh < material.MaterialAssets.size() ? material.MaterialAssets[submesh] : AssetHandle(0);
            if (materialAsset == 0 && submesh < meshMaterials.size())
                materialAsset = meshMaterials[submesh];
            m_gpuScene.UpdateMaterial(slot, PackMaterial(entityMaterialData(mesh.GetMaterial(submesh), materialAsset, material,
                                                                            static_cast<uint32_t>(submesh), complete, missing)));
        }
    }

    void Renderer::RefreshEntityMaterials(const MeshComponent& component, const MaterialComponent& material, int32_t entityID)
    {
        const AssetType type = AssetManager::GetAssetType(component.Mesh);
        if (type == AssetType::Mesh)
        {
            if (const Mesh* mesh = AssetManager::FindLoadedAsset<Mesh>(component.Mesh))
                refreshEntityMaterials(*mesh, component, material, entityID);
        }
        else if (type == AssetType::StaticMesh)
        {
            if (const StaticMesh* mesh = AssetManager::FindLoadedAsset<StaticMesh>(component.Mesh))
                refreshEntityMaterials(*mesh, component, material, entityID);
        }
    }

    uint32_t Renderer::acquireGpuMaterial(uint64_t meshAsset, uint32_t submesh, const MaterialData& meshMaterial, AssetHandle materialAsset,
                                          bool& outComplete, std::vector<AssetHandle>& outMissingAssets)
    {
        // The .nmat asset replaces the mesh's embedded material, which stands in until the asset is loaded.
        if (materialAsset != 0 && AssetManager::IsAssetHandleValid(materialAsset))
        {
            const GpuMaterialKey key{ .Asset = static_cast<uint64_t>(materialAsset) };
            if (const uint32_t slot = m_gpuScene.FindMaterial(key); slot != GpuScene::InvalidSlot)
                return slot;
            if (const Material* loaded = AssetManager::FindLoadedAsset<Material>(materialAsset))
                return m_gpuScene.AddMaterial(key, PackMaterial(loaded->GetData()));

            outMissingAssets.push_back(materialAsset);
            outComplete = false;
        }

        const GpuMaterialKey key{ .Asset = meshAsset, .Submesh = submesh };
        if (const uint32_t slot = m_gpuScene.FindMaterial(key); slot != GpuScene::InvalidSlot)
            return slot;
        return m_gpuScene.AddMaterial(key, PackMaterial(meshMaterial));
    }

    void Renderer::refreshGpuMaterials()
    {
        if (!m_gpuMaterialsDirty)
            return;
        m_gpuMaterialsDirty = false;

        NOX_PROFILE_SCOPE("Refresh GPU Materials");
        m_gpuScene.ForEachMaterial([this](uint32_t slot, const GpuMaterialKey& key)
        {
            const AssetHandle asset(key.Asset);
            const MaterialData* data = nullptr;
            if (key.Submesh == GpuMaterialKey::AssetMaterial)
            {
                if (const Material* material = AssetManager::FindLoadedAsset<Material>(asset))
                    data = &material->GetData();
            }
            else if (AssetManager::GetAssetType(asset) == AssetType::Mesh)
            {
                if (const Mesh* mesh = AssetManager::FindLoadedAsset<Mesh>(asset); mesh && key.Submesh < mesh->GetSubMeshCount())
                    data = &mesh->GetMaterial(key.Submesh);
            }
            else if (const StaticMesh* mesh = AssetManager::FindLoadedAsset<StaticMesh>(asset); mesh && key.Submesh < mesh->GetSubMeshCount())
            {
                data = &mesh->GetMaterial(key.Submesh);
            }

            if (data)
                m_gpuScene.UpdateMaterial(slot, PackMaterial(*data));
        });
    }

    void Renderer::SubmitLight(const glm::dmat4& worldTransform, const DirectionalLightComponent& light)
    {
        const glm::mat4 transform = ToRenderSpace(worldTransform); // (large world coordinates: the GPU's world space)
        // glTF's KHR_lights_punctual convention defines a light's direction as its local -Z axis
        // transformed to world space - the direction the light EMITS/travels (matches the Khronos
        // spec and this node's rotation directly). But every shader in this project (DeferredLighting,
        // PathTracer, ShadowMask, ReSTIR DI/GI/PT, ...) consumes light.direction.xyz directly as the
        // surface-to-light vector for NdotL and for the direction of the shadow ray toward the light -
        // exactly what the Khronos reference shader itself does via `normalize(-light.direction)`.
        // Negate here, once, at the source, so every consumer's existing (correct) usage lines up
        // instead of patching light.direction.xyz in a dozen shader files.
        glm::vec3 forward = glm::normalize(glm::vec3(transform * glm::vec4(0.0f, 0.0f, -1.0f, 0.0f)));
        glm::vec3 towardLight = -forward;

        shaderio::LightData l{};
        l.position = glm::vec4(0.0f, 0.0f, 0.0f, (float)shaderio::LightType::Directional);
        l.direction = glm::vec4(towardLight, 0.0f);
        l.color = glm::vec4(light.EffectiveColor(), light.Intensity);
        // spotParams.z: half-angle angular radius in radians; spotParams.w: shadow samples
        l.spotParams = glm::vec4(light.CastShadows ? 0.f : 1.f, 0.0f, glm::radians(glm::max(0.0f, light.AngularDiameter) * 0.5f), (float)glm::max(1u, light.ShadowSamples));

        m_lightBufferObjects.push_back(l);
        m_lightVolumetricScattering.push_back(glm::max(light.VolumetricScattering, 0.0f));
    }

    namespace
    {
        // Point and spot lights (LightData in shaderIO.h): the shaders' inverse square law is in world units, so the intensity is
        // scaled by (units per meter)^2 -- the falloff is then the one in meters in any project. It used to be in world units: in a
        // centimeter project a light was 10 000 times dimmer than in a meter one. Range follows the entity's scale (a glTF light's
        // range is in the file's meters, its node scaled into the project's units); the source radius is at least 1 cm (the
        // falloff is held there: no blow-up on a lamp's own shade).
        float PunctualIntensity(float intensity)
        {
            const float perMeter = WorldUnits::PerMeter();
            return glm::max(intensity, 0.0f) * perMeter * perMeter;
        }

        float TransformScale(const glm::mat4& transform)
        {
            return (glm::length(glm::vec3(transform[0])) + glm::length(glm::vec3(transform[1])) + glm::length(glm::vec3(transform[2]))) / 3.0f;
        }

        float SourceRadius(float radius)
        {
            return glm::max(radius, WorldUnits::FromMeters(0.01f));
        }
    }

    void Renderer::SubmitLight(const glm::dmat4& worldTransform, const PointLightComponent& light)
    {
        const glm::mat4 transform = ToRenderSpace(worldTransform); // (large world coordinates: the GPU's world space)
        glm::vec3 worldPos = glm::vec3(transform[3]);

        shaderio::LightData l{};
        l.position = glm::vec4(worldPos, (float)shaderio::LightType::Point);
        l.direction = glm::vec4(0.0f, 0.0f, 0.0f, glm::max(light.Range, 0.0f) * TransformScale(transform));
        l.color = glm::vec4(light.EffectiveColor(), PunctualIntensity(light.Intensity));
        // spotParams.z: light source radius (world units); spotParams.w: shadow samples
        l.spotParams = glm::vec4(light.CastShadows ? 0.f : 1.f, 0.0f, SourceRadius(light.Radius), (float)glm::max(1u, light.ShadowSamples));

        m_lightBufferObjects.push_back(l);
        m_lightVolumetricScattering.push_back(glm::max(light.VolumetricScattering, 0.0f));
    }

    void Renderer::SubmitLight(const glm::dmat4& worldTransform, const SpotLightComponent& light)
    {
        const glm::mat4 transform = ToRenderSpace(worldTransform); // (large world coordinates: the GPU's world space)
        glm::vec3 worldPos = glm::vec3(transform[3]);
        glm::vec3 forward = glm::normalize(glm::vec3(transform * glm::vec4(0.0f, 0.0f, -1.0f, 0.0f)));

        // glTF KHR_lights_punctual specification:
        float innerConeAngle = glm::radians(light.InnerAngle);
        float outerConeAngle = glm::radians(light.OuterAngle);

        float cosInner = glm::cos(innerConeAngle);
        float cosOuter = glm::cos(outerConeAngle);

        float lightAngleScale = 1.0f / glm::max(0.001f, cosInner - cosOuter);
        float lightAngleOffset = -cosOuter * lightAngleScale;

        shaderio::LightData l{};
        l.position = glm::vec4(worldPos, (float)shaderio::LightType::Spot);
        l.direction = glm::vec4(forward, glm::max(light.Range, 0.0f) * TransformScale(transform));
        l.color = glm::vec4(light.EffectiveColor(), PunctualIntensity(light.Intensity));
        // The cone scale is strictly positive. Its sign encodes the shadow opt-out without enlarging LightData.
        l.spotParams = glm::vec4(light.CastShadows ? lightAngleScale : -lightAngleScale, lightAngleOffset, SourceRadius(light.Radius), (float)glm::max(1u, light.ShadowSamples));

        m_lightBufferObjects.push_back(l);
        m_lightVolumetricScattering.push_back(glm::max(light.VolumetricScattering, 0.0f));
    }

    void Renderer::SubmitLight(const glm::dmat4& worldTransform, const RectLightComponent& light)
    {
        const glm::mat4 transform = ToRenderSpace(worldTransform); // (large world coordinates: the GPU's world space)
        // The entity's X / Y span the rectangle (scaled with it), it shines along its -Z.
        const glm::vec3 axisX = glm::vec3(transform[0]);
        const glm::vec3 axisY = glm::vec3(transform[1]);
        const glm::vec3 forward = -glm::vec3(transform[2]);
        const float scaleX = glm::length(axisX);
        const float scaleY = glm::length(axisY);
        const float halfWidth = 0.5f * glm::max(light.Width, 0.0f) * scaleX;
        const float halfHeight = 0.5f * glm::max(light.Height, 0.0f) * scaleY;
        if (halfWidth <= 0.0f || halfHeight <= 0.0f || glm::length(forward) < 1e-8f || light.Intensity <= 0.0f)
            return;
        const glm::vec3 front = glm::normalize(forward);
        glm::vec3 right = axisX / scaleX;
        right -= front * glm::dot(right, front); // a sheared transform: the width axis made perpendicular to the front
        if (glm::length(right) < 1e-6f)
            return;
        right = glm::normalize(right);

        shaderio::LightData l{};
        l.position = glm::vec4(glm::vec3(transform[3]), (float)shaderio::LightType::Rect);
        l.direction = glm::vec4(front, glm::max(light.Range, 0.0f) * TransformScale(transform));
        // Radiance: the light a surface gets is it times the solid angle the rectangle fills (no unit conversion).
        l.color = glm::vec4(light.EffectiveColor(), light.Intensity);
        // The half height is strictly positive. Its sign carries the shadow flag without changing the GPU layout.
        l.spotParams = glm::vec4(right * halfWidth, light.CastShadows ? halfHeight : -halfHeight);

        m_lightBufferObjects.push_back(l);
        m_lightVolumetricScattering.push_back(0.0f); // (area lights do not light the fog)
    }

    void Renderer::SubmitLight(const glm::dmat4& worldTransform, const DiscLightComponent& light)
    {
        const glm::mat4 transform = ToRenderSpace(worldTransform); // (large world coordinates: the GPU's world space)
        // A rect light's encoding (LightData), a circle: both half axes are its radius, in the entity's X / Y plane (scaled
        // by the larger of the two), shining along its -Z.
        const glm::vec3 axisX = glm::vec3(transform[0]);
        const glm::vec3 forward = -glm::vec3(transform[2]);
        const float scale = glm::max(glm::length(axisX), glm::length(glm::vec3(transform[1])));
        const float radius = glm::max(light.Radius, 0.0f) * scale;
        if (radius <= 0.0f || glm::length(forward) < 1e-8f || glm::length(axisX) < 1e-8f || light.Intensity <= 0.0f)
            return;
        const glm::vec3 front = glm::normalize(forward);
        glm::vec3 right = glm::normalize(axisX);
        right -= front * glm::dot(right, front);
        if (glm::length(right) < 1e-6f)
            return;
        right = glm::normalize(right);

        shaderio::LightData l{};
        l.position = glm::vec4(glm::vec3(transform[3]), (float)shaderio::LightType::Disc);
        l.direction = glm::vec4(front, glm::max(light.Range, 0.0f) * TransformScale(transform));
        l.color = glm::vec4(light.EffectiveColor(), light.Intensity);
        l.spotParams = glm::vec4(right * radius, light.CastShadows ? radius : -radius);

        m_lightBufferObjects.push_back(l);
        m_lightVolumetricScattering.push_back(0.0f); // (area lights do not light the fog)
    }
}

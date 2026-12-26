#include "AssetPreviewRenderer.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <unordered_set>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include "NoxCore/Animation/AnimPose.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/Material.h"
#include "NoxCore/Asset/MeshImporter.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Renderer/EditorCamera.h"
#include "NoxCore/Renderer/Mesh.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Renderer/Renderer2D.h"
#include "NoxCore/Animation/Skeleton.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/ModelInstance.h"
#include "NoxCore/Scene/Prefab.h"
#include "NoxCore/Scene/PrefabInstance.h"
#include "Panels/PreviewFloor.h"
#include "Panels/PreviewScene.h"

namespace Nox
{
    namespace
    {
        constexpr uint32_t ThumbnailSize = 192;
        // Thumbnails are drawn at this many times their size and averaged down (2 x 2 samples a pixel): the extra views have no
        // anti-aliasing of their own, and a sphere's outline drawn at 192 has stair steps.
        constexpr uint32_t ThumbnailSupersample = 2;
        // Frames a thumbnail is drawn before its image is kept: the GPU scene upload, then materials and textures settling.
        constexpr uint32_t SettleFrames = 8;
        constexpr uint32_t StreamingSettleFrames = 60;
        // Waiting for an asset to load: after this many frames a mesh is drawn with its embedded materials standing in for .nmat
        // files still loading; after the second, the asset is given up (its tile keeps the file icon).
        constexpr uint32_t StandInFrames = 120;
        constexpr uint32_t GiveUpFrames = 600;
        constexpr size_t MaxThumbnails = 512;
        // Cached thumbnails uploaded per frame (each a small synchronous upload).
        constexpr size_t DiskLoadsPerFrame = 4;
        // NTH3: lit by the preview's own lights (PreviewLighting), not the scene open when they were drawn (NTH2 files, and NTH1 ones on
        // the old grey backdrop, are drawn again).
        constexpr char CacheMagic[4] = { 'N', 'T', 'H', '3' };

        // The 8-bit texels are sRGB-encoded: averaged in linear light, so an edge between light and dark is not too dark.
        float SrgbToLinear(uint8_t value)
        {
            const float c = static_cast<float>(value) / 255.0f;
            return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }

        uint8_t LinearToSrgb(float value)
        {
            const float c = std::clamp(value, 0.0f, 1.0f);
            const float s = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
            return static_cast<uint8_t>(std::lround(s * 255.0f));
        }

        // A box filter: every factor x factor block of 4-byte texels becomes one (colour in linear light, alpha as is).
        std::vector<uint8_t> Downsample(const std::vector<uint8_t>& pixels, uint32_t width, uint32_t height, uint32_t factor)
        {
            static const auto table = []()
            {
                std::array<float, 256> values{};
                for (uint32_t i = 0; i < 256; ++i)
                    values[i] = SrgbToLinear(static_cast<uint8_t>(i));
                return values;
            }();
            const uint32_t outWidth = width / factor, outHeight = height / factor;
            const float weight = 1.0f / static_cast<float>(factor * factor);
            std::vector<uint8_t> result(static_cast<size_t>(outWidth) * outHeight * 4);
            for (uint32_t y = 0; y < outHeight; ++y)
            {
                for (uint32_t x = 0; x < outWidth; ++x)
                {
                    float sum[4] = {};
                    for (uint32_t sy = 0; sy < factor; ++sy)
                    {
                        const uint8_t* row = pixels.data() + (static_cast<size_t>(y * factor + sy) * width + x * factor) * 4;
                        for (uint32_t sx = 0; sx < factor; ++sx)
                        {
                            for (int c = 0; c < 3; ++c)
                                sum[c] += table[row[sx * 4 + c]];
                            sum[3] += static_cast<float>(row[sx * 4 + 3]);
                        }
                    }
                    uint8_t* out = result.data() + (static_cast<size_t>(y) * outWidth + x) * 4;
                    for (int c = 0; c < 3; ++c)
                        out[c] = LinearToSrgb(sum[c] * weight);
                    out[3] = static_cast<uint8_t>(std::lround(sum[3] * weight));
                }
            }
            return result;
        }

        // The preview stage: 10 km below the renderer's origin (whatever the project's unit; relative to it, so a preview keeps its
        // precision however far out the camera is: large world coordinates), thumbnails and the live preview 2 km apart.
        glm::vec3 ThumbnailStage() { return glm::vec3(0.0f, -WorldUnits::FromMeters(10000.0f), 0.0f); }
        glm::vec3 LiveStage(uint32_t slot) { return glm::vec3(WorldUnits::FromMeters(2000.0f + static_cast<float>(slot) * 500.0f), -WorldUnits::FromMeters(10000.0f), 0.0f); }
        glm::vec3 AnimationStage() { return glm::vec3(WorldUnits::FromMeters(5000.0f), -WorldUnits::FromMeters(10000.0f), 0.0f); }

        // Set by the editor (SetRenderer): Application::Get() is gone by the time the editor layer is destroyed and clears this.
        Renderer* s_Renderer = nullptr;
        Renderer* GetRenderer() { return s_Renderer; }
    }

    AssetPreviewRenderer& AssetPreviewRenderer::Get()
    {
        static AssetPreviewRenderer instance;
        return instance;
    }

    void AssetPreviewRenderer::SetRenderer(Renderer* renderer)
    {
        s_Renderer = renderer;
    }

    bool AssetPreviewRenderer::CanRender(AssetType type)
    {
        return type == AssetType::Mesh || type == AssetType::StaticMesh || type == AssetType::Material || type == AssetType::Prefab ||
               type == AssetType::MeshSource;
    }

    Ref<Texture2D> AssetPreviewRenderer::GetThumbnail(AssetHandle handle)
    {
        if (handle == 0)
            return nullptr;
        m_LastUsed[handle] = m_Frame;
        if (auto found = m_Thumbnails.find(handle); found != m_Thumbnails.end())
        {
            if (m_StaleThumbnails.contains(handle) && !m_Failed.contains(handle))
                m_Requests[handle] = m_Frame;
            return found->second;
        }
        // Drawn in an earlier session: read from the cache on disk first (Update), drawn only when it is not there.
        if (m_DiskChecked.insert(handle).second)
        {
            m_DiskQueue.push_back(handle);
            return nullptr;
        }
        if (!m_Failed.contains(handle))
            m_Requests[handle] = m_Frame;
        return nullptr;
    }

    std::filesystem::path AssetPreviewRenderer::CachePath(AssetHandle handle)
    {
        return Project::GetProjectDirectory() / "Cache" / "Thumbnails" / (std::to_string(static_cast<uint64_t>(handle)) + ".nthumb");
    }

    bool AssetPreviewRenderer::LoadCached(AssetHandle handle)
    {
        Renderer* renderer = GetRenderer();
        if (!renderer || !Project::GetActive() || !AssetManager::IsAssetHandleValid(handle))
            return false;
        const std::filesystem::path path = CachePath(handle);
        const AssetMetadata metadata = AssetManager::GetMetadata(handle);
        const std::filesystem::path assetPath = Project::GetActiveAssetDirectory() / metadata.FilePath;
        std::error_code error;
        const auto cachedTime = std::filesystem::last_write_time(path, error);
        if (error)
            return false;
        const auto assetTime = std::filesystem::last_write_time(assetPath, error);
        if (error || cachedTime < assetTime)
            return false;
        // Its source too (a model's .glb changed in Blender: the cooked mesh is only cooked again when it next loads, its date older).
        if (!metadata.SourceFilePath.empty() && metadata.SourceFilePath != metadata.FilePath)
        {
            const auto sourceTime = std::filesystem::last_write_time(Project::GetActiveAssetDirectory() / metadata.SourceFilePath, error);
            if (!error && cachedTime < sourceTime)
                return false;
            error.clear();
        }

        std::ifstream file(path, std::ios::binary);
        char magic[4] = {};
        uint32_t width = 0, height = 0;
        file.read(magic, sizeof(magic));
        file.read(reinterpret_cast<char*>(&width), sizeof(width));
        file.read(reinterpret_cast<char*>(&height), sizeof(height));
        if (!file || std::memcmp(magic, CacheMagic, sizeof(magic)) != 0 || width == 0 || height == 0 || width > 1024 || height > 1024)
            return false;
        std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
        file.read(reinterpret_cast<char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
        if (!file)
            return false;

        Ref<Texture2D> texture = UploadPixels(pixels, width, height);
        if (!texture)
            return false;
        m_Thumbnails[handle] = texture;
        return true;
    }

    Ref<Texture2D> AssetPreviewRenderer::UploadPixels(std::vector<uint8_t>& pixels, uint32_t width, uint32_t height)
    {
        Renderer* renderer = GetRenderer();
        if (!renderer || pixels.size() != static_cast<size_t>(width) * height * 4)
            return nullptr;
        // The extra views' image format (the surface's), the order the texels were read back in.
        TextureData data;
        data.Width = width;
        data.Height = height;
        data.MipLevels = 1;
        data.Format = NRI_FORMAT_SURFACE;
        data.DirectFormat = UINT32_MAX;
        data.Data.Data = pixels.data();
        data.Data.Size = pixels.size();
        data.MipOffsets = { 0 };
        return renderer->UploadTexture(data);
    }

    void AssetPreviewRenderer::SaveCached(AssetHandle handle, Ref<Texture2D> image)
    {
        Renderer* renderer = GetRenderer();
        if (!renderer || !image || !Project::GetActive())
            return;
        const std::filesystem::path path = CachePath(handle);
        const uint32_t generation = m_Generations[handle];
        renderer->ReadbackTexture(std::move(image), [path, handle, generation](std::vector<uint8_t> pixels, uint32_t width, uint32_t height)
        {
            AssetPreviewRenderer& previews = AssetPreviewRenderer::Get();
            if (pixels.size() != static_cast<size_t>(width) * height * 4 || previews.m_Generations[handle] != generation)
                return;
            if (width == ThumbnailSize * ThumbnailSupersample && height == ThumbnailSize * ThumbnailSupersample)
            {
                pixels = Downsample(pixels, width, height, ThumbnailSupersample);
                width = ThumbnailSize;
                height = ThumbnailSize;
                // The averaged image replaces the large one on screen (when the asset still has it: not dropped meanwhile).
                if (auto shown = previews.m_Thumbnails.find(handle); shown != previews.m_Thumbnails.end())
                {
                    if (Ref<Texture2D> averaged = UploadPixels(pixels, width, height))
                    {
                        Renderer::DeferAssetRelease(shown->second);
                        shown->second = averaged;
                    }
                }
            }
            std::error_code error;
            std::filesystem::create_directories(path.parent_path(), error);
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file.write(CacheMagic, sizeof(CacheMagic));
            file.write(reinterpret_cast<const char*>(&width), sizeof(width));
            file.write(reinterpret_cast<const char*>(&height), sizeof(height));
            file.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
        });
    }

    bool AssetPreviewRenderer::UsesMaterialShaders(const Placement& placement) const
    {
        for (AssetHandle asset : placement.Assets)
        {
            if (asset == 0 || !AssetManager::IsAssetHandleValid(asset) || AssetManager::GetAssetType(asset) != AssetType::Material ||
                !AssetManager::IsAssetLoaded(asset))
                continue;
            if (Ref<Material> material = AssetManager::GetAsset<Material>(asset))
            {
                const MaterialData& data = material->GetData();
                if (!data.SurfaceGraph.empty() || data.ShadingModel == MaterialShadingModel::CustomLit)
                    return true;
            }
        }
        return false;
    }

    void AssetPreviewRenderer::Invalidate(AssetHandle handle)
    {
        // Keep the previous thumbnail visible while the replacement renders (prevents blank flashes in open editors / browser tiles).
        if (m_Thumbnails.contains(handle))
            m_StaleThumbnails.insert(handle);
        m_Failed.erase(handle);
        // The cached image is out of date too (and one still being read back is not saved).
        ++m_Generations[handle];
        m_DiskChecked.insert(handle);
        if (Project::GetActive())
        {
            std::error_code error;
            std::filesystem::remove(CachePath(handle), error);
        }
    }

    Texture2D* AssetPreviewRenderer::GetLivePreview(AssetHandle material, uint32_t width, uint32_t height, const LivePreviewOptions& options)
    {
        Renderer* renderer = GetRenderer();
        if (!renderer || material == 0 || width == 0 || height == 0)
            return nullptr;

        static_assert(MaxLiveSlots <= Renderer::LivePreviewCount);

        // Reuse the slot already showing this material, or pick an empty / unused slot (up to MaxLiveSlots concurrent live spheres).
        uint32_t chosen = MaxLiveSlots;
        for (uint32_t i = 0; i < MaxLiveSlots; ++i)
        {
            if (m_LiveSlots[i].Placed.Asset == material)
            {
                chosen = i;
                break;
            }
        }
        if (chosen == MaxLiveSlots)
        {
            for (uint32_t i = 0; i < MaxLiveSlots; ++i)
            {
                if (m_LiveSlots[i].Placed.Asset == 0)
                {
                    chosen = i;
                    break;
                }
            }
        }
        if (chosen == MaxLiveSlots)
        {
            for (uint32_t i = 0; i < MaxLiveSlots; ++i)
            {
                if (m_LiveSlots[i].RequestedFrame < m_Frame)
                {
                    chosen = i;
                    break;
                }
            }
        }
        if (chosen == MaxLiveSlots)
            return GetThumbnail(material).get();

        LiveSlot& slot = m_LiveSlots[chosen];
        const uint32_t view = Renderer::LivePreviewView + chosen;
        slot.RequestedFrame = m_Frame;
        if (slot.Placed.Asset != material || slot.Shape != options.Shape)
        {
            Remove(slot.Placed);
            renderer->ReleaseExtraView(view);
            slot.Shape = options.Shape;
            if (!Place(material, LiveStage(chosen), slot.Placed, true, options.Shape))
                return GetThumbnail(material).get();
        }
        // Its pose and morph weights, every frame it is shown (the renderer collects both again each frame; no bones: the rest
        // pose, no weights: the targets' defaults).
        renderer->SetMeshInstancesBones(slot.Placed.Instances, options.Bones);
        if (!options.MorphWeights.empty())
            renderer->SetMeshInstancesMorphWeights(slot.Placed.Instances, options.MorphWeights);
        Submit(view, slot.Placed, width, height, options.Zoom, options.Pitch, options.Yaw, options.Lighting, &options, &slot.Camera, options.Scene);
        return renderer->GetExtraViewTexture(view);
    }

    void AssetPreviewRenderer::RefreshAsset(AssetHandle asset)
    {
        Renderer* renderer = GetRenderer();
        for (uint32_t i = 0; i < MaxLiveSlots; ++i)
        {
            if (asset != 0 && m_LiveSlots[i].Placed.Asset == asset)
            {
                Remove(m_LiveSlots[i].Placed); // (GetLivePreview places it again, with the asset as it is now)
                if (renderer)
                    renderer->ReleaseExtraView(Renderer::LivePreviewView + i);
            }
        }
        Invalidate(asset);
    }

    bool AssetPreviewRenderer::GetLivePreviewCamera(AssetHandle asset, LivePreviewCamera& out) const
    {
        for (const LiveSlot& slot : m_LiveSlots)
        {
            if (asset != 0 && slot.Placed.Asset == asset && slot.RequestedFrame + 1 >= m_Frame)
            {
                out = slot.Camera;
                return true;
            }
        }
        return false;
    }

    Texture2D* AssetPreviewRenderer::GetAnimationPreview(AssetHandle mesh, AssetHandle skeleton, AssetHandle clip, float time, uint32_t size)
    {
        Renderer* renderer = GetRenderer();
        if (!renderer || mesh == 0 || size == 0)
            return nullptr;

        m_AnimatedRequestedFrame = m_Frame;
        if (m_Animated.Asset != mesh)
        {
            Remove(m_Animated);
            renderer->ReleaseExtraView(Renderer::AnimationPreviewView);
            if (!Place(mesh, AnimationStage(), m_Animated, true))
                return nullptr;
        }
        m_AnimatedSources = { skeleton, clip };

        // The clip's pose at `time`, skinned like an Animator without joint entities does (bone matrices in the mesh's space); the
        // rest pose until the skeleton and the clip have loaded.
        const Skeleton* loadedSkeleton = skeleton != 0 && AssetManager::RequestAsset(skeleton) == AssetState::Ready ? AssetManager::FindLoadedAsset<Skeleton>(skeleton) : nullptr;
        const AnimationSequence* loadedClip = clip != 0 && AssetManager::RequestAsset(clip) == AssetState::Ready ? AssetManager::FindLoadedAsset<AnimationSequence>(clip) : nullptr;
        if (loadedSkeleton && loadedClip && !loadedSkeleton->AllNodes.empty())
        {
            AnimPose pose;
            SampleClipPose(*loadedClip, time, *loadedSkeleton, pose);
            ApplyPoseToSkeleton(pose, *loadedSkeleton, m_AnimatedBones);
            renderer->SetMeshInstancesBones(m_Animated.Instances, m_AnimatedBones);
        }
        else
            renderer->SetMeshInstancesBones(m_Animated.Instances, {});

        // Framed a little wider than the rest pose's bounds: the animation moves out of them. In the preview scene, as UE's
        // Animation Sequence editor shows its character (on a floor, lit by the profile's light, casting a shadow).
        Submit(Renderer::AnimationPreviewView, m_Animated, size, size, 1.3f, 22.0f, -35.0f, {}, nullptr, nullptr, true);
        return renderer->GetExtraViewTexture(Renderer::AnimationPreviewView);
    }

    Texture2D* AssetPreviewRenderer::GetPosePreview(AssetHandle mesh, const std::vector<glm::mat4>& bones, const std::vector<AssetHandle>& sources, uint32_t size)
    {
        Renderer* renderer = GetRenderer();
        if (!renderer || mesh == 0 || size == 0)
            return nullptr;
        // One animated stage: a second window showing another mesh in the same frame waits.
        if (m_AnimatedRequestedFrame == m_Frame && m_Animated.Asset != 0 && m_Animated.Asset != mesh)
            return nullptr;

        m_AnimatedRequestedFrame = m_Frame;
        if (m_Animated.Asset != mesh)
        {
            Remove(m_Animated);
            renderer->ReleaseExtraView(Renderer::AnimationPreviewView);
            if (!Place(mesh, AnimationStage(), m_Animated, true))
                return nullptr;
        }
        m_AnimatedSources = sources;
        m_AnimatedBones = bones;
        renderer->SetMeshInstancesBones(m_Animated.Instances, m_AnimatedBones);
        Submit(Renderer::AnimationPreviewView, m_Animated, size, size, 1.3f, 22.0f, -35.0f, {}, nullptr, nullptr, true);
        return renderer->GetExtraViewTexture(Renderer::AnimationPreviewView);
    }

    void AssetPreviewRenderer::CollectAssetReferences(std::unordered_set<AssetHandle>& out) const
    {
        auto add = [&](const Placement& placement)
        {
            for (AssetHandle asset : placement.Assets)
                out.insert(asset);
        };
        if (m_Job)
            add(m_Job->Placed);
        for (const LiveSlot& slot : m_LiveSlots)
            add(slot.Placed);
        if (m_Animated.Asset != 0)
        {
            add(m_Animated);
            for (AssetHandle asset : m_AnimatedSources)
                out.insert(asset);
        }
        for (const auto& [tiles, floor] : m_FloorMeshes)
            out.insert(floor);
    }

    void AssetPreviewRenderer::Update()
    {
        ++m_Frame;
        // The preview scene's profiles (the open project's; Rotate Sky and Directional Lighting turns with the time passed).
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const float deltaSeconds = m_LastUpdateSeconds < 0.0 ? 0.0f : static_cast<float>(std::min(now - m_LastUpdateSeconds, 0.25));
        m_LastUpdateSeconds = now;
        PreviewSceneProfiles::Get().Update(deltaSeconds);

        Renderer* renderer = GetRenderer();
        if (!renderer)
            return;
        // A material graph / Material Shader build finished (a graph or shader edited, or the project's first build): the thumbnails
        // that draw them were drawn with the previous shaders (or the stand-in while it built): drawn again.
        {
            const Renderer::CustomLitStatus& status = renderer->GetCustomLitStatus();
            const bool finished = (m_SeenCustomLitBuilding && !status.Building) || status.Version != m_SeenCustomLitVersion;
            m_SeenCustomLitBuilding = status.Building;
            m_SeenCustomLitVersion = status.Version;
            if (finished)
            {
                const std::vector<AssetHandle> redraw(m_ShaderThumbnails.begin(), m_ShaderThumbnails.end());
                for (AssetHandle asset : redraw)
                    Invalidate(asset);
                if (m_Job && m_Job->UsesShaders)
                    Invalidate(m_Job->Asset); // (being drawn now, partly with the previous shaders)
            }
        }
        // Memory assets go with their project: a floor made in another project is gone.
        if (!m_FloorMeshes.empty() && m_FloorProject != Project::GetActive().get())
        {
            m_FloorMeshes.clear();
            m_FloorProject = nullptr;
        }

        // Live previews are drawn while Material Editors show them; unused slots are released after a frame.
        for (uint32_t i = 0; i < MaxLiveSlots; ++i)
        {
            LiveSlot& slot = m_LiveSlots[i];
            if (slot.Placed.Asset != 0 && slot.RequestedFrame + 1 < m_Frame)
            {
                Remove(slot.Placed);
                renderer->ReleaseExtraView(Renderer::LivePreviewView + i);
            }
            else if (slot.Placed.Asset != 0)
                renderer->SetMeshInstancesBones(slot.Placed.Instances, {}); // (rest pose until GetLivePreview sets this frame's pose)
        }
        // The animation preview likewise. It goes before this frame's renderer update reads its bone matrices: they are set
        // again every frame it is shown, and a skinned instance must not keep last frame's offset into them.
        if (m_Animated.Asset != 0 && m_AnimatedRequestedFrame + 1 < m_Frame)
        {
            Remove(m_Animated);
            m_AnimatedSources.clear();
            renderer->ReleaseExtraView(Renderer::AnimationPreviewView);
        }

        // Thumbnails from the cache on disk, a few a frame; what is not there (or is older than its asset) is drawn.
        for (size_t loads = 0; loads < DiskLoadsPerFrame && !m_DiskQueue.empty(); ++loads)
        {
            const AssetHandle asset = m_DiskQueue.back();
            m_DiskQueue.pop_back();
            if (m_Thumbnails.contains(asset))
                continue;
            if (LoadCached(asset))
                m_Requests.erase(asset);
            else if (!m_Failed.contains(asset))
                m_Requests[asset] = m_Frame;
        }

        if (!m_Job)
        {
            // The thumbnail asked for most recently (the tiles on screen now) goes first.
            auto next = m_Requests.end();
            for (auto it = m_Requests.begin(); it != m_Requests.end(); ++it)
            {
                if (next == m_Requests.end() || it->second > next->second)
                    next = it;
            }
            if (next == m_Requests.end())
                return;
            const AssetHandle asset = next->first;
            m_Requests.erase(next);
            if ((m_Thumbnails.contains(asset) && !m_StaleThumbnails.contains(asset)) || !AssetManager::IsAssetHandleValid(asset) || !CanRender(AssetManager::GetAssetType(asset)))
                return;
            // A model file not cooked yet is not cooked for its thumbnail (the import dialog decides how): drawn once it is loaded.
            if (AssetManager::GetAssetType(asset) == AssetType::MeshSource && !AssetManager::IsAssetLoaded(asset))
                return;
            m_Job = Job{};
            m_Job->Asset = asset;
            m_Job->Generation = m_Generations[asset];
        }

        Job& job = *m_Job;
        if (!job.IsPlaced)
        {
            if (!Place(job.Asset, ThumbnailStage(), job.Placed, job.WaitFrames > StandInFrames))
            {
                if (++job.WaitFrames > GiveUpFrames)
                {
                    m_Failed[job.Asset] = true;
                    m_Job.reset();
                }
                return;
            }
            job.IsPlaced = true;
            job.UsesShaders = UsesMaterialShaders(job.Placed);
        }

        // Also while geometry pages it asked for are streaming in (§5.7.2), for a while.
        if (job.Frames < SettleFrames || (!renderer->GetGeometryStreamer().IsIdle() && job.Frames < SettleFrames + StreamingSettleFrames))
        {
            Submit(Renderer::ThumbnailView, job.Placed, ThumbnailSize * ThumbnailSupersample, ThumbnailSize * ThumbnailSupersample);
            ++job.Frames;
            return;
        }

        // Drawn for long enough: the image is the thumbnail, the stage is cleared for the next one.
        Ref<Texture2D> image = renderer->TakeExtraViewTexture(Renderer::ThumbnailView);
        Remove(job.Placed);
        if (image)
        {
            if (auto existing = m_Thumbnails.find(job.Asset); existing != m_Thumbnails.end())
                Renderer::DeferAssetRelease(existing->second);
            m_Thumbnails[job.Asset] = image;
            if (job.UsesShaders)
                m_ShaderThumbnails.insert(job.Asset);
            else
                m_ShaderThumbnails.erase(job.Asset);
            if (m_Generations[job.Asset] != job.Generation)
            {
                // Edited while it was drawn (a material changed in its editor, a graph built meanwhile): shown until the drawing
                // with the asset as it is now replaces it, and not saved to the cache.
                m_StaleThumbnails.insert(job.Asset);
                m_Requests[job.Asset] = m_Frame;
            }
            else
            {
                m_StaleThumbnails.erase(job.Asset);
                SaveCached(job.Asset, image);
            }
            if (m_Thumbnails.size() > MaxThumbnails)
            {
                // The one not asked for the longest goes (its tile draws it again when it is back on screen).
                auto oldest = m_Thumbnails.end();
                for (auto it = m_Thumbnails.begin(); it != m_Thumbnails.end(); ++it)
                {
                    if (it->first == job.Asset)
                        continue;
                    if (oldest == m_Thumbnails.end() || m_LastUsed[it->first] < m_LastUsed[oldest->first])
                        oldest = it;
                }
                if (oldest != m_Thumbnails.end())
                {
                    Renderer::DeferAssetRelease(oldest->second);
                    m_DiskChecked.erase(oldest->first); // back from the disk cache when it is asked for again
                    m_ShaderThumbnails.erase(oldest->first);
                    m_StaleThumbnails.erase(oldest->first);
                    m_Thumbnails.erase(oldest);
                }
            }
        }
        m_Job.reset();
    }

    void AssetPreviewRenderer::Clear()
    {
        PreviewSceneProfiles::Get().Unload(); // (saves a change not saved yet, into the project it was made in)
        for (LiveSlot& slot : m_LiveSlots)
            Remove(slot.Placed);
        Remove(m_Animated);
        m_AnimatedSources.clear();
        if (m_Job)
            Remove(m_Job->Placed);
        m_Job.reset();
        for (auto& [handle, image] : m_Thumbnails)
            Renderer::DeferAssetRelease(image);
        m_Thumbnails.clear();
        m_StaleThumbnails.clear();
        m_ShaderThumbnails.clear();
        m_Requests.clear();
        m_Failed.clear();
        m_LastUsed.clear();
        m_DiskChecked.clear();
        m_DiskQueue.clear();
        if (Renderer* renderer = GetRenderer())
        {
            renderer->ReleaseExtraView(Renderer::ThumbnailView);
            for (uint32_t i = 0; i < MaxLiveSlots; ++i)
                renderer->ReleaseExtraView(Renderer::LivePreviewView + i);
            renderer->ReleaseExtraView(Renderer::AnimationPreviewView);
        }
        if (Project::GetActive() && m_FloorProject == Project::GetActive().get())
            for (const auto& [tiles, floor] : m_FloorMeshes)
                Project::GetActiveAssetManager().RemoveMemoryAsset(floor);
        m_FloorMeshes.clear();
        m_FloorProject = nullptr;
        m_FailedEnvironment.clear();
    }

    AssetHandle AssetPreviewRenderer::FloorMesh(uint32_t sideTiles)
    {
        if (auto found = m_FloorMeshes.find(sideTiles); found != m_FloorMeshes.end())
            return found->second;
        Renderer* renderer = GetRenderer();
        if (!renderer || !Project::GetActive())
            return 0;

        // The texture, once a session (the renderer keeps it under its name for every project).
        if (!m_FloorTextureRegistered)
        {
            TextureData texture = PreviewFloor::BuildTexture();
            Ref<Texture2D> uploaded = renderer->UploadTexture(texture);
            texture.Data.Release(); // (the upload copied it into staging)
            if (!uploaded)
                return 0;
            RegisterEngineTexture(PreviewFloor::TextureName, uploaded);
            m_FloorTextureRegistered = true;
        }

        // The slab, built and uploaded as DynamicMeshes builds its meshes (MeshImporter::BuildRuntimeGeometry, Renderer::UploadMesh).
        MeshData data;
        data.Name = "Preview Floor";
        std::vector<uint32_t> indices;
        PreviewFloor::BuildSlab(sideTiles, data.Vertices, indices);
        MeshImporter::BuildRuntimeGeometry(data, std::move(indices), false);
        if (data.Draws.empty())
            return 0;
        const MeshHandle mesh = Renderer::UploadMesh(data, true);
        if (!mesh.IsValid())
            return 0;

        // Concrete: the texture's colour, rough with a little sheen (the screenshots' floor catches the sky near the horizon).
        MaterialData material;
        material.Name = "Preview Floor";
        material.BaseColorTexturePath = PreviewFloor::TextureName;
        material.RoughnessFactor = 0.8f;
        material.MetallicFactor = 0.0f;
        Ref<StaticMesh> floor = CreateRef<StaticMesh>();
        floor->SetGeometry(mesh, data.Name, material);

        const AssetHandle handle;
        Project::GetActiveAssetManager().AddMemoryAsset(handle, Ref<Asset>(floor));
        m_FloorMeshes[sideTiles] = handle;
        m_FloorProject = Project::GetActive().get();
        return handle;
    }

    void AssetPreviewRenderer::UpdateFloor(Placement& placement, bool shown)
    {
        Renderer* renderer = GetRenderer();
        if (!renderer)
            return;
        if (!shown)
        {
            if (!placement.FloorInstances.empty())
                renderer->RemoveMeshInstances(placement.FloorInstances);
            placement.FloorInstances.clear();
            return;
        }
        if (!placement.FloorInstances.empty() || placement.Asset == 0)
            return;
        // Tiles of a power of ten of the asset's size, ten times its radius across (PreviewFloor), its top a little under the asset's
        // lowest point (and under the grid drawn on it: the grid is depth tested against the floor), a tile corner under its centre.
        const float tile = PreviewFloor::TileSize(placement.Radius);
        const AssetHandle floor = FloorMesh(PreviewFloor::SideTiles(placement.Radius, tile));
        if (floor == 0)
            return;
        const double below = static_cast<double>(placement.Radius) * 0.002;
        const glm::dvec3 position(placement.Center.x, placement.Bottom - below, placement.Center.z);
        const glm::dmat4 transform = glm::scale(glm::translate(glm::dmat4(1.0), position), glm::dvec3(static_cast<double>(tile)));
        MeshComponent mesh;
        mesh.Mesh = floor;
        mesh.SubmeshCount = UINT32_MAX;
        std::vector<AssetHandle> missing;
        renderer->AddMeshInstances(transform, mesh, nullptr, -1, placement.FloorInstances, missing);
    }

    bool AssetPreviewRenderer::Place(AssetHandle asset, const glm::vec3& stageOffset, Placement& out, bool allowStandIns, PrimitiveShape shape)
    {
        Renderer* renderer = GetRenderer();
        if (!renderer || !AssetManager::IsAssetHandleValid(asset))
            return false;

        // What is drawn: a material on the sphere; a mesh (or a model) itself; a prefab's meshes where its entities have them.
        const AssetType type = AssetManager::GetAssetType(asset);
        std::vector<PrefabInstance::MeshPart> parts;
        if (type == AssetType::Material)
        {
            PrefabInstance::MeshPart part;
            part.Mesh.Mesh = m_ShapeProvider ? m_ShapeProvider(shape) : AssetHandle(0);
            part.Mesh.SubmeshCount = UINT32_MAX;
            if (part.Mesh.Mesh == 0 || AssetManager::RequestAsset(asset) != AssetState::Ready)
                return false;
            parts.push_back(std::move(part));
        }
        else if (type == AssetType::Prefab)
        {
            if (AssetManager::RequestAsset(asset) != AssetState::Ready)
                return false;
            const Prefab* prefab = AssetManager::FindLoadedAsset<Prefab>(asset);
            if (!prefab)
                return false;
            parts = PrefabInstance::CollectMeshParts(*prefab);
            if (parts.empty())
            {
                // Nothing to draw (lights, scripts, sounds): the tile keeps its icon.
                m_Failed[asset] = true;
                return false;
            }
        }
        else
        {
            // A model: its geometry where a plain drag into the scene puts it (ModelInstance's spawn) -- a skinned character as one
            // mesh in its own space (its nodes are bones), otherwise every mesh node at its world transform in the model's space,
            // the file-layout copies and nodes outside the glTF scene left out. Asset types without nodes draw the whole mesh.
            if (AssetManager::RequestAsset(asset) != AssetState::Ready)
                return false;
            bool waiting = false;
            auto collect = [&](const auto& model)
            {
                const std::vector<MeshNodeData>& nodes = model.GetNodes();
                const AssetHandle skeletonHandle = model.GetSkeletonAsset();
                if (skeletonHandle != 0)
                {
                    const AssetState skeletonState = AssetManager::RequestAsset(skeletonHandle);
                    if (skeletonState == AssetState::Loading)
                    {
                        waiting = true;
                        return;
                    }
                    const Skeleton* skeleton = skeletonState == AssetState::Ready ? AssetManager::FindLoadedAsset<Skeleton>(skeletonHandle) : nullptr;
                    if (skeleton && !skeleton->Skins.empty())
                        return; // the whole mesh at identity (below)
                }
                const bool hasLayoutNodes = std::any_of(nodes.begin(), nodes.end(), [](const MeshNodeData& node) { return node.Parent == MeshNodeData::FileLayoutParent; });
                const std::vector<glm::mat4> world = ModelInstance::NodeWorldTransforms(nodes);
                for (size_t index = 0; index < nodes.size(); ++index)
                {
                    const MeshNodeData& node = nodes[index];
                    if (node.SubmeshCount == 0 || node.FirstSubmesh == UINT32_MAX || node.Parent == MeshNodeData::OutsideScene ||
                        (hasLayoutNodes && node.Parent == MeshNodeData::FileLayoutParent))
                        continue;
                    PrefabInstance::MeshPart part;
                    part.Transform = world[index];
                    part.Mesh.Mesh = asset;
                    part.Mesh.SubmeshIndex = node.FirstSubmesh;
                    part.Mesh.SubmeshCount = node.SubmeshCount;
                    parts.push_back(std::move(part));
                }
            };
            if (type == AssetType::StaticMesh)
            {
                if (const StaticMesh* model = AssetManager::FindLoadedAsset<StaticMesh>(asset))
                    collect(*model);
            }
            else if (type == AssetType::Mesh)
            {
                if (const Mesh* model = AssetManager::FindLoadedAsset<Mesh>(asset))
                    collect(*model);
            }
            if (waiting)
                return false;
            if (parts.empty())
            {
                PrefabInstance::MeshPart part;
                part.Mesh.Mesh = asset;
                part.Mesh.SubmeshCount = UINT32_MAX;
                parts.push_back(std::move(part));
            }
        }

        // Every mesh loaded first; then their bounds in the stage's space.
        bool ready = true;
        for (const PrefabInstance::MeshPart& part : parts)
        {
            if (AssetManager::RequestAsset(part.Mesh.Mesh) != AssetState::Ready)
                ready = false;
        }
        if (!ready)
            return false;

        glm::vec3 lowest(FLT_MAX), highest(-FLT_MAX);
        std::vector<size_t> submeshCounts;
        for (const PrefabInstance::MeshPart& part : parts)
        {
            size_t submeshCount = 0;
            auto gather = [&](const auto& loaded)
            {
                submeshCount = loaded.GetSubMeshCount();
                const size_t first = std::min<size_t>(part.Mesh.SubmeshIndex, submeshCount);
                const size_t last = part.Mesh.SubmeshCount == UINT32_MAX ? submeshCount : std::min<size_t>(first + part.Mesh.SubmeshCount, submeshCount);
                for (size_t index = first; index < last; ++index)
                {
                    const MeshHandle& submesh = loaded.GetSubMesh(index);
                    if (!submesh.hasBounds)
                        continue;
                    for (int corner = 0; corner < 8; ++corner)
                    {
                        const glm::vec3 local((corner & 1) ? submesh.boundsMax.x : submesh.boundsMin.x,
                                              (corner & 2) ? submesh.boundsMax.y : submesh.boundsMin.y,
                                              (corner & 4) ? submesh.boundsMax.z : submesh.boundsMin.z);
                        const glm::vec3 placed = glm::vec3(part.Transform * glm::vec4(local, 1.0f));
                        lowest = glm::min(lowest, placed);
                        highest = glm::max(highest, placed);
                    }
                }
            };
            const AssetType meshType = AssetManager::GetAssetType(part.Mesh.Mesh);
            if (meshType == AssetType::StaticMesh)
            {
                if (const StaticMesh* loaded = AssetManager::FindLoadedAsset<StaticMesh>(part.Mesh.Mesh))
                    gather(*loaded);
            }
            else if (const Mesh* loaded = AssetManager::FindLoadedAsset<Mesh>(part.Mesh.Mesh))
                gather(*loaded);
            submeshCounts.push_back(submeshCount);
        }
        if (lowest.x > highest.x)
        {
            lowest = glm::vec3(-WorldUnits::FromMeters(0.5f));
            highest = glm::vec3(WorldUnits::FromMeters(0.5f));
        }

        Placement placement;
        std::vector<AssetHandle> missing;
        const glm::dvec3 origin = renderer->GetRenderOrigin() + glm::dvec3(stageOffset);
        const glm::dmat4 stage = glm::translate(glm::dmat4(1.0), origin);
        for (size_t index = 0; index < parts.size(); ++index)
        {
            const PrefabInstance::MeshPart& part = parts[index];
            MaterialComponent materials;
            if (type == AssetType::Material)
                materials.MaterialAssets.assign(std::max<size_t>(submeshCounts[index], 1), asset);
            else
                materials.MaterialAssets = part.Materials;
            renderer->AddMeshInstances(stage * glm::dmat4(part.Transform), part.Mesh, materials.MaterialAssets.empty() ? nullptr : &materials, -1,
                                       placement.Instances, missing);
            placement.Assets.push_back(part.Mesh.Mesh);
            placement.Assets.insert(placement.Assets.end(), part.Materials.begin(), part.Materials.end());
        }
        if (!missing.empty() && !allowStandIns)
        {
            // The mesh's own materials are still loading: wait for them rather than show the stand-ins.
            for (AssetHandle pending : missing)
                AssetManager::RequestAsset(pending);
            renderer->RemoveMeshInstances(placement.Instances);
            return false;
        }

        placement.Asset = asset;
        placement.Assets.push_back(asset);
        placement.Assets.insert(placement.Assets.end(), missing.begin(), missing.end());
        placement.Center = origin + glm::dvec3((lowest + highest) * 0.5f);
        placement.LocalCenter = (lowest + highest) * 0.5f;
        placement.Bottom = origin.y + static_cast<double>(lowest.y);
        placement.Radius = std::max(glm::length(highest - lowest) * 0.5f, WorldUnits::FromMeters(0.001f));
        out = std::move(placement);
        return true;
    }

    void AssetPreviewRenderer::Remove(Placement& placement)
    {
        if (Renderer* renderer = GetRenderer(); renderer && !placement.Instances.empty())
            renderer->RemoveMeshInstances(placement.Instances);
        if (Renderer* renderer = GetRenderer(); renderer && !placement.FloorInstances.empty())
            renderer->RemoveMeshInstances(placement.FloorInstances);
        placement = Placement{};
    }

    void AssetPreviewRenderer::Submit(uint32_t view, Placement& placement, uint32_t width, uint32_t height, float framing, float pitch,
                                      float yaw, const PreviewLighting& lighting, const LivePreviewOptions* options, LivePreviewCamera* cameraOut,
                                      bool scene)
    {
        Renderer* renderer = GetRenderer();
        if (!renderer)
            return;

        // Framed so the bounds' sphere fills the 30 degree view (its narrower side when the view is not square).
        constexpr float FieldOfView = 30.0f;
        const float aspect = static_cast<float>(width) / static_cast<float>(std::max(height, 1u));
        const float halfFov = std::atan(std::tan(glm::radians(FieldOfView * 0.5f)) * std::min(aspect, 1.0f));
        const float distance = placement.Radius * framing / std::sin(halfFov) * 1.08f;
        const float nearClip = std::min(WorldUnits::FromMeters(0.01f), distance * 0.1f);
        EditorCamera camera(FieldOfView, aspect, nearClip, distance * 4.0f);
        camera.SetViewportSize(static_cast<float>(width), static_cast<float>(height));
        camera.SetFocalPoint(placement.Center);
        camera.SetDistance(distance);
        camera.SetOrientation(glm::radians(pitch), glm::radians(yaw));

        // The preview's own lights, set in the camera's frame so the side it looks at is always lit: the key from the upper left in
        // front, the fill from the right: a third of the key's light, a little blue as Unity's PreviewRenderUtility's second light is
        // (its colour (0.4, 0.4, 0.45) times 0.7).
        std::array<Renderer::ExtraViewLight, 2> lights{};
        size_t lightCount = 0;
        const PreviewSceneProfiles& profiles = PreviewSceneProfiles::Get();
        const PreviewSceneProfile& profile = profiles.Current();
        // The preview scene with its own light (with the open scene's lights the floor is there, but they cast no shadows in a
        // preview: the previews trace no rays and the scene's shadow maps are drawn round the scene's camera).
        const bool ownScene = scene && !lighting.SceneLights;
        if (ownScene)
        {
            // UE's preview scene: one directional light fixed in the world (it stays where it is when the camera turns; L + drag
            // turns it), the profile's colour and intensity, turned with the environment by the rig rotation.
            lights[0] = { profiles.LightDirection(), profile.DirectionalLightColor, profile.DirectionalLightIntensity };
            lightCount = 1;

            // Its environment: the profile's Environment Cube Map, or the sky of a new scene (without clouds), both turned by the
            // rig rotation (the sky's sun with it).
            const float rig = glm::radians(profiles.RigRotation());
            SkyAtmosphereSettings sky;
            const glm::vec3 sun = DefaultSkySunDirection();
            sky.SunDirection = glm::normalize(glm::vec3(sun.x * std::cos(rig) + sun.z * std::sin(rig), sun.y, -sun.x * std::sin(rig) + sun.z * std::cos(rig)));
            sky.SunIlluminance = glm::vec3(DefaultSkySunIntensity);
            sky.Clouds = false;
            std::filesystem::path map;
            if (!profile.EnvironmentCubeMap.empty() && Project::GetActive())
                map = Project::GetActiveAssetDirectory() / profile.EnvironmentCubeMap;
            else
                map = DefaultPreviewEnvironment(); // (empty without the file: the sky)
            // A file that could not be read is not read again every frame (RetryEnvironment does); the sky stands in.
            if (!map.empty() && map == m_FailedEnvironment)
                map.clear();
            else if (!m_FailedEnvironment.empty() && map != m_FailedEnvironment)
                m_FailedEnvironment.clear();
            if (!renderer->SetPreviewSceneEnvironment(map, rig, sky))
            {
                m_FailedEnvironment = map;
                renderer->SetPreviewSceneEnvironment({}, rig, sky);
            }
        }
        else if (!lighting.SceneLights)
        {
            const glm::vec3 right = camera.GetRightDirection();
            const glm::vec3 up = camera.GetUpDirection();
            const glm::vec3 back = -camera.GetForwardDirection();
            const glm::quat turn = glm::angleAxis(glm::radians(lighting.LightYaw), up) * glm::angleAxis(glm::radians(lighting.LightPitch), right);
            lights[0] = { turn * glm::normalize(-0.45f * right + 0.55f * up + 0.7f * back), glm::vec3(1.0f), DefaultSkySunIntensity };
            lights[1] = { turn * glm::normalize(0.85f * right + 0.1f * up + 0.5f * back), glm::vec3(0.85f, 0.9f, 1.0f),
                          DefaultSkySunIntensity / 3.0f };
            lightCount = lights.size();

            // Their ambient light and reflections: the sky of a new scene (its Sky and Sun at their defaults, EditorLayer's new
            // scene), without clouds -- rendered once by the renderer, the same whatever scene is open.
            SkyAtmosphereSettings sky;
            sky.SunDirection = DefaultSkySunDirection();
            sky.SunIlluminance = glm::vec3(DefaultSkySunIntensity);
            sky.Clouds = false;
            renderer->SetPreviewEnvironment(sky);
        }
        renderer->SetExtraViewLights(view, std::span<const Renderer::ExtraViewLight>(lights.data(), lightCount));
        // The live previews are drawn supersampled (4 samples a pixel: smooth edges and highlights -- they have no TAA); a thumbnail
        // is already drawn at twice its size and averaged after the read-back (SaveCached).
        uint32_t flags = view == Renderer::ThumbnailView ? 0u : static_cast<uint32_t>(Renderer::ExtraViewSupersample);
        Renderer::ExtraViewLod lod;
        if (options)
        {
            if (options->Unlit)
                flags |= Renderer::ExtraViewUnlit;
            if (options->Wireframe)
                flags |= Renderer::ExtraViewWireframe;
            if (options->ClusterLod)
                flags |= Renderer::ExtraViewClusterLod;
            lod.Own = options->Lod.Own;
            lod.ErrorPixels = options->Lod.ErrorPixels;
            lod.FullDetail = options->Lod.FullDetail;
        }
        renderer->SetExtraViewLod(view, lod);

        // The preview scene: the floor under the asset, the grid on it, the profile's environment behind, its sky lighting and the
        // light's shadow (a shadow map round the asset, twice its radius: where its shadow falls on the floor).
        Renderer::ExtraViewScene sceneSettings;
        if (scene)
        {
            sceneSettings.SceneEnvironment = ownScene;
            sceneSettings.ShowEnvironment = ownScene && profile.ShowEnvironment;
            sceneSettings.SkyLighting = profile.UseSkyLighting;
            sceneSettings.SkyLightIntensity = profile.SkyLightIntensity;
            sceneSettings.Shadows = ownScene;
            sceneSettings.ShadowCenter = placement.Center;
            sceneSettings.ShadowRadius = placement.Radius * 2.0f;
        }
        renderer->SetExtraViewScene(view, sceneSettings);
        UpdateFloor(placement, scene && profile.ShowFloor);

        shaderio::PushConstantGrid grid{};
        const bool showGrid = scene && profile.ShowGrid;
        if (showGrid)
        {
            // The editor's grid (Renderer2D::MakeGrid, as the viewports draw it) on the floor's plane: a cell of the power of ten
            // nearest a fifth of the asset's radius (1 cm at least), fading out before the floor's edge, without the coloured
            // axes through the world origin (moved out of reach: the preview stage is not at the origin).
            const float meters = WorldUnits::ToMeters(placement.Radius * 0.2f);
            const float cell = WorldUnits::FromMeters(std::max(std::pow(10.0f, std::round(std::log10(std::max(meters, 1e-6f)))), 0.01f));
            const glm::dvec3& origin = renderer->GetRenderOrigin();
            grid = Renderer2D::MakeGrid(placement.Center, origin, cell, 1, distance);
            const float floorTile = PreviewFloor::TileSize(placement.Radius);
            const float floorSide = floorTile * static_cast<float>(PreviewFloor::SideTiles(placement.Radius, floorTile));
            grid.gridFadeSize = floorSide * 0.5f;
            grid.originC = static_cast<float>(placement.Bottom - origin.y);
            grid.originA = grid.centerA + 4.0f * grid.gridFadeSize;
            grid.originB = grid.centerB + 4.0f * grid.gridFadeSize;
        }
        renderer->SubmitExtraView(view, camera, nri::Extent2D{ width, height }, showGrid ? &grid : nullptr, true, flags);

        if (cameraOut)
        {
            // Around the asset's centre (float precision is enough there): the camera's view and a projection with y up.
            const glm::vec3 eye = glm::vec3(camera.GetPosition() - placement.Center);
            const glm::mat4 viewMatrix = glm::lookAt(eye, eye + camera.GetForwardDirection(), camera.GetUpDirection());
            const glm::mat4 projection = glm::perspective(glm::radians(FieldOfView), aspect, nearClip, distance * 4.0f);
            cameraOut->ViewProjection = projection * viewMatrix;
            cameraOut->LocalCenter = placement.LocalCenter;
            cameraOut->Distance = distance;
            cameraOut->Radius = placement.Radius;
        }
    }
}

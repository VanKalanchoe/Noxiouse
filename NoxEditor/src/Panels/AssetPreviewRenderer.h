#pragma once

#include <map>
#include <array>
#include <filesystem>
#include <functional>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <glm/glm.hpp>

#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Asset/PrimitiveShapes.h"
#include "NoxCore/Core/Ref.h"
#include "NoxCore/Renderer/Texture2D.h"

namespace Nox
{
    class Renderer;

    // How the Material window shows its material: on which shape, from where (degrees; the camera turns around the shape) and how
    // close (1 = the shape fills the view; smaller is closer).
    // How a preview is lit: by two lights of its own that turn with its camera, as Unity's and Godot's material previews are lit
    // (a white key light from the upper left in front, the brightness of a new scene's sun; a dimmer, slightly blue fill light from
    // the right), LightYaw / LightPitch turning them further (degrees, round the camera's up and right axes; UE's "L + drag"); or by
    // the open scene's lights (SceneLights). With their own lights they also have their own environment (ambient light and
    // reflections: the sky of a new scene, without clouds, Renderer::SetPreviewEnvironment); with the scene's, the scene's.
    struct PreviewLighting
    {
        bool SceneLights = false;
        float LightYaw = 0.0f;
        float LightPitch = 0.0f;
    };

    // A preview's own cluster LOD settings (the Mesh window's; Renderer::SetExtraViewLod), so changing them leaves the scene's viewports
    // as they are: the error a cluster may have in pixels (as the Render Graph window's LOD Error (px)) and Full Detail (only the
    // original clusters). Own false: the renderer's settings.
    struct PreviewLod
    {
        bool Own = false;
        float ErrorPixels = 1.0f;
        bool FullDetail = false;
    };

    struct LivePreviewOptions
    {
        PrimitiveShape Shape = PrimitiveShape::Sphere;
        float Pitch = 22.0f;
        float Yaw = -35.0f;
        float Zoom = 1.0f;
        PreviewLighting Lighting;
        // The Mesh window's view modes: base colours without lighting, the triangles' edges over the image, each cluster in the
        // colour of its LOD level (Renderer::ExtraViewUnlit / ExtraViewWireframe / ExtraViewClusterLod).
        bool Unlit = false;
        bool Wireframe = false;
        bool ClusterLod = false;
        PreviewLod Lod;
        // The Mesh window's animation bar: a skeletal mesh posed by these skinning matrices this frame (ApplyPoseToSkeleton's, the
        // skin's joints' global * inverse bind); empty: its rest pose.
        std::vector<glm::mat4> Bones;
        // The Mesh window's Morph Targets tab: weights by target name this frame (a target not named: its default weight).
        std::map<std::string, float> MorphWeights;
        // Shown in the preview scene (UE's asset editors; PreviewScene.h, the current Preview Scene Settings profile): a floor under
        // the asset with the grid on it, one directional light that casts shadows and the profile's environment behind and as sky
        // lighting. Off: the asset alone on the dark backdrop, lit by the two camera-relative lights (as the thumbnails are).
        bool Scene = false;
    };

    // Where a live preview's camera was last frame, for what the window draws over the picture (the Mesh window's bones): a point in
    // the previewed asset's own space projects with ViewProjection * (point - LocalCenter, 1) (clip space, y up); Distance is from
    // the camera to the asset's centre (world units).
    struct LivePreviewCamera
    {
        glm::mat4 ViewProjection{ 1.0f };
        glm::vec3 LocalCenter{ 0.0f };
        float Distance = 0.0f;
        float Radius = 0.0f; // the asset's bounding sphere (world units)
    };

    // Rendered previews of assets (docs/plans/Editor_Features_Plan_2026-10.md B1 / B2), drawn by the renderer's extra views
    // (Renderer::SubmitExtraView with preview on). The asset is placed on a preview stage 10 km below the world -- out of every
    // camera's sight, and the preview views trace no shadow rays, so the scene above casts nothing on it -- and a camera framing it
    // from the front right draws it raster only, lit by the scene's lights and environment.
    //  - Thumbnails of meshes, static meshes and materials (on a sphere), one at a time over a few frames, kept as textures
    //    for the session (the Content Browser's tiles) and on disk in the project's Cache/Thumbnails (read back from the GPU),
    //    so the next session shows them at once; one older than its asset's file is drawn again.
    //  - The Material Editor's live sphere, drawn every frame it is shown, so edits show at once.
    class AssetPreviewRenderer
    {
    public:
        static AssetPreviewRenderer& Get();

        // The renderer the previews draw with (the editor's; it outlives the editor layer, which clears this on its way out).
        static void SetRenderer(Renderer* renderer);
        // Where material previews get their shapes (EditorLayer: the shape assets, made the first time each is needed).
        void SetShapeProvider(std::function<AssetHandle(PrimitiveShape)> provider) { m_ShapeProvider = std::move(provider); }
        // Once per frame before ImGui (EditorLayer::OnUpdate): advances the thumbnail being drawn and takes the live preview down
        // when nothing showed it last frame.
        void Update();
        // Drops the GPU instances and textures (the project or scene goes away).
        void Clear();

        static bool CanRender(AssetType type);
        // The rendered thumbnail, null until drawn: asking for it queues it (the ones asked for most recently go first).
        Ref<Texture2D> GetThumbnail(AssetHandle handle);
        // Drawn again on the next request (a material was edited).
        void Invalidate(AssetHandle handle);

        // The material on a shape (options), `width` x `height` pixels, null until the first image is drawn. Call every frame it is
        // shown.
        // A mesh or static mesh shows itself (options.Shape is not used).
        Texture2D* GetLivePreview(AssetHandle material, uint32_t width, uint32_t height, const LivePreviewOptions& options = {});
        // The asset's draws changed (a mesh's material slots): its live previews place it again on their next frame, its thumbnail
        // is drawn again.
        void RefreshAsset(AssetHandle asset);
        // The camera of the live preview showing this asset, false when none does.
        bool GetLivePreviewCamera(AssetHandle asset, LivePreviewCamera& out) const;
        // A skeletal mesh posed by a clip at `time` seconds (the Animation Clip window), square at `size` pixels, null until the first
        // image is drawn. Call every frame it is shown.
        Texture2D* GetAnimationPreview(AssetHandle mesh, AssetHandle skeleton, AssetHandle clip, float time, uint32_t size);
        // A skeletal mesh in a pose the caller worked out (skinning matrices, e.g. an animation graph's: the graph editor's
        // preview), square at `size` pixels; the same stage as GetAnimationPreview (one of them a frame). `sources`: assets it uses
        // (kept loaded). Call every frame it is shown.
        Texture2D* GetPosePreview(AssetHandle mesh, const std::vector<glm::mat4>& bones, const std::vector<AssetHandle>& sources, uint32_t size);
        // The preview scene's Environment Cube Map when it could not be read (the sky of a new scene is shown instead); empty: none.
        const std::filesystem::path& GetFailedEnvironment() const { return m_FailedEnvironment; }
        // Reads the Environment Cube Map again (it was fixed on disk, or picked again).
        void RetryEnvironment() { m_FailedEnvironment.clear(); }
        // The assets on the stage right now (EditorLayer::UnloadUnusedAssets keeps them loaded).
        void CollectAssetReferences(std::unordered_set<AssetHandle>& out) const;

    private:
        AssetPreviewRenderer() = default;

        struct Placement
        {
            AssetHandle Asset = 0;
            std::vector<AssetHandle> Assets; // what it draws with (the asset, the sphere, materials)
            std::vector<uint32_t> Instances;
            glm::dvec3 Center{ 0.0 }; // world (double precision: large world coordinates)
            glm::vec3 LocalCenter{ 0.0f }; // the same point in the asset's own space
            float Radius = 1.0f;
            double Bottom = 0.0; // the lowest point of its bounds (world y): where the preview scene's floor goes
            std::vector<uint32_t> FloorInstances; // the preview scene's floor under it, while shown
        };
        // Puts the asset (a mesh, or a material on the sphere) on the stage `stageOffset` from the render origin; false while its assets still load
        // (allowStandIns: the mesh's embedded materials may stand in for .nmat files still loading).
        // (shape: what a material is shown on)
        bool Place(AssetHandle asset, const glm::vec3& stageOffset, Placement& out, bool allowStandIns,
                   PrimitiveShape shape = PrimitiveShape::Sphere);
        void Remove(Placement& placement);
        // From the front right and a little above by default (pitch / yaw in degrees), the bounds' sphere filling the view times framing.
        // Lit by the preview's own lights unless lighting says the scene's (thumbnails and the animation preview: always its own).
        // `options` (a live preview's): its view modes and LOD settings; `camera`: where its camera is, for GetLivePreviewCamera.
        // `scene`: in the preview scene (LivePreviewOptions::Scene): floor, grid, the profile's light, environment and shadows.
        void Submit(uint32_t view, Placement& placement, uint32_t width, uint32_t height, float framing = 1.0f,
                    float pitch = 22.0f, float yaw = -35.0f, const PreviewLighting& lighting = {}, const LivePreviewOptions* options = nullptr,
                    LivePreviewCamera* camera = nullptr, bool scene = false);
        // The preview scene's floor (PreviewFloor): a slab `sideTiles` tiles across in tile units, in memory (one per size and project),
        // made the first time it is needed -- its texture registered with the renderer the first time; 0 without a project or renderer.
        AssetHandle FloorMesh(uint32_t sideTiles);
        // Puts the floor under the placement (shown) or takes it away.
        void UpdateFloor(Placement& placement, bool shown);

        // The thumbnail cache on disk: <project>/Cache/Thumbnails/<handle>.nthumb (width, height, the image's 4-byte texels).
        static std::filesystem::path CachePath(AssetHandle handle);
        // The cached image as a texture, when the file is there and newer than the asset's own file.
        bool LoadCached(AssetHandle handle);
        // Once the GPU has copied the image back (a few frames later), unless the asset changed meanwhile: the image drawn at twice
        // the size is averaged down to the thumbnail's size (smooth edges), shown in place of the large one and written to the cache.
        void SaveCached(AssetHandle handle, Ref<Texture2D> image);
        // An uploaded copy of read-back texels (the extra views' format), or null.
        static Ref<Texture2D> UploadPixels(std::vector<uint8_t>& pixels, uint32_t width, uint32_t height);

        struct Job
        {
            Placement Placed;
            AssetHandle Asset = 0;
            uint32_t Frames = 0;      // frames since it was placed (drawn in each)
            uint32_t WaitFrames = 0;  // frames waiting for its assets
            bool IsPlaced = false;
            uint32_t Generation = 0;  // m_Generations[Asset] when it started: an edit meanwhile makes its image out of date
            bool UsesShaders = false; // draws a material with a material graph or a Material Shader (redrawn after their builds)
        };

        struct LiveSlot
        {
            Placement Placed;
            PrimitiveShape Shape = PrimitiveShape::Sphere;
            uint64_t RequestedFrame = 0;
            LivePreviewCamera Camera;
        };

        static constexpr uint32_t MaxLiveSlots = 4;

        std::function<AssetHandle(PrimitiveShape)> m_ShapeProvider;
        std::unordered_map<AssetHandle, Ref<Texture2D>> m_Thumbnails;
        std::unordered_set<AssetHandle> m_StaleThumbnails;       // invalidated: keep showing previous image while re-rendering
        std::unordered_map<AssetHandle, uint64_t> m_LastUsed;   // frame of the last request, for eviction
        std::unordered_map<AssetHandle, uint64_t> m_Requests;   // waiting thumbnails and the frame they were last asked for
        std::unordered_map<AssetHandle, bool> m_Failed;          // could not be drawn (no geometry, never loaded)
        std::unordered_set<AssetHandle> m_DiskChecked;           // looked for on disk already (this session)
        std::vector<AssetHandle> m_DiskQueue;                    // to look for on disk (a few a frame)
        std::unordered_map<AssetHandle, uint32_t> m_Generations; // bumped by Invalidate: a readback of an older image is not saved
        // Thumbnails that draw a material with a material graph or a Material Shader: drawn again when the renderer finishes building
        // those (a graph edited, or the build still running when the thumbnail was drawn: it showed the previous shader).
        std::unordered_set<AssetHandle> m_ShaderThumbnails;
        uint64_t m_SeenCustomLitVersion = 0;
        bool m_SeenCustomLitBuilding = false;
        bool UsesMaterialShaders(const Placement& placement) const;
        std::optional<Job> m_Job;

        std::array<LiveSlot, MaxLiveSlots> m_LiveSlots;
        Placement m_Animated;
        std::vector<AssetHandle> m_AnimatedSources; // its skeleton and clip
        std::vector<glm::mat4> m_AnimatedBones;
        uint64_t m_AnimatedRequestedFrame = 0;
        uint64_t m_Frame = 0;
        double m_LastUpdateSeconds = -1.0;

        std::unordered_map<uint32_t, AssetHandle> m_FloorMeshes; // by tiles across
        const void* m_FloorProject = nullptr; // the project the floor meshes were made in (memory assets go with their project)
        bool m_FloorTextureRegistered = false;
        std::filesystem::path m_FailedEnvironment;
    };
}

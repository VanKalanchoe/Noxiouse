#pragma once
#include <cmath>
#include <map>
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <span>
#include "Renderer2D.h"
#include "NoxCore/Renderer/ShadowMapScroll.h"
#include "NoxCore/Core/Window.h"
#include "Mesh.h"
#include <mutex>
#include <shared_mutex>
#include <atomic>
#include <future>
#include <optional>
#include <variant>
#include <unordered_map>

#include "GeometryArena.h"
#include "VoxelRayScene.h"
#include "MemoryBudget.h"
#include "UploadManager.h"
#include "GeometryStreamer.h"
#include "VirtualTextureStreamer.h"
#include "NoxCore/Core/WorldUnits.h"
#include "PostProcessSettings.h"
#include "NoxCore/Project/ProjectRendererSettings.h"
#include "CustomLitShaders.h"
#include "StartupScreen.h"
#include "MaterialGraph.h"
#include "GpuScene.h"
#include "LightGrid.h"
#include "ShadowAtlasTiles.h"
#include "NoxCore/Voxel/VoxelGpuData.h"
#include "NoxCore/UI/UIScreenEffect.h"
#include <NRIRenderGraph/RenderGraph.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Rendering/UIFont.h>
#include <NRIHPP/NRIExtensions.hpp>

namespace Nox
{
    class VolumeAsset;
    namespace Voxel { class VoxelSceneWorld; }
    using nri::RenderGraph;
    using nri::RGBuilder;
    using nri::RGPassContext;
    using nri::RGSubmission;
    using nri::RGFrameDesc;
    using nri::RGTexture;
    using nri::RGBuffer;
    using nri::RGResourceKind;
    using nri::RGImportAccess;
    using nri::RGSize;
    using nri::RGTextureDesc;
    using nri::RGBufferDesc;
    using nri::RGTextureHistory;
    using nri::RGBufferHistory;
    using nri::RGTextureAccess;
    using nri::RGBufferAccess;
    using nri::RGSynchronization;
    using nri::RGPassFlags;
    using nri::RGViewport;
    using nri::RGInvalidIndex;
    using nri::RGMaxHistoryLength;
    using nri::RGBlackboard;
    using nri::RGResourcePool;
    using nri::RGTextureKey;
    using nri::RGBufferKey;
    using nri::RGFrameReport;
    using nri::WriteRenderGraphDot;
    using nri::RGProfilerHooks;
    using nri::RGTaskDispatcher;
    using nri::RGLogLevel;
    using nri::RGLogCallback;
}

// Forward declaration only -- the RTXDI SDK must never be #included from this header (it's engine-
// public, pulled in by EditorLayer.cpp and others). Renderer.cpp is the only place that includes
// <Rtxdi/PT/ReSTIRPT.h> and touches this type; ~Renderer() is declared here but defined out-of-line in
// Renderer.cpp, which is what lets std::unique_ptr<rtxdi::ReSTIRPTContext> work with just this forward
// declaration (same reasoning NRI itself uses to keep Vulkan-specific types out of the engine-facing API).
namespace rtxdi { class ReSTIRPTContext; }

const std::string MODEL_PATH = "assets/models/viking_room.obj";
const std::string MODEL_PATH_GLTF = "assets/models/viking_room.glb";
const std::string MODEL_PATH_GLTF_STANDFORD = "assets/models/stanford_bunny/stanford_bunny.gltf";
const std::string MODEL_PATH_FOX_GLTF = "assets/models/Fox/Fox.gltf";
const std::string MODEL_PATH_GLTF_BIOHAZAR_Crate = "assets/models/Biohazard_Crate/Model/Untitled.gltf";
const std::string TEXTURE_PATH_FOX = "assets/models/Fox/Texture.png";
const std::string TEXTURE_PATH = "assets/textures/viking_room.ktx2";

// 2 quads
/*const std::vector<Vertex> vertices = {
    {{-0.5f, -0.5f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f}},
    {{0.5f, -0.5f, 0.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f}},
    {{0.5f, 0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
    {{-0.5f, 0.5f, 0.0f}, {1.0f, 1.0f, 1.0f}, {0.0f, 1.0f}},

    {{-0.5f, -0.5f, -0.5f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f}},
    {{0.5f, -0.5f, -0.5f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f}},
    {{0.5f, 0.5f, -0.5f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
    {{-0.5f, 0.5f, -0.5f}, {1.0f, 1.0f, 1.0f}, {0.0f, 1.0f}}
};

const std::vector<uint16_t> indices = {
    0, 1, 2, 2, 3, 0,
    4, 5, 6, 6, 7, 4
};*/

// This per-model data will be accessed via resource heaps
struct ModelData // not used was a example for descriptor heap buffer 
    //but im using bda need to remove this later with createDescriptorHeaps commented out thing
{
    glm::vec4 pos;
    glm::vec4 color;
};

struct PushConstantBlock
{
    uint64_t matrixReference;
    uint64_t vertexReference;
    uint64_t instanceReference;
};

inline int32_t selectedSampler{0};

inline std::vector<std::string> samplerNames{"Linear", "Nearest"};

namespace NoxUI { class UIViewportManager; }

namespace Nox
{
    class VolumeAsset;
    enum class NRDReflectionDenoiser : uint8_t
    {
        Off = 0,
        REBLUR = 1,
        RELAX = 2
    };

    enum class NRDDiffuseDenoiser : uint8_t
    {
        Off = 0,
        REBLUR = 1,
        RELAX = 2
    };

    struct ProjectRendererSettings;
    struct FrameGraphResources;
    struct ViewDrawResources;
    struct CullingJob; // (Passes/FrameGraphResources.h)

    struct ASBuildDesc
    {
        nri::AccelerationStructureType type = NRI_ACCELERATION_STRUCTURE_BOTTOM_LEVEL;
        uint32_t flags = 0;
        std::vector<nri::AccelerationStructureTrianglesDesc> triangles;
        nri::AccelerationStructureInstancesDesc instances{};

        NriAccelerationStructureBuildDesc toNri() const
        {
            return NriAccelerationStructureBuildDesc{
                .type = type,
                .flags = flags,
                .triangles = triangles.empty() ? nullptr : triangles.data(),
                .triangleCount = static_cast<uint32_t>(triangles.size()),
                .instances = instances
            };
        }
    };

    struct MeshBLAS
    {
        nri::Buffer storageBuffer;
        nri::AccelerationStructure as;
        uint64_t serial = 0; // which mesh's BLAS this is: ids are reused, a compaction must find the BLAS it measured
        // Destroyed backwards, so `as` goes before its buffer. Never overwrite a live one by assignment (that runs the members forwards
        // and frees the buffer under the structure): move it out first, or reset `as` then `storageBuffer`.
    };

    // A texture on its way to the GPU (§5.11.4): created with staging on the main thread, its texels written into the
    // staging from any thread, copied and published on the main thread. A streamed texture's image holds only its
    // resident mips (§5.12): image mip 0 is the texture's mip FirstMip.
    struct TextureUpload
    {
        Ref<Texture2D> Texture;
        StagingSpan Staging;            // the uploaded mips (image mips 0..MipOffsets.size()-1), empty when none
        std::vector<size_t> MipOffsets; // of each uploaded mip in Staging
        uint32_t FirstMip = 0;
    };

    // One submesh's geometry on its way to the GPU: ranges and staging on the main thread, the staging written from
    // any thread (Renderer::WriteMeshUpload), copies recorded and the mesh published on the main thread.
    // The texture asset a material's texture path names (MaterialData stores source paths): the cooked .ntex beside it, else the
    // source registered as itself. Main thread (cached).
    AssetHandle FindTextureAsset(const std::string& texturePath);
    // A texture made in code that materials name like a file (a MaterialData texture path): the engine's own content with no file in
    // the project (Unreal's /Engine content; here the preview scene's floor, "Engine/PreviewFloor"). Main thread. Registering a name
    // again replaces its texture; nullptr removes it. Held until the renderer shuts down.
    void RegisterEngineTexture(const std::string& name, Ref<Texture2D> texture);

    struct MeshUpload
    {
        MeshHandle Handle;
        StagingSpan Staging;
        shaderio::GpuMesh GpuMesh{}; // counts and bounds, filled by WriteMeshUpload
        std::shared_ptr<const SkinBounds> PosedBounds; // a skinned mesh's (WriteMeshUpload)
        bool IsOpaque = true;
        bool FastBuildBlas = false; // MeshData::FastBuildBlas
        // Geometry that streams (§5.7.2): what the geometry streamer keeps once the mesh is published; null otherwise.
        std::shared_ptr<StreamedMeshSource> Streaming;
    };

    // Everything whose release must wait for the frames that could still reference it (§5.8.4): a GPU buffer to
    // destroy, the last reference to an asset to drop, or a mesh's geometry ranges and BLAS id to return.
    struct DeferredTextureSlot
    {
        uint32_t slot = ~0u;
        Ref<Asset> asset;
    };

    struct DeferredRelease
    {
        uint32_t framesRemaining = MAX_FRAMES_IN_FLIGHT;
        std::variant<nri::Buffer, Ref<Asset>, MeshHandle, MeshBLAS, DeferredTextureSlot> payload;
    };

    struct PickRequest
    {
        int32_t x = -1;
        int32_t y = -1;
        uint32_t width = 1; // Default 1 for single click
        uint32_t height = 1; // Default 1 for single click
        bool active = false;
        uint64_t frameNumber = 0; // scene frame whose entity IDs were copied (set when the copy is recorded)
        // The block of depth values copied around the first pixel (the measure tool looks for the nearest drawn pixel in it).
        int32_t patchX = 0;
        int32_t patchY = 0;
        uint32_t patchWidth = 1;
        uint32_t patchHeight = 1;
    };

    // Entity IDs of the newest pick copy whose frame has finished on the GPU (§5.3 frame-ID readbacks).
    struct PickResult
    {
        PickRequest request;
        std::vector<int32_t> pixels;
        std::vector<float> depthPatch; // reverse-Z depths around the first pixel, row by row (0 = nothing drawn there)
        bool hasDepth = false;
    };

    // Procedural sky (SkyAtmosphere.slang, Hillaire 2020): Earth's atmosphere lit by the sun, used as the scene environment
    // instead of an HDR file. Scales multiply the Earth defaults.
    struct SkyAtmosphereSettings
    {
        glm::vec3 SunDirection{ 0.0f, 1.0f, 0.0f }; // world space, towards the sun
        glm::vec3 SunIlluminance{ 1.0f };           // the directional light's color * intensity
        glm::vec3 GroundAlbedo{ 0.34f, 0.42f, 0.54f };
        float RayleighScale = 1.0f;                 // air: the blue of the sky, the red of sunsets
        float MieScale = 1.0f;                      // haze / aerosols: the bright glow around the sun
        float OzoneScale = 1.0f;                    // the blue tint of twilight
        float MieAnisotropy = 0.8f;                 // how strongly haze scatters forward (0 = evenly)
        float AltitudeKm = 0.0f;                    // the viewer's height above the ground
        float SunAngularRadius = 0.004675f;         // radians: the disc the skybox draws (the light's angular diameter / 2)
        float AerialPerspectiveScale = 1.0f;        // multiplies view distances for the haze on the scene (UE's distance scale)
        // Volumetric clouds, raymarched into the environment with the sky.
        bool Clouds = true;
        float CloudCoverage = 0.35f;                // 0 = clear, 1 = overcast
        float CloudDensity = 1.0f;
        float CloudBottomKm = 1.5f;
        float CloudThicknessKm = 2.0f;
        float CloudScaleKm = 8.0f;                  // one tile of the shape noise: clouds of ~2 km
        glm::vec2 CloudOffsetKm{ 0.0f };            // moves them
        glm::vec2 CloudWindKmPerSecond{ 0.0f };     // and moves them on over time (x, z)
        // Night: the moon lights the air and the clouds like the sun (MoonIlluminance 0 by day: it does not count then); the
        // skybox draws its disc and the stars.
        glm::vec3 MoonDirection{ 0.0f, -1.0f, 0.0f };
        glm::vec3 MoonIlluminance{ 0.0f };          // above the atmosphere, its lit fraction included
        glm::vec3 MoonDiscIlluminance{ 0.0f };      // a full moon's light, for its disc (the skybox shades the phase); 0 = no moon
        float MoonAngularRadius = 0.0046f;          // radians
        float StarIntensity = 0.0f;                 // 0 = no stars (daylight)

        bool operator==(const SkyAtmosphereSettings&) const = default;
    };

    // Exponential height fog (HeightFog.slang): density(y) = DensityPerKm * exp(-FalloffPerKm * (y - BaseHeight)).
    struct HeightFogSettings
    {
        bool Enabled = false;
        float DensityPerKm = 0.5f;   // extinction per km at BaseHeight
        float FalloffPerKm = 5.0f;   // density halves every ln(2) / falloff km upwards
        float BaseHeight = 0.0f;     // world units
        float StartDistance = 0.0f;  // world units: no fog closer than this
        float MaxOpacity = 1.0f;
        glm::vec3 Color{ 1.0f };     // tint of the environment's light (FromEnvironment) or the fog's own radiance
        bool FromEnvironment = true;
        glm::vec3 SunDirection{ 0.0f, 1.0f, 0.0f }; // towards the sun
        glm::vec3 SunColor{ 0.0f };  // the sun's illuminance * the fog's directional scattering
        float SunExponent = 8.0f;
    };

    // A box of water, its top the surface (the Water component; Water.slang).
    struct WaterSettings
    {
        bool Enabled = false;
        glm::dvec3 Min{ 0.0 }, Max{ 0.0 };          // world units
        glm::vec3 Extinction{ 0.0f };               // per metre
        glm::vec3 ScatterColor{ 0.0f };
        glm::vec3 SunDirection{ 0.0f, 1.0f, 0.0f }; // towards the sun
        glm::vec3 SunColor{ 0.0f };                 // the light a level surface sends on of it
        float Caustics = 0.0f;
    };

    class Renderer
    {
    public:
        // `onWindowShown`: called once the main window is shown, right before the swapchain (a window made hidden while a splash
        // covered the start is shown then; the application closes its splash in it).
        Renderer(std::shared_ptr<Nox::Window> window, bool isEditor, std::function<void()> onWindowShown = {});
        ~Renderer();

        NoxUI::UIDrawList* GetUIDrawList() { return &m_uiDrawList; }
        // The game's UI over the frame, a layer after the other: documents with a screen effect are a layer each (their own draw list, kept
        // by the caller until the frame is drawn), what lies between them shares one the renderer keeps.
        void SubmitGameUILayer(const NoxUI::UIDrawList* drawList, const UIScreenEffect& effect);
        NoxUI::UIDrawList* AddGameUILayer(const glm::vec2& viewport);

        struct WorldUISurface
        {
            const NoxUI::UIDrawList* DrawList = nullptr;
            Ref<Texture2D> Target;
            uint32_t ViewportSlot = 0;
        };
        void SubmitWorldUISurface(const NoxUI::UIDrawList* drawList, const Ref<Texture2D>& target, uint32_t viewportSlot);
        void ClearGameUISubmissions();
        Ref<Texture2D> CreateWorldUITexture(uint32_t width, uint32_t height);
        void ReleaseGameUIViewportSlot(uint32_t viewportSlot);

        void InitNoxUI(NoxUI::UIViewportManager* viewportManager = nullptr);
        void ShutdownNoxUI();
        Utils::NOXWatcher& GetFileWatcher() { return m_fileWatcher; }

        void WaitDeviceIdle();
        uint32_t GetCurrentFrameIndex() const { return frameIndex; }

        // Call this from EditorLayer during mouse hover/click
        // Single click (1x1)
        void setPickRequest(int32_t x, int32_t y, bool active = true)
        {
            m_pickRequest = {x, y, 1, 1, active};
        }

        // Box drag (WxH)
        void setBoxPickRequest(int32_t x, int32_t y, uint32_t width, uint32_t height)
        {
            m_pickRequest = {x, y, width, height, true};
        }

        // Newest completed pick (1x1 hover or first pixel of a box); reads a CPU copy, never an in-flight GPU buffer.
        int32_t getPickedEntityID() const;

        // All unique entity IDs of the newest completed pick area
        std::vector<int32_t> getPickedEntityIDs() const;
        // Scene frame the newest completed pick was taken in.
        uint64_t getPickedFrameNumber() const { return m_pickResult.request.frameNumber; }
        // Depth near the first pixel of the newest completed pick: the pixel itself when something is drawn there, else the closest drawn
        // pixel within `radius` pixels (x, y = that pixel; depth 0 when nothing is drawn near). Reverse-Z infinite projection: depth = near /
        // view depth. False before the first pick completed.
        bool getPickedDepth(int32_t& x, int32_t& y, float& depth, int32_t radius = 0) const;

        void SetSelectedEntityID(const std::vector<int32_t>& entityIDs) { m_SelectedEntityIDs = entityIDs; }

        // Render graph tooling (editor panel): report, validation, synchronization strategy.
        RenderGraph& getRenderGraph() { return m_renderGraph; }
        const RenderGraph& getRenderGraph() const { return m_renderGraph; }
        // The Profiler frame (TimelineFrame::Number) the render graph's current report was built in: its GPU scopes are that
        // frame's (both are recorded in the same RenderGraph::Execute). 0 without NOX_PROFILE_STATS.
        uint64_t getRenderGraphReportProfilerFrame() const { return m_renderGraphReportProfilerFrame; }

        // Texture inspection: while Name is set, that render graph texture is converted to a displayable image every frame
        // (RenderGraph::InspectTexture) and the raw value of the probe texel is read back.
        struct TextureInspection
        {
            std::string Name;           // empty: off
            uint32_t Occurrence = 0;    // n-th texture with that name (history slots share it)
            uint32_t Mip = 0;
            float Exposure = 1.0f;      // float formats
            uint32_t ChannelMask = 0xF; // bits R, G, B, A
            bool DepthCurve = false;    // reverse-Z curve, for depth kept in a color format (the Hi-Z pyramid)
            int32_t ProbeX = -1;        // texel in mip coordinates; -1: none
            int32_t ProbeY = -1;
        };
        void setTextureInspection(const TextureInspection& inspection) { m_textureInspection = inspection; }
        const TextureInspection& getTextureInspection() const { return m_textureInspection; }
        // Display image of the last inspected frame, nullptr when nothing is inspected. Stays valid for a few frames after
        // its size changes (render graph history).
        NriTexture getInspectionImage() const { return m_inspectionImage; }
        // Physical description of the inspected texture (imports: size only).
        const RGTextureKey& getInspectedTextureKey() const { return m_inspectedTextureKey; }
        // Raw value of the probe texel from the newest finished frame that probed it.
        bool getInspectionProbe(glm::vec4& outValue) const
        {
            outValue = m_inspectionProbeValue;
            return m_inspectionProbeValid;
        }

        void drawFrame();
        void resizeWindow();
        // The start-up screen (StartupScreen): a step of a layer's own start shown in the main window ("Opening MyGame"), drawn now;
        // nothing once the start is over (any time after the first frame).
        void showStartupStep(const std::string& step, const std::string& detail = {});
        bool isStarting() const { return static_cast<bool>(m_startupScreen); }
        // Called by the frame loop before the first frame's layers: the pipelines still building on the pool (made after the
        // start's wait, built while the layers attached) are waited for with the screen drawn, then the screen goes. Without it the
        // first frame's binds waited for them with a frozen window.
        // Called before anything starts that wants its end (a game's scripts and network, the editor's project): from here a closed window is
        // for finishStartup and the frame loop. Before, it ends the process at once.
        void programLayersStart();
        // False: the player closed the window meanwhile. The program ends then, without a first frame.
        bool finishStartup();

        void BeginScene(const Camera& camera, const glm::dmat4& cameraWorldMatrix);
        // Large world coordinates (Engine_Architecture_Plan_2026.md §5.14a): the GPU's world space is centred on this point, which
        // follows the camera in steps of RenderOriginStep (BeginScene moves it). Everything the GPU sees -- transforms, lights,
        // the camera, overlays -- is relative to it, in float, so it stays exact however far from the world's origin the camera is.
        const glm::dvec3& GetRenderOrigin() const { return m_renderOrigin; }
        glm::vec3 ToRenderSpace(const glm::dvec3& world) const { return glm::vec3(world - m_renderOrigin); }
        glm::mat4 ToRenderSpace(const glm::dmat4& world) const;
        glm::dvec3 FromRenderSpace(const glm::vec3& relative) const { return m_renderOrigin + glm::dvec3(relative); }
        glm::dmat4 FromRenderSpace(const glm::mat4& relative) const
        {
            glm::dmat4 world(relative);
            world[3] += glm::dvec4(m_renderOrigin, 0.0);
            return world;
        }
        // How far (meters, along any axis) the camera goes from the render origin before the origin moves to it.
        static constexpr float RenderOriginStepMeters = 1024.0f;
        void BeginScene(const EditorCamera& camera);
        void EndScene();

        // Rebuild the image-based lighting set for a scene environment. Equirectangular
        // HDR files are converted to a cubemap; DDS cubemaps are uploaded directly.
        // `rotation` turns the map around world +Y (radians), baked into the cubemap so the skybox, IBL, reflections, DDGI
        // and the path tracer all see it; a new angle on the same map is applied once it has stopped changing for a moment.
        void SetEnvironmentMap(const std::filesystem::path& path, float rotation = 0.0f);
        // Use the procedural sky as the scene environment (skybox with the sun's disc, IBL, reflections, DDGI, path tracer
        // misses). Called every frame while the scene wants it; a frame in which the settings changed updates the sky and
        // its IBL inside the frame (a few compute passes, no wait). SetEnvironmentMap switches back to a texture or none.
        void SetProceduralSky(const SkyAtmosphereSettings& settings);
        // This frame's background instead of the sky (Environment 2D), as it looks on the screen, in linear light. A frame that shows
        // nothing of a 3D world then leaves its passes out (drawsOnly2D).
        void SetBackground2D(const glm::vec3& color) { m_background2D = color; }
        // The air's transmittance from the viewer (sky.AltitudeKm, scales of sky) towards a light in `direction` (normalized),
        // as SkyAtmosphere.slang's atmosphere has it: what reaches the ground of the sun's or the moon's light. Fades to 0 as a
        // disc of angularRadius (radians) sinks below the horizon.
        static glm::vec3 ComputeSkyTransmittance(const SkyAtmosphereSettings& sky, const glm::vec3& direction, float angularRadius);
        // Per frame, main thread (Scene::SetRenderer): the fog of the scene's environment, or disabled.
        void SetHeightFog(const HeightFogSettings& settings) { m_heightFog = settings; }
        void SetWater(const WaterSettings& settings) { m_water = settings; }
        // On while land streams in as meshes (VoxelFarLandMeshes): the geometry streams keep some memory of removed meshes for the next ones
        // (GeometryArena::SetIdleBytes). Off, the default: given back at once.
        static void SetGeometryStreamingLand(bool streaming);

        // GPU scene (§5.5), main thread. Mesh entities live on the GPU until their owner changes them; the renderer
        // uploads only what changed.
        // The scene that renders registers its entities. Returns true when sceneID takes over: every instance of the
        // previous owner is gone and the scene registers all of its entities again.
        bool BindGpuScene(uint64_t sceneID);
        // One instance per drawn submesh, appended to outInstances. Returns false when an asset is not loaded yet (appended
        // to outMissingAssets, request it on the main thread): the entity is registered with what is loaded and has to be
        // registered again once it is.
        // hidden: registered but neither drawn nor ray traced until SetMeshInstancesHidden(false) (a streamed level being added).
        // rayTracedOnly: in the ray tracing scene only, never drawn by the raster passes (VX7: a voxel world's chunk meshes while Brick
        // Boxes or Compute Rays draw it).
        // distant: the land far away -- rasterized as any mesh, not ray traced, and no cached shadow map or light probe is redrawn when it
        // comes or goes.
        bool AddMeshInstances(const glm::dmat4& world, const MeshComponent& mesh, const MaterialComponent* material, int32_t entityID,
                              std::vector<uint32_t>& outInstances, std::vector<AssetHandle>& outMissingAssets, bool hidden = false,
                              bool rayTracedOnly = false, bool editorProxy = false, bool distant = false);
        void RemoveMeshInstances(std::span<const uint32_t> instances);
        void SetMeshInstancesHidden(std::span<const uint32_t> instances, bool hidden);
        void SetMeshInstancesRayTracedOnly(std::span<const uint32_t> instances, bool rayTracedOnly);
        void SetMeshInstancesTransform(std::span<const uint32_t> instances, const glm::dmat4& world);
        // Skinned instances, every frame: this frame's joint matrices.
        void SetMeshInstancesBones(std::span<const uint32_t> instances, std::span<const glm::mat4> bones);
        // This frame's morph target weights of an entity's instances, by target name (a target not named: its default weight).
        void SetMeshInstancesMorphWeights(std::span<const uint32_t> instances, const std::map<std::string, float>& weights);
        // An entity with material parameters (MaterialComponent::Parameters, a sequencer's): its slots' records repacked with the
        // parameters as they are now (every frame: a timeline animates them).
        void RefreshEntityMaterials(const MeshComponent& component, const MaterialComponent& material, int32_t entityID);
        bool HasMorphTargets(std::span<const uint32_t> instances) const
        {
            for (uint32_t instance : instances)
                if (m_gpuScene.GetInstanceMorphs(instance))
                    return true;
            return false;
        }
        // Entities whose instances lost their mesh (it was unloaded) since the last call: register them again.
        void ConsumeInvalidatedMeshEntities(std::vector<int32_t>& outEntityIDs) { outEntityIDs.swap(m_invalidatedMeshEntities); m_invalidatedMeshEntities.clear(); }
        // A material asset's data was edited: instances using it shade with the new data from this frame.
        static void MarkMaterialChanged(AssetHandle material);
        // A mesh's own (embedded) material data changed in place (DynamicMeshes::SetColor): every GPU material is packed again.
        static void MarkMeshMaterialsChanged();

        // Per frame, from the scene's submit systems (one call at a time): an emitter's particles, drawn after the forward pass
        // (Particles.slang; docs/plans/Hybrid_Renderer_Plan_2026-10.md §6). Alpha-blended emitters are sorted back to front here.
        struct ParticleBatchSettings
        {
            uint32_t TextureSlot = UINT32_MAX; // the flipbook sheet's bindless slot, UINT32_MAX: soft round dots
            uint32_t FlipbookColumns = 1;
            uint32_t FlipbookRows = 1;
            bool Additive = true;
            bool Lit = false;
            bool Soft = true;
            float SoftDistance = 0.0f;         // world units
        };
        void SubmitParticles(const ParticleBatchSettings& settings, std::span<const shaderio::GpuParticle> particles);
        // GPU Compute VFX emitter (docs/plans/VFX_And_Volumes_Plan_2026-11.md step V1): simulated on the GPU in VfxPasses.cpp and drawn
        // indirectly by Particles.slang (entityId keys its persistent GPU particle pool across frames).
        struct VfxMeshParticleOptions
        {
            bool Enabled;
            bool AlignToVelocity;
            uint32_t VerticesOffset;
            uint32_t IndicesOffset;
            uint32_t TriangleCount; // 0: built-in 8-tri procedural crystal shard
            constexpr VfxMeshParticleOptions()
                : Enabled(false), AlignToVelocity(false), VerticesOffset(0), IndicesOffset(0), TriangleCount(0) {}
        };
        void SubmitGpuParticleEmitter(uint64_t entityId, const ParticleBatchSettings& settings,
                                      const shaderio::GpuVfxEmitterParams& params, bool restart, int32_t sceneEntityHandle = -1,
                                      const VfxMeshParticleOptions& meshOptions = VfxMeshParticleOptions());

        struct VfxRibbonSettings
        {
            uint32_t TextureSlot = 0xFFFFFFFFu;
            bool Additive = true;
            bool Soft = true;
            bool Beam = false;
            float SoftDistance = 0.0f; // world units
            float UvTileU = 1.0f;
            float UvScrollU = 0.0f;
        };
        void SubmitVfxRibbon(const VfxRibbonSettings& settings, std::span<const shaderio::GpuVfxRibbonNode> nodes);
        void SubmitVfxDecal(const shaderio::GpuVfxDecal& decal);
        void SubmitVfxDistortion(const shaderio::GpuVfxDistortion& distortion);

        struct GpuVolumeSubmission
        {
            uint64_t EntityId = 0;
            const VolumeAsset* Asset = nullptr;
            uint32_t FrameIndex = 0;
            shaderio::GpuHeterogeneousVolume Params{};
        };
        void SubmitHeterogeneousVolume(const GpuVolumeSubmission& submission);

        // The scene's voxel world (Scene::SubmitVoxelWorld; docs/plans/Voxel_Plan_2026-11.md, VX2), submitted each frame the scene updates -- or an
        // empty submission: then no voxel pass is recorded and the voxel buffers are freed (opt-in). A new world replaces the old one; its
        // chunks are uploaded a few each frame (SetVoxelUploadBudget), nearest the origin first. The renderer keeps the last submission.
        struct VoxelWorldSubmission
        {
            std::shared_ptr<const Voxel::VoxelSceneWorld> World;
            float VoxelSizeWorldUnits = 10.0f;
            int32_t EntityID = -1; // the G-buffer's entity id of voxel pixels (picking)
            bool Streaming = false; // an endless world (VX6)
        };
        void SubmitVoxelWorld(const VoxelWorldSubmission& submission) { m_voxelSubmission = submission; }
        // Primary visibility (Renderer Settings > Voxel World): VX2 measures both candidates before one is kept.
        enum class VoxelVisibility : uint8_t
        {
            BrickBoxes,  // cull the surface bricks, raster their boxes, walk the voxels in the pixel shader
            ComputeRays, // one compute ray per pixel through chunks, bricks and voxels
            ChunkMeshes  // the block preset's: binary-greedy-meshed parts drawn as ordinary meshes (the scene registers them: VoxelChunkMeshes.h)
        };
        // The chunk meshes' progress, from the scene each frame (for the settings line and the benchmark).
        struct VoxelChunkMeshStats
        {
            bool Building = false;
            uint32_t Parts = 0;
            uint32_t Uploaded = 0;
            uint64_t Quads = 0;
            uint64_t Triangles = 0;
            double BuildMs = 0.0;
            bool Drawn = false;
            uint32_t CoarseChunks = 0; // drawn coarse (level of detail)
        };
        void SetVoxelChunkMeshStats(const VoxelChunkMeshStats& stats) { m_voxelChunkMeshStats = stats; }
        const VoxelChunkMeshStats& GetVoxelChunkMeshStats() const { return m_voxelChunkMeshStats; }
        void SetVoxelVisibility(VoxelVisibility mode) { m_voxelVisibility = mode; }
        VoxelVisibility GetVoxelVisibility() const { return m_voxelVisibility; }
        void SetVoxelUploadBudget(float megabytesPerFrame) { m_voxelUploadBudgetMB = std::max(megabytesPerFrame, 1.0f); }
        float GetVoxelUploadBudget() const { return m_voxelUploadBudgetMB; }
        // Brick mips (VX6 part 2): chunks farther than this many voxels from the camera are drawn with their 2x coarser bricks, farther
        // than twice this with their 4x coarser ones (0: always full detail). In voxels, not metres: a voxel's size on screen is what
        // matters -- 640 is 64 m at 10 cm and 640 m for 1 m blocks (in metres, 64 m put 2 m and 4 m cells next to the camera in a block
        // world: the user's "ghost blocks"). Show LOD tints the coarse levels (green: 2x, red: 4x).
        void SetVoxelLodDistance(float voxels) { m_voxelLodDistanceVoxels = std::max(voxels, 0.0f); }
        float GetVoxelLodDistance() const { return m_voxelLodDistanceVoxels; }
        // The chunk meshes' own level of detail (VX6 part 4; Renderer Settings > Voxel World > Chunk Mesh LOD Distance): chunks farther than
        // this many voxels are one coarse mesh each. Its own setting since 2026-12-05 -- sharing LOD Distance, a value good for Chunk
        // Meshes (192 for 1 m blocks) brought the bricks' coarse cells near and showed their ghost blocks again.
        void SetVoxelMeshLodDistance(float voxels) { m_voxelMeshLodDistanceVoxels = std::max(voxels, 0.0f); }
        float GetVoxelMeshLodDistance() const { return m_voxelMeshLodDistanceVoxels; }
        void SetVoxelShowLod(bool show) { m_voxelShowLod = show; }
        bool GetVoxelShowLod() const { return m_voxelShowLod; }
        // Voxels in the ray tracing scene: while Brick Boxes or Compute Rays draw a voxel world and something ray traces the scene, its
        // bricks (with the level of detail) are in the TLAS as boxes whose voxels the shaders walk (VX11, VoxelRayScene.h) -- RT shadows,
        // reflections, AO, GI, DDGI, ReSTIR and the path tracer see the voxels. Off: the rays pass through them.
        void SetVoxelRayTracing(bool enabled) { m_voxelRayTracing = enabled; }
        bool GetVoxelRayTracing() const { return m_voxelRayTracing; }
        // Whether this frame builds the scene's TLAS: the path tracer, DDGI, ReSTIR GI, the screen probes, RT shadows / reflections / AO.
        bool IsSceneTlasUsed() const;
        // The voxel world is in the ray tracing scene this frame (Chunk Meshes, or the boxes above): the traced GI darkens
        // its caves itself, the sky visibility does not darken them again.
        bool GetVoxelsInRayTracing() const { return m_voxelsInRayTracing; }
        // For Nox Stats: the voxel boxes in the ray tracing scene (zero: none).
        VoxelRayScene::Stats GetVoxelRayStats() const { return m_voxelRayScene.GetStats(); }
        // For Nox Stats.
        struct VoxelStats
        {
            bool Active = false;
            uint32_t ResidentChunks = 0;
            uint32_t TotalChunks = 0;
            uint32_t SurfaceBricks = 0;  // brick boxes the culling tests (resident chunks)
            uint64_t GpuBytes = 0;
            uint32_t DrawnBricks = 0;    // last read back: early + late + near
            uint32_t NearBricks = 0;
            uint64_t UploadedBytes = 0;  // written to the GPU by the last frame's voxel upload (VX6: an endless world's changes)
            // An endless world (VX6): the columns loaded and being generated, the columns put in and taken out so far, the main thread's
            // time for those in total.
            bool Streaming = false;
            uint64_t Columns = 0, InFlight = 0, ColumnsLoaded = 0, ColumnsUnloaded = 0;
            double LoadMs = 0.0, UnloadMs = 0.0;
        };
        VoxelStats GetVoxelStats() const;
        // The voxel world's memory as text, for a recording (it walks every chunk: not for each frame); empty without one.
        std::string DescribeVoxelMemory() const;
        // One click measures the candidates (Renderer Settings > Voxel World > Measure All): each runs for a warm-up (the chunk meshes until
        // they are all drawn), then its GPU times are averaged over Profiler::WindowFrames frames; the report (the GPU frame of each -- what
        // compares all three -- their passes, resolution, API, camera) is written next to Nox.log as VoxelBenchmark_<date>.txt and copied to
        // the clipboard. The candidate set before comes back.
        void StartVoxelBenchmark();
        bool IsVoxelBenchmarkRunning() const { return m_voxelBenchmark.Step != 0; }
        const std::string& GetVoxelBenchmarkStatus() const { return m_voxelBenchmark.Status; }
        void SubmitLocalFogVolume(const shaderio::GpuLocalFogVolume& volume);
        void SubmitLight(const glm::dmat4& transform, const DirectionalLightComponent& light);
        void SubmitLight(const glm::dmat4& transform, const PointLightComponent& light);
        void SubmitLight(const glm::dmat4& transform, const SpotLightComponent& light);
        void SubmitLight(const glm::dmat4& transform, const RectLightComponent& light);
        // Reflection probes (RS4b; Passes/ReflectionPasses.cpp): `id` keeps its capture (the entity's ID) from frame to frame.
        void SubmitReflectionProbe(uint64_t id, const glm::dmat4& worldTransform, const ReflectionProbeComponent& probe);
        // The irradiance volume (RS5a; Passes/IrradianceVolumePasses.cpp) for Diffuse GI mode 4 (Raster Probe Volume): the first one
        // submitted in a frame is used.
        void SubmitIrradianceVolume(uint64_t id, const glm::dmat4& worldTransform, const IrradianceVolumeComponent& volume);
        void SubmitLight(const glm::dmat4& transform, const DiscLightComponent& light);

        Texture2D* GetSceneResource() const { return m_sceneResource.get(); }
        // The same image as a reference (ReadbackTexture keeps it alive while it is copied), and the order its texels are read back in.
        Ref<Texture2D> GetSceneResourceRef() const { return m_sceneResource; }
        bool IsSurfaceFormatBGRA() const { return m_device && m_device.isSurfaceFormatBGRA(); }

        // Extra editor views (docs/archive/Future.md item 5: the viewports besides the active one). Each draws another camera raster only --
        // forward-lit opaque, unlit, sky and transparent geometry, tonemapped, with the 2D overlay's world lines and its own grid -- into
        // a texture of its own. Submit it every frame it should draw, from OnUpdate (before ImGui shows the texture). GetExtraViewTexture is
        // the last image drawn completely (after a resize the old one, until the new size has been drawn once; null before the first).
        // grid: the view's world grid (Renderer2D::MakeGrid), or null.
        // Slots 0-3 are the editor's viewports; the asset previews use their own (preview: no shadow rays, no DDGI, fixed exposure).
        static constexpr uint32_t LivePreviewCount = 4;
        static constexpr uint32_t ThumbnailView = 4;
        static constexpr uint32_t LivePreviewView = 5;
        static constexpr uint32_t AnimationPreviewView = LivePreviewView + LivePreviewCount;
        static constexpr uint32_t CameraPreviewView = AnimationPreviewView + 1;
        static constexpr uint32_t MaxExtraViews = CameraPreviewView + 1;
        // Show flags of an editor viewport drawn as an extra view (its View menu): base colors without lighting, the triangles' edges
        // over the image, no sky, no particles, the selection's outline, or no 2D editor overlays (Camera PiP preview).
        enum ExtraViewFlags : uint32_t
        {
            ExtraViewUnlit = 1u << 0,
            ExtraViewWireframe = 1u << 1,
            ExtraViewNoSky = 1u << 2,
            ExtraViewNoParticles = 1u << 3,
            ExtraViewOutline = 1u << 4,
            ExtraViewNoOverlay = 1u << 5,
            // Drawn at twice the width and height, each 2 x 2 block averaged into a pixel (4 samples a pixel, in linear light:
            // the image is sRGB): smooth edges and highlights for the asset previews, which have no TAA (no history).
            ExtraViewSupersample = 1u << 6,
            // Each cluster in the colour of its LOD level over its base colour's brightness, unlit (Renderer Settings' debug view
            // "Cluster LOD Level" for this view alone): original geometry green, then yellow, orange, red, magenta, blue.
            ExtraViewClusterLod = 1u << 7,
        };
        void SubmitExtraView(uint32_t index, const EditorCamera& camera, nri::Extent2D size, const shaderio::PushConstantGrid* grid, bool preview = false,
                             uint32_t flags = 0);
        void SubmitExtraView(uint32_t index, const Camera& camera, const glm::dmat4& cameraWorldMatrix, nri::Extent2D size,
                             float nearClip, bool orthographic, uint32_t flags = ExtraViewNoOverlay);
        // An asset preview's own lights (UE's Material Editor preview, Unity's PreviewRenderUtility, Godot's material preview all
        // light the preview themselves): directional lights replacing the scene's for that view -- the scene's lights then neither
        // reach the preview nor its sun's cloud shadow or sky disc; the environment (its ambient and reflections) stays the scene's.
        // Kept until set again; none: the scene's lights. Direction: towards the light, world space. Main thread.
        struct ExtraViewLight
        {
            glm::vec3 Direction{ 0.0f, 1.0f, 0.0f };
            glm::vec3 Color{ 1.0f };
            float Intensity = 1.0f;
        };
        static constexpr uint32_t MaxExtraViewLights = 4;
        void SetExtraViewLights(uint32_t index, std::span<const ExtraViewLight> lights);
        // A view's own cluster LOD settings (an asset preview's, so they do not change the scene's viewports): the screen-space error
        // a cluster may have, in pixels of the view's height (the renderer's LOD Error (px), 1 by default), and Full Detail (only the
        // original clusters). Kept until set again; Own false: the renderer's settings (the Render Graph window's). Main thread.
        struct ExtraViewLod
        {
            bool Own = false;
            float ErrorPixels = 1.0f;
            bool FullDetail = false;
        };
        void SetExtraViewLod(uint32_t index, const ExtraViewLod& lod);
        // The asset previews' own environment, their ambient light and reflections while they have their own lights (Unity's
        // PreviewRenderUtility and Godot's material preview do not use the open scene's either): a procedural sky (without clouds)
        // rendered once into textures of its own, again only when the settings change. Main thread.
        void SetPreviewEnvironment(const SkyAtmosphereSettings& settings);
        // The asset windows' preview scene environment (UE's Preview Scene Settings: Environment Cube Map, Lighting Rig Rotation): an
        // HDR panorama (.hdr) or a DDS cubemap, turned by `rotation` (radians, round world +Y), or -- an empty path -- the
        // procedural sky `sky` (without clouds). A second set of textures beside SetPreviewEnvironment's: the thumbnails keep theirs,
        // so they look the same whatever the windows show. Converted and filtered inside a frame (no wait) when anything changed; a
        // file is read again only when the path changes. False when the file cannot be read (the previous environment stays).
        // Main thread.
        bool SetPreviewSceneEnvironment(const std::filesystem::path& map, float rotation, const SkyAtmosphereSettings& sky);
        // An asset preview's scene (the Material, Mesh and animation windows: UE's Preview Scene Settings), kept until set again.
        // Main thread.
        struct ExtraViewScene
        {
            bool SceneEnvironment = false;  // lit by SetPreviewSceneEnvironment's environment (else SetPreviewEnvironment's)
            bool ShowEnvironment = false;   // that environment drawn behind the asset (UE's Show Environment); else the dark backdrop
            bool SkyLighting = true;        // ambient light and reflections from the environment (UE's Use Sky Lighting)
            float SkyLightIntensity = 1.0f; // scales the environment's light and its picture behind (UE's Sky Light Intensity)
            // The view's first own light (SetExtraViewLights) casts shadows: a shadow map of the view's own, square to the light,
            // covering the sphere ShadowCenter / ShadowRadius (world) -- the asset and the floor under it.
            bool Shadows = false;
            glm::dvec3 ShadowCenter{ 0.0 };
            float ShadowRadius = 0.0f;
        };
        void SetExtraViewScene(uint32_t index, const ExtraViewScene& scene);
        // A ray against the scene's geometry (ray query on the TLAS: the real surface, not bounding boxes), answered a frame or two
        // later on the main thread: the distance to the first opaque surface, or a miss (also without ray tracing / a TLAS).
        // Up to shaderio::EDITOR_RAYCAST_MAX a frame; more wait for the next one.
        using RaycastCallback = std::function<void(bool hit, float distance)>;
        void RequestRaycast(const glm::dvec3& origin, const glm::vec3& direction, float maxDistance, RaycastCallback callback);
        Texture2D* GetExtraViewTexture(uint32_t index) const { return index < MaxExtraViews ? m_extraViews[index].Shown.get() : nullptr; }
        // Drops a view's texture (its viewport closed).
        void ReleaseExtraView(uint32_t index);
        // Hands the view's last drawn image over for good (an asset thumbnail): the view starts a new texture at its next submit.
        Ref<Texture2D> TakeExtraViewTexture(uint32_t index);
        // Copies a texture's first mip to the CPU (4 bytes a texel: RGBA8 / BGRA8, the surface format of the extra views' images):
        // copied in the next recorded frame, `done` runs on the main thread once that frame has finished on the GPU, with tightly
        // packed rows (empty when the copy could not be mapped). A few per frame; the rest wait. Main thread.
        using TextureReadbackCallback = std::function<void(std::vector<uint8_t> pixels, uint32_t width, uint32_t height)>;
        void ReadbackTexture(Ref<Texture2D> texture, TextureReadbackCallback done);
        // The camera jumped (the editor's active viewport changed): the temporal histories start over from the next frame (DLSS,
        // the denoisers, path tracer accumulation, the occlusion test's depth pyramid of the old view).
        void ResetCameraHistory()
        {
            m_renderGraph.ResetHistory(DLSSHistoryKey);
            m_renderGraph.ResetHistory(NRDHistoryKey);
            m_renderGraph.ResetHistory("Path Tracer Accumulation");
            m_renderGraph.ResetHistory("Camera Hi-Z");
        }

        void setVSync(bool enabled);
        void onViewportSizeChange(nri::Extent2D size);
        bool getVSync() const { return m_vSync; }
        // How long the last frame waited for its frame slot and a swapchain image, in seconds.
        double getAcquireWait() const { return m_acquireWait; }
        // Frame command buffers recorded on the JobSystem workers when there is enough work (off: one command buffer).
        void setParallelCommandRecording(bool enabled) { m_renderGraph.SetParallelRecording(enabled); }
        bool isParallelCommandRecording() const { return m_renderGraph.IsParallelRecording(); }
        nri::Extent2D getViewPortSize() const { return m_viewportSize; }
        // Final output image size (editor viewport or swapchain), i.e. the 2D overlay pass render area.
        nri::Extent2D getOutputSize() const { return m_isEditor ? m_viewportSize : m_swapChainExtent; }
        // Non-jittered view-projection submitted by this frame's BeginScene (editor or runtime camera).
        glm::mat4 getViewProjection() const { return m_currentNonJitteredProj * m_currentView; }
        nri::Extent2D getRenderSize() const { return m_renderSize; }
        Renderer2D* getRenderer2D() const { return m_renderer2D.get(); }
        // Freezes the culling view (frustum and camera position of the moment it is frozen).
        void setFrozen(bool frozen)
        {
            m_frozen = frozen;
            m_frozenDone = false;
        }
        bool getFrozen() const { return m_frozen; }

        // GPU culling (§5.6). Meshlet culling: shaderio::MESHLET_CULL_* flags (0: lean task shader).
        void setInstanceCullingEnabled(bool enabled) { m_instanceCullingEnabled = enabled; }
        bool isInstanceCullingEnabled() const { return m_instanceCullingEnabled; }
        // Hi-Z occlusion culling (§5.6.4): instances hidden behind closer geometry, re-tested in phase 2 so nothing pops.
        void setOcclusionCullingEnabled(bool enabled) { m_occlusionCullingEnabled = enabled; }
        bool isOcclusionCullingEnabled() const { return m_occlusionCullingEnabled; }
        void setMeshletCulling(uint32_t flags) { m_meshletCulling = flags; }
        uint32_t getMeshletCulling() const { return m_meshletCulling; }
        // Cluster LOD (§5.7): the screen-space error in pixels a drawn cluster may have, or the original clusters only.
        void setLodErrorPixels(float pixels) { m_lodErrorPixels = pixels; }
        float getLodErrorPixels() const { return m_lodErrorPixels; }

        // SSAO / RTAO (mutually exclusive occlusion producers, one shared set of radius/power settings -- see the
        // comment on m_ssaoEnabled in the private section below)
        void setSSAOEnabled(bool enabled) { m_ssaoEnabled = enabled; if (enabled) m_rtaoEnabled = false; }
        bool getSSAOEnabled() const { return m_ssaoEnabled; }
        void setRTAOEnabled(bool enabled) { m_rtaoEnabled = enabled; if (enabled) m_ssaoEnabled = false; }
        bool getRTAOEnabled() const { return m_rtaoEnabled; }
        void setSSAORadius(float radius) { m_ssaoRadiusMeters = std::max(WorldUnits::ToMeters(radius), 0.0001f); }
        float getSSAORadius() const { return WorldUnits::FromMeters(m_ssaoRadiusMeters); }
        void setSSAOPower(float power) { m_ssaoPower = power; }
        float getSSAOPower() const { return m_ssaoPower; }
        // The screen-space AO's technique (RS3): the classic hemisphere-kernel SSAO, or GTAO (Jimenez 2016 / XeGTAO, UE5's and Godot's)
        // -- measured against RTAO. Same radius / power; GTAO's slices per pixel and depth samples per side.
        enum class SSAOMethod : uint32_t { Classic = 0, GTAO = 1 };
        void setSSAOMethod(SSAOMethod method) { m_ssaoMethod = method; }
        SSAOMethod getSSAOMethod() const { return m_ssaoMethod; }
        void setGTAOSlices(uint32_t slices) { m_gtaoSlices = std::clamp(slices, 1u, 8u); }
        uint32_t getGTAOSlices() const { return m_gtaoSlices; }
        void setGTAOSteps(uint32_t steps) { m_gtaoSteps = std::clamp(steps, 1u, 16u); }
        uint32_t getGTAOSteps() const { return m_gtaoSteps; }
        void setLodFullDetail(bool fullDetail) { m_lodFullDetail = fullDetail; }
        bool getLodFullDetail() const { return m_lodFullDetail; }
        // Draw list entries, and of the newest finished frame: the instances drawn in phase 1 and the candidates phase 2
        // re-tested (some of those draw too, which only the GPU knows).
        uint32_t getDrawListSize() const { return static_cast<uint32_t>(m_drawList.size()); }
        uint32_t getVisibleInstanceCount() const { return m_visibleInstanceCount; }
        uint32_t getLateCandidateCount() const { return m_lateCandidateCount; }
        uint32_t getLateDrawnCount() const { return m_lateDrawnCount; }
        uint32_t getVisibleTriangleCount() const { return m_visibleTriangleCount; }
        // What the visibility passes of the newest finished frame drew after the LOD cut (opaque and masked geometry).
        uint32_t getDrawnClusterCount() const { return m_clusterStats.drawnClusters; }
        uint32_t getDrawnTriangleCount() const { return m_clusterStats.drawnTriangles; }
        // EditorLayer Settings
        void setDebugMode(uint32_t mode); // (16-19 show ray tracing: none where it is not available)
        uint32_t getDebugMode() const { return m_debugModeWanted; }
        void setTonemapMode(uint32_t mode) { m_tonemapMode = mode; }
        uint32_t getTonemapMode() const { return m_tonemapMode; }
        // The editor viewport's exposure compensation (stops), on top of the scene camera's.
        float getViewportExposureCompensation() const { return m_viewportExposureCompensation; }
        void setViewportExposureCompensation(float stops) { m_viewportExposureCompensation = stops; }
        // The scene camera's exposure (Unreal's model): auto exposure meters the image (EV100, AutoExposureKey); without it the
        // manual EV100. The compensation (stops) applies to both.
        void setAutoExposure(bool enabled, float compensation, float minEV, float maxEV, float manualEV100)
        {
            m_autoExposure = enabled || m_viewportAutoExposure;
            m_exposureCompensation = compensation;
            m_autoExposureMinEV = minEV;
            m_autoExposureMaxEV = maxEV;
            m_manualEV100 = manualEV100;
        }
        float getManualEV100() const { return m_manualEV100; }
        // A camera's exposure at an EV100 (Unreal's saturation-based convention, ISO 100: 1 / (1.2 x 2^EV100)).
        static float ExposureFromEV100(float ev100) { return 1.0f / (1.2f * std::exp2(ev100)); }
        // The editor's Auto Exposure: on whatever the scene's camera says (a night scene is ~10 stops under daylight; without a primary
        // camera there is no camera setting at all). The camera's compensation and EV range still apply when it has them.
        void setViewportAutoExposure(bool enabled) { m_viewportAutoExposure = enabled; m_autoExposure = m_autoExposure || enabled; }
        bool getViewportAutoExposure() const { return m_viewportAutoExposure; }
        float getGamma() const { return m_gamma; }
        void setGamma(float gamma) { m_gamma = gamma; }
        float getScaleIBLAmbient() const { return m_scaleIBLAmbient; }
        // Logs what decides the image's brightness and look (quality, GI, exposure, tonemapping, gamma, IBL scale, post effects,
        // resolutions) once, at the end of the next scene that has run its camera's exposure: Play in the editor and NoxRuntime's
        // start ask for it, so the two lines can be compared (`who` names the program).
        void RequestSettingsLog(std::string who) { m_settingsLogFor = std::move(who); }
        void setScaleIBLAmbient(float scale) { m_scaleIBLAmbient = scale; }
        // RayTracing
        // This master toggle changes the EFFECTIVE state of shadows/reflections too (both are
        // m_rayTracingEnabled && their own flag), even though it doesn't touch m_rayTracingShadows/
        // m_rayTracingReflections themselves -- so it needs the same history reset those do.
        // Asked for: it runs from the next frame when it is prepared, else once it is (prepareRayTracing). Never where it is not
        // available.
        void setRayTracingEnabled(bool enabled);
        bool getRayTracingEnabled() const { return m_rayTracingWanted; }
        bool isRayTracingActive() const { return m_rayTracingEnabled; } // this frame is ray traced
        // Ray tracing in three steps, as in Unreal (RenderUtils.cpp, RenderUtilsInit): the project has it (Project Settings > Ray Tracing;
        // off: its shaders are not even in the game), the graphics card can do it, and the player switches it on or off.
        bool isRayTracingAvailable() const { return m_rayTracingSupported && m_rayTracingAllowed && !m_rayTracingFailed; }
        bool isRayTracingSupported() const { return m_rayTracingSupported; } // by the graphics card
        const char* getRayTracingUnavailableReason() const; // for the player and the maker; empty when it is available
        void setRayTracingAllowed(bool allowed);            // the project's (ProjectConfig::RayTracing)
        bool isRayTracingPreparing() const { return m_rayTracingPreparation != nullptr; }
        // Toggling this changes what the NRD shadow denoiser pass sees frame-to-frame (it's gated on
        // this flag -- see its call site in Renderer.cpp), so its temporal history needs a clean reset
        // on every transition, the same way every other denoiser-affecting setter in this file already
        // does (setNRDGIDenoiser/setNRDDIDenoiser/setNRDPTDenoiser/setDLSSRayReconstructionEnabled).
        // Without this, re-enabling shadows blended fresh 1-SPP shadow data into old, stale history,
        // producing visible leaking/ghosting for several frames until the denoiser caught up.
        void setRayTracingShadows(bool enabled)
        {
            if (m_rayTracingShadows != enabled)
            {
                m_rayTracingShadows = enabled;
                m_renderGraph.ResetHistory(NRDHistoryKey);
            }
        }
        bool getRayTracingShadows() const { return m_rayTracingShadows; }
        // Every shadow on or off, whatever the method (UE's Show > Shadows / r.ShadowQuality 0): sun and local light shadow maps, RT
        // shadow rays, contact shadows.
        void setShadowsEnabled(bool enabled)
        {
            if (m_shadowsEnabled != enabled)
            {
                m_shadowsEnabled = enabled;
                m_renderGraph.ResetHistory(NRDHistoryKey);
            }
        }
        bool getShadowsEnabled() const { return m_shadowsEnabled; }
        // What shadows the lights get this frame. Ray traced only while Ray Tracing Shadows run (ray tracing on, its shadows on); a
        // light set to Ray Traced otherwise falls back to shadow maps, as Unreal's ray traced shadows do without ray tracing.
        bool getRayTracedShadowsActive() const { return m_shadowsEnabled && m_rayTracingEnabled && m_rayTracingShadows; }
        bool getSunShadowMapsActive() const { return m_shadowsEnabled && (m_sunShadowMode == SunShadowMode::ShadowMaps || !getRayTracedShadowsActive()); }
        bool getLocalShadowMapsActive() const { return m_shadowsEnabled && (m_localShadowMode == LocalShadowMode::ShadowMaps || !getRayTracedShadowsActive()); }
        // The sun's shadows (RS1; Passes/ShadowMapPasses.cpp): ray traced (the RT shadow mask, with Ray Traced Shadows on) or cascaded
        // shadow maps resolved into the same mask -- raster, with or without ray tracing, measured against the RT version. Other lights
        // keep their RT shadow rays.
        enum class SunShadowMode : uint32_t { RayTraced = 0, ShadowMaps = 1 };
        void setSunShadowMode(SunShadowMode mode) { m_sunShadowMode = mode; }
        SunShadowMode getSunShadowMode() const { return m_sunShadowMode; }
        // UE5 CSM's settings: texels per cascade side, cascade count, how far they reach (world units), how the cascades split that
        // distance (UE's Cascade Distribution Exponent: each cascade this many times longer than the one before), the part of each that
        // blends into the next.
        void setShadowMapResolution(uint32_t texels) { m_shadowMapResolution = std::clamp(texels, 512u, 8192u); }
        uint32_t getShadowMapResolution() const { return m_shadowMapResolution; }
        void setShadowCascadeCount(uint32_t count) { m_shadowCascadeCount = std::clamp(count, 1u, shaderio::MaxShadowCascades); }
        uint32_t getShadowCascadeCount() const { return m_shadowCascadeCount; }
        void setShadowDistance(float distance) { m_shadowDistanceMeters = std::max(WorldUnits::ToMeters(distance), 1.0f); }
        float getShadowDistance() const { return WorldUnits::FromMeters(m_shadowDistanceMeters); }
        void setShadowCascadeExponent(float exponent) { m_shadowCascadeExponent = std::clamp(exponent, 1.0f, 6.0f); }
        float getShadowCascadeExponent() const { return m_shadowCascadeExponent; }
        void setShadowCascadeBlend(float fraction) { m_shadowCascadeBlend = std::clamp(fraction, 0.0f, 0.5f); }
        float getShadowCascadeBlend() const { return m_shadowCascadeBlend; }
        // Filtering: PCSS (the penumbra grows with the distance to the caster by the sun's angular radius, as the RT shadows' cone of
        // rays) or a fixed PCF kernel; its radius in texels (PCSS: the smallest), PCSS's largest.
        void setShadowFilter(uint32_t filter) { m_shadowFilter = std::min(filter, shaderio::SHADOW_FILTER_PCSS); }
        uint32_t getShadowFilter() const { return m_shadowFilter; }
        void setShadowFilterTexels(float texels) { m_shadowFilterTexels = std::clamp(texels, 0.0f, 8.0f); }
        float getShadowFilterTexels() const { return m_shadowFilterTexels; }
        void setShadowMaxFilterTexels(float texels) { m_shadowMaxFilterTexels = std::clamp(texels, 1.0f, 64.0f); }
        float getShadowMaxFilterTexels() const { return m_shadowMaxFilterTexels; }
        // Bias against self shadowing, in texels of each cascade (UE's Shadow Bias / Shadow Slope Bias / normal offset): the receiver
        // moves towards the sun and along its normal; the casters' depth moves away from the sun by their slope.
        void setShadowDepthBias(float texels) { m_shadowDepthBias = std::clamp(texels, 0.0f, 16.0f); }
        float getShadowDepthBias() const { return m_shadowDepthBias; }
        void setShadowNormalBias(float texels) { m_shadowNormalBias = std::clamp(texels, 0.0f, 16.0f); }
        float getShadowNormalBias() const { return m_shadowNormalBias; }
        void setShadowSlopeBias(float slope) { m_shadowSlopeBias = std::clamp(slope, 0.0f, 16.0f); }
        float getShadowSlopeBias() const { return m_shadowSlopeBias; }
        // Cached cascades (UE's cached shadow maps: what did not change is not drawn again): a cascade keeps its map and view and is
        // drawn again only when its snapped view or the sun moved, or something drawn inside it changed (GpuScene::TakeChangedBounds,
        // streamed geometry); the nearest every such frame, the farther ones in turn (at most one of them a frame). Off: all every frame.
        void setShadowCascadeCaching(bool enabled) { m_shadowCascadeCaching = enabled; }
        bool getShadowCascadeCaching() const { return m_shadowCascadeCaching; }
        // Cascades drawn this frame (stats).
        uint32_t getShadowCascadesDrawn() const { return m_shadowCascadesDrawn; }
        // Local lights' shadows (RS1b; Passes/ShadowMapPasses.cpp): their RT shadow rays, or shadow maps in one atlas for the most
        // important ones (a spot light one view, point / rect / disc lights a cube) -- the rest keep their rays. The filter and bias
        // settings are the sun's. How many lights get a map, the atlas's size, the largest tile (texels per face side; each light's
        // follows its size on screen, at least 128).
        enum class LocalShadowMode : uint32_t { RayTraced = 0, ShadowMaps = 1 };
        void setLocalShadowMode(LocalShadowMode mode) { m_localShadowMode = mode; }
        LocalShadowMode getLocalShadowMode() const { return m_localShadowMode; }
        static constexpr uint32_t MaxLocalShadowLights = 16;
        void setLocalShadowMaxLights(uint32_t count) { m_localShadowMaxLights = std::clamp(count, 1u, MaxLocalShadowLights); }
        uint32_t getLocalShadowMaxLights() const { return m_localShadowMaxLights; }
        void setLocalShadowAtlasSize(uint32_t texels) { m_localShadowAtlasSize = std::clamp(texels, 1024u, 8192u); }
        uint32_t getLocalShadowAtlasSize() const { return m_localShadowAtlasSize; }
        void setLocalShadowMaxResolution(uint32_t texels) { m_localShadowMaxResolution = std::clamp(texels, 128u, 2048u); }
        uint32_t getLocalShadowMaxResolution() const { return m_localShadowMaxResolution; }
        // Contact shadows (RS2): a short screen-space ray towards the light for the lights shadowed by shadow maps (the sun's cascades,
        // the local lights' atlas) -- the detail their texels miss. Off by default; its length (world units) and steps.
        void setContactShadowsEnabled(bool enabled) { m_contactShadows = enabled; }
        bool getContactShadowsEnabled() const { return m_contactShadows; }
        void setContactShadowLength(float length) { m_contactShadowLengthMeters = std::clamp(WorldUnits::ToMeters(length), 0.01f, 5.0f); }
        float getContactShadowLength() const { return WorldUnits::FromMeters(m_contactShadowLengthMeters); }
        void setContactShadowSamples(uint32_t samples) { m_contactShadowSamples = std::clamp(samples, 4u, 64u); }
        uint32_t getContactShadowSamples() const { return m_contactShadowSamples; }
        // Screen-space reflections (RS4; Passes/ReflectionPasses.cpp): where the RT reflections do not run, the mirror ray marched
        // through the depth buffer, last frame's lit scene at the hit; the environment where it finds nothing. Off by default; how
        // far rays go, how thick surfaces count, steps at most, the roughness up to which they run.
        void setSSREnabled(bool enabled) { m_ssrEnabled = enabled; }
        bool getSSREnabled() const { return m_ssrEnabled; }
        void setSSRMaxDistance(float distance) { m_ssrMaxDistanceMeters = std::clamp(WorldUnits::ToMeters(distance), 0.5f, 1000.0f); }
        float getSSRMaxDistance() const { return WorldUnits::FromMeters(m_ssrMaxDistanceMeters); }
        void setSSRThickness(float thickness) { m_ssrThicknessMeters = std::clamp(WorldUnits::ToMeters(thickness), 0.01f, 10.0f); }
        float getSSRThickness() const { return WorldUnits::FromMeters(m_ssrThicknessMeters); }
        void setSSRMaxSteps(uint32_t steps) { m_ssrMaxSteps = std::clamp(steps, 8u, 256u); }
        uint32_t getSSRMaxSteps() const { return m_ssrMaxSteps; }
        void setSSRMaxRoughness(float roughness) { m_ssrMaxRoughness = std::clamp(roughness, 0.05f, 1.0f); }
        float getSSRMaxRoughness() const { return m_ssrMaxRoughness; }
        // Screen-space GI (RS5b; Passes/ReflectionPasses.cpp): a few rays per pixel through the depth buffer, last frame's lit scene at
        // their hits, denoised; over the environment / the raster probe volume (Diffuse GI modes 0 and 4 -- the RT GI modes have their
        // own). Off by default; rays per pixel, steps per ray, how far they go.
        void setSSGIEnabled(bool enabled) { m_ssgiEnabled = enabled; }
        bool getSSGIEnabled() const { return m_ssgiEnabled; }
        void setSSGIRays(uint32_t rays) { m_ssgiRays = std::clamp(rays, 1u, 8u); }
        uint32_t getSSGIRays() const { return m_ssgiRays; }
        void setSSGISteps(uint32_t steps) { m_ssgiSteps = std::clamp(steps, 4u, 64u); }
        uint32_t getSSGISteps() const { return m_ssgiSteps; }
        // One ray pixel of each 2 x 2 block (another every frame) instead of every pixel: a quarter of the cost, filtered back.
        // Ambient occlusion (GTAO), reflections (SSR) and the screen-space GI's denoiser at a quarter of the pixels, brought back to all of them
        // along depth and normals. Every raster quality preset; off: every pixel, about 1.2 ms more on an RTX 3070 at 1440p (DLSS Quality).
        void setHalfResolutionEffects(bool half) { m_halfResolutionEffects = half; }
        bool getHalfResolutionEffects() const { return m_halfResolutionEffects; }
        // The deferred lighting works out one of two or four neighbouring pixels where they show the same smooth surface with the same
        // shadows (LightingRate.slang); the others take its light with their own colour. Without ray traced shadows and DDGI.
        void setVariableRateLighting(bool enabled);
        bool getVariableRateLighting() const { return m_variableRateLighting; }
        void setSSGIHalfResolution(bool half) { m_ssgiHalfResolution = half; }
        bool getSSGIHalfResolution() const { return m_ssgiHalfResolution; }
        void setSSGIDistance(float distance) { m_ssgiDistanceMeters = std::clamp(WorldUnits::ToMeters(distance), 0.1f, 100.0f); }
        float getSSGIDistance() const { return WorldUnits::FromMeters(m_ssgiDistanceMeters); }
        // Reflection probes (RS4b): placed probes' captures used for the specular environment inside their boxes (on by default: there
        // are none until probes are placed); captured probes this frame (stats).
        void setReflectionProbesEnabled(bool enabled) { m_reflectionProbesEnabled = enabled; }
        bool getReflectionProbesEnabled() const { return m_reflectionProbesEnabled; }
        uint32_t getReflectionProbeCount() const { return uniformData.reflectionProbeCount; }
        // Diffuse GI mode 4 (Raster Probe Volume, RS5a): each probe's surroundings are captured once (a small G-buffer: its surface
        // cache) and again only where the scene near it changed (GpuScene::TakeChangedBounds), at most this many a frame; every frame
        // this many probes are lit again from their caches (the light may change freely: time of day, moving lights, at no capture
        // cost). Without an Irradiance Volume entity an automatic one covers the whole scene (its bounds; probes as close as 32 per
        // axis allow, at least 2 m apart). Stats: probes, captured, waiting for a capture.
        void setIrradianceProbesPerFrame(uint32_t count) { m_irradianceProbesPerFrame = std::clamp(count, 1u, shaderio::MaxIrradianceProbesPerFrame); }
        uint32_t getIrradianceProbesPerFrame() const { return m_irradianceProbesPerFrame; }
        void setIrradianceRelightsPerFrame(uint32_t count) { m_irradianceRelightsPerFrame = std::clamp(count, 16u, shaderio::MaxIrradianceRelightsPerFrame); }
        uint32_t getIrradianceRelightsPerFrame() const { return m_irradianceRelightsPerFrame; }
        static glm::uvec3 IrradianceGridCounts(glm::vec3 extents, glm::vec3 scale, float spacing);
        uint64_t activeIrradianceVolumeId() const { return m_irradianceVolume.Active ? m_irradianceVolume.Id : 0; }
        bool irradianceProbeReady(uint32_t index) const {
            const auto& v = m_irradianceVolume;
            return index < v.Cached.size() && v.Cached[index] && !v.Queued[index];
        }
        uint32_t getIrradianceProbeCount() const { return m_irradianceVolume.ProbeCount; }
        uint32_t getIrradianceProbesCaptured() const { return m_irradianceVolume.CachedCount; }
        // The last frame in which something a light probe captures changed (moved, shown, hidden, another material): what, and how long ago.
        // One that is always 0 frames old keeps the probes around it captured again for good.
        struct SceneChange
        {
            uint32_t Count = 0;      // regions that frame
            glm::dvec3 Position{ 0.0 };
            float Radius = 0.0f;     // the first one's
            uint32_t FramesAgo = 0;
        };
        const SceneChange& getLastSceneChange() const { return m_lastSceneChange; }
        uint32_t getIrradianceProbesQueued() const
        {
            const IrradianceVolumeState& v = m_irradianceVolume;
            return static_cast<uint32_t>((v.CaptureQueue.size() - v.QueueHead) + (v.RecaptureQueue.size() - v.RecaptureHead));
        }
        bool isIrradianceVolumeAutomatic() const { return m_irradianceVolume.Automatic; }
        // Captures every probe again, in turn (each keeps its light until its turn: no black frames).
        void recaptureIrradianceVolume() { m_irradianceVolume.RequeueAll = true; }
        // Volumetric fog (RS6; Passes/VolumetricFogPasses.cpp): the Environment Light's Height Fog in froxels, lit by the sun and the
        // point / spot lights with their shadows, accumulated over frames (light shafts); the height fog continues beyond its range.
        // Off by default; how far it reaches, its slices, Henyey-Greenstein anisotropy, extinction scale, albedo, local lights.
        void setVolumetricFogEnabled(bool enabled) { m_volumetricFog = enabled; }
        bool getVolumetricFogEnabled() const { return m_volumetricFog; }
        void setVolumetricFogDistance(float distance) { m_volumetricFogDistanceMeters = std::clamp(WorldUnits::ToMeters(distance), 1.0f, 1000.0f); }
        float getVolumetricFogDistance() const { return WorldUnits::FromMeters(m_volumetricFogDistanceMeters); }
        void setVolumetricFogSlices(uint32_t slices) { m_volumetricFogSlices = std::clamp(slices, 16u, 128u); }
        uint32_t getVolumetricFogSlices() const { return m_volumetricFogSlices; }
        // Pixels a froxel is wide and high (as UE's r.VolumetricFog.GridPixelSize: 16, Epic 8): half as wide costs four times as much.
        void setVolumetricFogCellPixels(uint32_t pixels) { m_volumetricFogCellPixels = std::clamp(pixels, 4u, 32u); }
        uint32_t getVolumetricFogCellPixels() const { return m_volumetricFogCellPixels; }
        void setVolumetricFogAnisotropy(float g) { m_volumetricFogAnisotropy = std::clamp(g, -0.9f, 0.9f); }
        float getVolumetricFogAnisotropy() const { return m_volumetricFogAnisotropy; }
        void setVolumetricFogExtinctionScale(float scale) { m_volumetricFogExtinctionScale = std::clamp(scale, 0.0f, 100.0f); }
        float getVolumetricFogExtinctionScale() const { return m_volumetricFogExtinctionScale; }
        void setVolumetricFogAlbedo(const glm::vec3& albedo) { m_volumetricFogAlbedo = glm::clamp(albedo, glm::vec3(0.0f), glm::vec3(1.0f)); }
        glm::vec3 getVolumetricFogAlbedo() const { return m_volumetricFogAlbedo; }
        void setVolumetricFogLocalLights(bool enabled) { m_volumetricFogLocalLights = enabled; }
        bool getVolumetricFogLocalLights() const { return m_volumetricFogLocalLights; }
        // Post effects (PostProcessSettings.h): the editor's Renderer Settings (getPostEffects), replaced while a scene's Post Process
        // Volume applies (SetScenePostProcess, every frame by Scene; null: none).
        using PostEffectSettings = PostProcessSettings;
        PostEffectSettings& getPostEffects() { return m_postEffects; }
        const PostEffectSettings& getPostEffects() const { return m_postEffects; }
        void SetScenePostProcess(const PostProcessSettings* settings)
        {
            m_hasScenePostProcess = settings != nullptr;
            if (settings)
                m_scenePostProcess = *settings;
        }
        bool HasScenePostProcess() const { return m_hasScenePostProcess; }

        // Custom Lit (CustomLitShaders.h): the project's Material Shaders. SetCustomLitShaders writes the generated files for them and builds
        // the Custom Lit pass and the forward variant (the editor, a development run with the project's files; on project load and when a
        // Material Shader changes); LoadPackagedCustomLitShaders builds them from what a packaged game ships (the manifest and the binaries).
        // A material whose Material Shader has no slot, or while the pipelines failed, is packed as Default Lit.
        // The project's material graphs (MaterialGraph.h) come with them: the same generated file, the G-buffer resolve's variant and the
        // forward variant (a material whose graph has no slot yet keeps its own values).
        void SetCustomLitShaders(const std::vector<CustomLitSource>& sources, const std::vector<ProjectMaterialGraph>& graphs = {});
        void LoadPackagedCustomLitShaders();
        // Gathers the active project's Material Shaders and calls the one of the two above that applies (project load). The build runs on
        // a worker thread (the editor keeps drawing; pollCustomLitBuild swaps the pipelines in); `wait`: until it is done (a game's start).
        void InitializeCustomLitShaders(bool wait = false);
        uint32_t GetCustomLitSlot(const std::string& path) const;
        // The running renderer's slot for a Material Shader (material packing); 0xFFFFFFFF without a renderer or that shader.
        static uint32_t FindCustomLitSlot(const std::string& path) { return s_Instance ? s_Instance->GetCustomLitSlot(path) : 0xFFFFFFFFu; }
        // A material graph's slot in the G-buffer resolve's variant in use and its program (parameter layout, outputs); 0xFFFFFFFF while
        // it has none (not built yet, or it does not compile).
        uint32_t GetMaterialGraphSlot(const std::string& path, const MaterialGraphProgram** program = nullptr) const;
        static uint32_t FindMaterialGraph(const std::string& path, const MaterialGraphProgram** program = nullptr)
        {
            return s_Instance ? s_Instance->GetMaterialGraphSlot(path, program) : 0xFFFFFFFFu;
        }
        struct CustomLitStatus
        {
            size_t ShaderCount = 0;   // Material Shaders with a slot
            bool Ready = false;       // the Custom Lit pipelines are built
            bool Building = false;    // a build runs on a worker thread (the last working one draws meanwhile)
            std::string Message;      // what went wrong (a compile error: the log has Slang's message with the file and line)
            uint64_t Version = 0;     // counts rebuilds (the Material Editor shows the latest)
            size_t GraphCount = 0;    // material graphs that compile (to Slang: CompileMaterialGraph)
            bool GraphsReady = false; // the G-buffer resolve's material graph variant is built
            // The running build's graphs already draw on opaque and Masked surfaces (its G-buffer resolve and visibility variants are
            // swapped in) while the translucent / preview shader and the ray tracing variants finish (the editor's status lines).
            bool GraphsLive = false;
            std::map<std::string, std::string> GraphErrors; // a graph that does not compile: its path -> why (which node)
        };
        const CustomLitStatus& GetCustomLitStatus() const { return m_customLitStatus; }
        // File > Package Game on Metal, whose shader files only the device makes (elsewhere: ShaderCook.h, without a renderer): a game without the
        // shader compiler can only path trace with these shaders' portable binaries, and the editor
        // makes them when path tracing is first used. What compiles those missing from the shader cache, to run on any thread while the
        // renderer lives (throws when one does not compile); empty: all are there. `voxelWorlds`: a packaged scene has a voxel world -- the
        // ray tracing passes' voxel versions too (they are made when one is first ray traced).
        std::function<void()> GetPathTracerPackagingBuild(bool voxelWorlds);
        // What this frame's passes use: the scene's volume, else the Renderer Settings.
        const PostProcessSettings& activePostEffects() const { return m_hasScenePostProcess ? m_scenePostProcess : m_postEffects; }
        // The camera of this frame's BeginScene in world space (double precision: GetRenderOrigin plus its render-space place).
        glm::dvec3 GetCameraWorldPosition() const { return m_renderOrigin + glm::dvec3(m_currentCameraWorldPos); }
        // This frame's local lights with a shadow map and their views (stats).
        uint32_t getLocalShadowLightCount() const { return m_localShadowLightCount; }
        uint32_t getLocalShadowViewsDrawn() const { return m_localShadowViewsDrawn; }
        uint32_t getLocalShadowViewsMoving() const { return m_localShadowViewsMoving; } // of them, drawn over their still layer
        uint32_t getLocalShadowViewCount() const { return m_localShadows.viewCount; }
        // Same reasoning as setRayTracingShadows above -- the NRD reflection denoiser pass is gated on
        // this flag, so toggling it needs a clean history reset too.
        void setRayTracingReflections(bool enabled)
        {
            if (m_rayTracingReflections != enabled)
            {
                m_rayTracingReflections = enabled;
                m_renderGraph.ResetHistory(NRDHistoryKey);
            }
        }
        bool getRayTracingReflections() const { return m_rayTracingReflections; }
        // Ray tracing culling (§5.14, Unreal's ray tracing culling radius / angle): instances farther than the radius whose bounds
        // look smaller than the angle leave the TLAS. On by default at 300 m and 1 degree, which leaves a scene like Bistro whole.
        void setRayTracingCulling(bool enabled) { m_rtCullingEnabled = enabled; }
        bool getRayTracingCulling() const { return m_rtCullingEnabled; }
        // Async compute (§5.4.4): the screen-probe GI runs on the device's compute-only queue beside the graphics work. On by default
        // where the device has such a queue (isAsyncComputeAvailable); off, or without one, it runs on the graphics queue as before.
        void setAsyncComputeEnabled(bool enabled) { m_asyncComputeEnabled = enabled; m_renderGraph.SetAsyncCompute(enabled); }
        bool getAsyncComputeEnabled() const { return m_asyncComputeEnabled; }
        bool isAsyncComputeAvailable() const { return m_renderGraph.IsAsyncComputeAvailable(); }
        uint32_t getAsyncComputePassCount() const { return m_renderGraph.GetAsyncComputePassCount(); }
        void setRayTracingCullRadius(float radius) { m_rtCullRadiusMeters = std::max(WorldUnits::ToMeters(radius), 0.0f); }
        float getRayTracingCullRadius() const { return WorldUnits::FromMeters(m_rtCullRadiusMeters); }
        void setRayTracingCullAngle(float degrees) { m_rtCullAngleDegrees = std::clamp(degrees, 0.0f, 90.0f); }
        float getRayTracingCullAngle() const { return m_rtCullAngleDegrees; }
        // The TLAS's instances and those culling leaves out; BLAS evicted under the ray tracing budget (rebuilt when needed).
        uint32_t getTlasInstanceCount() const { return m_gpuScene.GetTlasBuildCount(); }
        uint32_t getTlasCulledCount() const { return m_gpuScene.GetTlasCulledCount(); }
        uint32_t getEvictedBlasCount() const { return m_evictedBlasCount; }
        void setPathTracingEnabled(bool enabled);
        bool isPathTracingEnabled() const { return m_pathTracingWanted; }
        // Path tracing is on (or its debug views) and its shaders are there: what the passes ask that path tracing replaces. While they
        // load, or when they could not be built, the hybrid renderer draws the whole image, shadows and all.
        bool isPathTracingShown() const
        {
            const nri::Pipeline& pipeline = m_pathTracerCompute ? m_pathTracerComputePipeline : m_pathTracerPipeline;
            return isPathTracingWanted() && pipeline && !pipeline.hasFailed();
        }
        void setPathTracingAccumulation(bool enabled) { m_pathTracingAccumulation = enabled; }
        bool isPathTracingAccumulation() const { return m_pathTracingAccumulation; }
        void setNRDShadowsEnabled(bool enabled)
        {
            if (!isNRDAvailable())
                enabled = false;
            if (m_nrdShadowsEnabled != enabled)
            {
                m_nrdShadowsEnabled = enabled;
                m_renderGraph.ResetHistory(NRDHistoryKey);
            }
        }
        bool getNRDShadowsEnabled() const { return m_nrdShadowsEnabled && isNRDAvailable(); }
        Nox::NRDReflectionDenoiser getNRDReflectionDenoiser() const { return m_nrdReflectionDenoiser; }
        void setNRDReflectionDenoiser(Nox::NRDReflectionDenoiser mode);

        // DDGI (Dynamic Diffuse Global Illumination)
        bool isDDGIEnabled() const { return m_ddgiEnabled; }
        void setDDGIEnabled(bool enabled)
        {
            if (m_ddgiEnabled != enabled)
            {
                m_ddgiEnabled = enabled;
                m_renderGraph.ResetHistory(DDGIHistoryKey);
            }
        }
        glm::vec3& getDDGIGridOrigin() { return m_ddgiGridOrigin; }
        glm::vec3& getDDGIGridSpacing() { return m_ddgiGridSpacing; }
        uint32_t getDDGIProbeCountX() const { return m_ddgiProbeCountX; }
        uint32_t getDDGIProbeCountY() const { return m_ddgiProbeCountY; }
        uint32_t getDDGIProbeCountZ() const { return m_ddgiProbeCountZ; }
        // Every cascade's probes (the atlases hold them all).
        uint32_t getDDGIProbeCountTotal() const { return m_ddgiProbeCountX * m_ddgiProbeCountY * m_ddgiProbeCountZ * getDDGICascadeCount(); }
        // Cascades in use: nested volumes around the camera, each DDGI Cascade Scale times wider than the one inside (1 for the fixed grid).
        uint32_t getDDGICascadeCount() const { return m_ddgiFollowCamera ? std::clamp(m_ddgiCascadeCount, 1u, 4u) : 1u; }
        uint32_t& getDDGICascadeSetting() { return m_ddgiCascadeCount; }
        float& getDDGICascadeScale() { return m_ddgiCascadeScale; }
        uint32_t getDDGIRaysPerProbe() const { return m_ddgiRaysPerProbe; }
        void setDDGIRaysPerProbe(uint32_t count) { m_ddgiRaysPerProbe = count; }
        float& getDDGIHysteresis() { return m_ddgiHysteresis; }
        // Probe relocation (DDGIRelocation.slang): probes inside walls or against surfaces move up to 45 % of a cell to free space.
        bool& getDDGIRelocation() { return m_ddgiRelocation; }
        float& getDDGINormalBias() { return m_ddgiNormalBias; }
        float& getDDGIDebugSphereRadius() { return m_ddgiDebugSphereRadius; }
        bool& getDDGIDebugXRay() { return m_ddgiDebugXRay; }
        void resetDDGIHistory() { m_renderGraph.ResetHistory(DDGIHistoryKey); }
        void resetDDGIGridToDefaults();
        // The probe volume follows the camera (on by default): centered on it, Spacing in meters (scaled by the project's world
        // unit), scrolled in whole cells with each probe's history kept. Off: the grid stays where Grid Origin / Grid Spacing say
        // (world units). Either way the volume hands over to the environment's irradiance at its faces.
        bool& getDDGIFollowCamera() { return m_ddgiFollowCamera; }
        glm::vec3& getDDGISpacingMeters() { return m_ddgiSpacingMeters; }
        // 1: every probe traces every frame; 2 / 4: half / a quarter of them in turn (cheaper, the light settles more slowly).
        uint32_t& getDDGIUpdateStride() { return m_ddgiUpdateStride; }

        // Diffuse GI: 0 the environment's irradiance (IBL), 1 DDGI, 2 ReSTIR GI, 3 screen probes (with DDGI underneath as the
        // world radiance cache: turn DDGI on with it).
        uint32_t getDiffuseGIMode() const { return m_diffuseGIMode; }
        void setDiffuseGIMode(uint32_t mode) { m_diffuseGIMode = mode; }
        // Ray tracing resolution, independent of DLSS (which scales everything, textures included): 1 traces every pixel, 2 one of each
        // 2 x 2 block (a quarter of the rays), a different one every frame, for RT reflections, RT shadows and RTAO; RTUpsample.slang
        // fills in the rest before their denoisers. The GI has its own (Screen Probe Spacing).
        uint32_t getRayTracingResolutionDivisor() const { return m_rtSubsample; }
        void setRayTracingResolutionDivisor(uint32_t divisor)
        {
            divisor = std::clamp(divisor, 1u, 2u);
            if (m_rtSubsample != divisor)
            {
                m_rtSubsample = divisor;
                m_renderGraph.ResetHistory(NRDHistoryKey);
            }
        }

        // The deferred lighting's shadow-ray budget: per pixel only the N lights that light it the most trace shadow rays (1..8),
        // the weaker ones light it unshadowed; 0 every light in range traces. The sun's shadow mask is outside the budget.
        uint32_t getShadowRayLightLimit() const { return m_shadowRayLightLimit; }
        void setShadowRayLightLimit(uint32_t limit) { m_shadowRayLightLimit = std::min(limit, 8u); }

        // ReSTIR GI runs for its mode, and for the "Indirect Diffuse GI Only" debug view (16) when no GI technique is chosen.
        bool isReSTIRGIRequested() const { return m_diffuseGIMode == 2 || (m_debugMode == 16 && m_diffuseGIMode == 0); }
        // Screen-probe GI (ScreenProbeCommon.slang): pixels per probe each way (8..32), spatial filter passes (0..3), frames
        // accumulated at most.
        uint32_t& getScreenProbeTileSize() { return m_screenProbeTileSize; }
        uint32_t& getScreenProbeFilterPasses() { return m_screenProbeFilterPasses; }
        uint32_t& getScreenProbeMaxHistory() { return m_screenProbeMaxHistory; }
        void resetScreenProbeHistory() { m_renderGraph.ResetHistory(ScreenProbeHistoryKey); }
        // Probes over the render resolution (the tile size's grid).
        nri::Extent2D getScreenProbeCounts() const;

        // ReSTIR GI (Screen-Space Diffuse Indirect Resampling via RTXDI)
        float& getReSTIRGISpatialRadius() { return m_restirGISpatialRadius; }
        uint32_t& getReSTIRGINumSpatialSamples() { return m_restirGINumSpatialSamples; }
        uint32_t& getReSTIRGIMaxHistoryLength() { return m_restirGIMaxHistoryLength; }
        float& getReSTIRGINormalThreshold() { return m_restirGINormalThreshold; }
        float& getReSTIRGIDepthThreshold() { return m_restirGIDepthThreshold; }
        bool& getReSTIRGIEnableBoilingFilter() { return m_restirGIEnableBoilingFilter; }
        float& getReSTIRGIBoilingFilterStrength() { return m_restirGIBoilingFilterStrength; }
        Nox::NRDDiffuseDenoiser getNRDGIDenoiser() const { return m_nrdGIDenoiser; }
        void setNRDGIDenoiser(Nox::NRDDiffuseDenoiser mode);

        // ReSTIR DI (Screen-Space Resampled Direct Lighting via RTXDI)
        uint32_t getDirectLightingMode() const { return m_directLightingMode; }
        void setDirectLightingMode(uint32_t mode) { m_directLightingMode = mode; }
        uint32_t& getReSTIRDINumLocalLightSamples() { return m_restirDINumLocalLightSamples; }
        uint32_t& getReSTIRDINumInfiniteLightSamples() { return m_restirDINumInfiniteLightSamples; }
        uint32_t& getReSTIRDIMaxHistoryLength() { return m_restirDIMaxHistoryLength; }
        float& getReSTIRDINormalThreshold() { return m_restirDINormalThreshold; }
        float& getReSTIRDIDepthThreshold() { return m_restirDIDepthThreshold; }
        uint32_t& getReSTIRDINumSpatialSamples() { return m_restirDINumSpatialSamples; }
        float& getReSTIRDISpatialRadius() { return m_restirDISpatialRadius; }
        bool& getReGIREnabled() { return m_regirEnabled; }
        float& getReGIRCellSize() { return m_regirCellSize; }
        glm::vec3& getReGIRGridCenter() { return m_regirGridCenter; }
        float& getReGIRSamplingJitter() { return m_regirSamplingJitter; }
        Nox::NRDDiffuseDenoiser getNRDDIDenoiser() const { return m_nrdDIDenoiser; }
        void setNRDDIDenoiser(Nox::NRDDiffuseDenoiser mode);
        Nox::NRDDiffuseDenoiser getNRDPTDenoiser() const { return m_nrdPTDenoiser; }
        void setNRDPTDenoiser(Nox::NRDDiffuseDenoiser mode);
        bool getPathTracerUsesRTXDI() const { return m_pathTracerUsesRTXDI; }
        void setPathTracerUsesRTXDI(bool enabled) { m_pathTracerUsesRTXDI = enabled; }

        // ReSTIR PT (Screen-Space Path Resampling via RTXDI) -- NOT to be confused with the NRD-PT
        // denoiser above (getNRDPTDenoiser/setNRDPTDenoiser), which denoises the PLAIN path tracer's
        // raw output. This is a separate, third path-tracing mode: RTXDI's own path-space resampling
        // (reuse whole light-carrying paths across pixels/frames via reconnection shift mapping), only
        // meaningful when Path Tracing is enabled.
        bool getReSTIRPTEnabled() const { return m_restirPTEnabled; }
        void setReSTIRPTEnabled(bool enabled) { m_restirPTEnabled = enabled; }
        // Temporal resampling (hybrid-shift reconnection against last frame's reservoir) currently
        // produces a visible lighting-rotation artifact under investigation -- defaults OFF so ReSTIR
        // PT stays in its known-good None-resampling state; flip this on only to test/debug Temporal.
        // Defined in Renderer.cpp (not inline here) -- it touches rtxdi::ReSTIRPTContext, which this
        // header only forward-declares (see the RTXDI-stays-behind-NRI rule at the top of this file).
        bool getReSTIRPTTemporalEnabled() const { return m_restirPTTemporalEnabled; }
        void setReSTIRPTTemporalEnabled(bool enabled);
        uint32_t& getReSTIRPTNumInitialSamples() { return m_restirPTNumInitialSamples; }
        uint32_t& getReSTIRPTMaxBounceDepth() { return m_restirPTMaxBounceDepth; }
        // The plain path tracer: vertices a path may have (1: direct light only) and light samples (NEE) per vertex (0: none -- light
        // found by the paths alone, its MIS weights 1).
        uint32_t& getPathTracerMaxBounces() { return m_pathTracerMaxBounces; }
        // How the plain path tracer traces: false its ray tracing pipeline (TraceRay, shader binding table), true the same shaders
        // as one compute shader with inline ray queries (PathTracer/PathTracerCompute.slang). Default: compute on D3D12, whose ray
        // tracing pipeline hung the GPU at the path tracer's DispatchRays; the pipeline on Vulkan.
        bool& getPathTracerCompute() { return m_pathTracerCompute; }
        uint32_t& getPathTracerLightSamples() { return m_pathTracerLightSamples; }
        uint32_t& getReSTIRPTMaxRcVertexLength() { return m_restirPTMaxRcVertexLength; }
        uint32_t& getReSTIRPTNumNeeSamples() { return m_restirPTNumNeeSamples; }
        float& getReSTIRPTRoughnessThreshold() { return m_restirPTRoughnessThreshold; }
        float& getReSTIRPTDistanceThreshold() { return m_restirPTDistanceThreshold; }
        uint32_t& getReSTIRPTMaxHistoryLength() { return m_restirPTMaxHistoryLength; }
        uint32_t& getReSTIRPTMaxReservoirAge() { return m_restirPTMaxReservoirAge; }
        float& getReSTIRPTNormalThreshold() { return m_restirPTNormalThreshold; }
        float& getReSTIRPTDepthThreshold() { return m_restirPTDepthThreshold; }
        bool& getReSTIRPTEnablePermutationSampling() { return m_restirPTEnablePermutationSampling; }

        // The engine's own temporal anti-aliasing (TAA.slang) while DLSS does not run (not supported, or off): the camera jitters and
        // each frame blends into the reprojected history. The path tracer accumulates by itself and skips it.
        void setTAAEnabled(bool enabled) { m_taaEnabled = enabled; }
        bool getTAAEnabled() const { return m_taaEnabled; }
        // Whether TAA resolves this frame: on, upscaler not evaluating, no path tracer.
        bool isTAAActive() const
        {
            return m_taaEnabled && m_taaPipeline && !isUpscalerActive() && !isPathTracingShown();
        }
        void setCameraJitterEnabled(bool enabled) { m_cameraJitterEnabled = enabled; }
        bool getCameraJitterEnabled() const { return m_cameraJitterEnabled; }
        // Editor, while the camera is jittered (DLSS / DLAA): the display-resolution entity IDs and depth are drawn again without the
        // jitter instead of blitted, so the grid, gizmo lines, collider wireframes and picking hold still. Costs a depth-only pass.
        void setStableEditorDepth(bool enabled) { m_stableEditorDepth = enabled; }
        bool getStableEditorDepth() const { return m_stableEditorDepth; }
        // Quality presets (docs/plans/Hybrid_Renderer_Plan_2026-10.md §2), as games offer them: two families of rungs.
        // Raster Low / Medium / High: no ray tracing at all (shadow maps, SSAO or GTAO, contact shadows, SSR, the raster probe volume, SSGI
        // on High) -- what a GPU without ray tracing to spare runs. Ray Traced Low / Medium / High / Ultra: the hybrid renderer's rungs
        // (Low: RT sun shadows, the 4 strongest lights a pixel at half ray tracing resolution, screen probes, SSAO, DLSS Performance; up to
        // Ultra: every RT feature, Ray Reconstruction, Auto Exposure). Custom: the settings were changed one by one.
        // (Until 2026-12-03 the rungs were Low / Medium / High / Ray Traced (All) / Raster (All) -- the first three ray traced, which the
        // user found misleading; ParseQualityName reads those names as Ray Traced Low / Medium / High / Ultra and Raster High.)
        enum class RenderQuality : uint8_t { RasterLow, RasterMedium, RasterHigh, RayTracedLow, RayTracedMedium, RayTracedHigh, RayTracedUltra, Custom };
        // Every preset, in the order the menus list them.
        static constexpr std::array<RenderQuality, 7> QualityPresets = { RenderQuality::RasterLow, RenderQuality::RasterMedium, RenderQuality::RasterHigh,
                                                                         RenderQuality::RayTracedLow, RenderQuality::RayTracedMedium,
                                                                         RenderQuality::RayTracedHigh, RenderQuality::RayTracedUltra };
        void ApplyQualityPreset(RenderQuality quality);
        RenderQuality GetCurrentQuality() const; // the preset the settings equal now, or Custom
        RenderQuality GetRecommendedQuality() const; // from this GPU's memory budget, its output resolution and DLSS
        static const char* GetQualityName(RenderQuality quality);
        static RenderQuality ParseQualityName(const std::string& name, RenderQuality fallback);
        static bool IsRayTracedQuality(RenderQuality quality) { return quality >= RenderQuality::RayTracedLow && quality <= RenderQuality::RayTracedUltra; }
        // The preset, or the raster one in its place where ray tracing is not available.
        RenderQuality GetAvailableQuality(RenderQuality quality) const;
        // A project's setting (ProjectConfig::RenderQuality): "Auto" applies the recommended preset, a preset's name that preset,
        // anything else (Custom) leaves the settings as they are.
        void ApplyQualitySetting(const std::string& setting);
        // The project's settings on top of the preset (ProjectConfig::Renderer): each one that is set (>= 0) replaces the preset's.
        void ApplyProjectRendererSettings(const ProjectRendererSettings& settings);

        // Glass (transmissive materials) refracts the lit scene behind it, bent by IOR and thickness and blurred by roughness (a copy of
        // the scene with blur mips; transparent surfaces then draw in a pass of their own). Off: transmission only lowers the alpha.
        void setRefractionEnabled(bool enabled) { m_refractionEnabled = enabled; }
        bool getRefractionEnabled() const { return m_refractionEnabled; }
        // Smooth glass traces its refraction (Hybrid_Renderer_Plan_2026-10.md §4 H3) while ray tracing is on; rough glass and
        // this off use the screen-space refraction.
        void setRTRefractionEnabled(bool enabled) { m_rtRefractionEnabled = enabled; }
        bool getRTRefractionEnabled() const { return m_rtRefractionEnabled; }
        // Order-independent transparency (Hybrid_Renderer_Plan_2026-10.md §4 H4, weighted blended): transparent surfaces and
        // alpha-blended particles add into two targets in any order, resolved over the scene once (OITComposite.slang). Many
        // overlapping layers (foliage cards, smoke) stop popping when their order changes; layers of very different colors blend
        // toward their average instead of the nearest one winning. Off: sorted back to front, by object.
        // Editor: every mesh's triangle edges over the image (Show > Wireframe).
        void setWireframeOverlay(bool enabled) { m_wireframeOverlay = enabled; }
        bool getWireframeOverlay() const { return m_wireframeOverlay; }
        // Editor: the Show flags of the viewport in use (the camera's own view), the same bits as an extra view's: ExtraViewNoSky
        // (black behind the geometry), ExtraViewNoParticles (no particle systems), ExtraViewOutline (the selection's outline; off
        // hides it). Unlit and Wireframe there are the debug view and the wireframe overlay. A game (no editor) never sets it.
        void setMainViewFlags(uint32_t flags) { m_mainViewFlags = flags; }
        uint32_t getMainViewFlags() const { return m_mainViewFlags; }
        void setOITEnabled(bool enabled) { m_oitEnabled = enabled; }
        bool getOITEnabled() const { return m_oitEnabled; }
        // How OIT weights the layers (Passes/AVBOITPasses.cpp, OITShared.slang): AVBOIT (adaptive voxel-based OIT, Drobot, SIGGRAPH
        // 2025; Unreal's AVBOIT): by the transmittance in front of each, from a low-resolution volume of every transparent surface
        // built first -- in order wherever layers are a slice apart, glass tints what is behind it; weighted blended (McGuire and Bavoil
        // 2013): by an ad hoc depth weight. Both resolve the tint of glass per color channel.
        enum class OITMethod : uint8_t { WeightedBlended, AVBOIT };
        void setOITMethod(OITMethod method) { m_oitMethod = method; }
        OITMethod getOITMethod() const { return m_oitMethod; }
        // AVBOIT's physical depth slices (16-256; memory: render size / 8 squared x slices x 8 bytes) and how far along the view ray
        // they reach (meters); nearer than ~2 m they are about evenly spaced, beyond on a log curve, and empty depth ranges take none.
        void setAVBOITSlices(uint32_t slices) { m_avboitSlices = std::clamp(slices, 16u, 256u); }
        uint32_t getAVBOITSlices() const { return m_avboitSlices; }
        void setAVBOITDistanceMeters(float meters) { m_avboitDistanceMeters = std::max(meters, 1.0f); }
        float getAVBOITDistanceMeters() const { return m_avboitDistanceMeters; }
        // OIT is for the raster pipeline alone. The hybrid one sorts its glass back to front and traces through it (ray traced
        // glass, shadows, GI): blended OIT layers there averaged glass in front of glass into see-through.
        bool isOITActive() const { return m_oitEnabled && !m_rayTracingEnabled; }
        glm::vec2 getCurrentJitter() const { return m_currentJitter; }

        Ref<Texture2D> UploadTexture(const TextureData& cpuData);

        // Streamed uploads (§5.11.4), main thread unless noted. Begin* creates the resource with staging for it (empty
        // when wait is false and staging has no room this frame); once the staging is written, End* records the copies
        // and returns the value they complete at; Publish* hands the resource to frames once that value has passed
        // (GetCompletedUploadValue). With nextFrameReads the next frame waits for the copies instead, so the resource
        // can be published right away (synchronous loads).
        // The image for the texture's mips [firstMip, last] with staging for the first uploadMipCount of them, laid out
        // as in the cooked file (dataSize: the whole texture's texel bytes).
        std::optional<TextureUpload> BeginTextureUpload(const TextureData& texture, uint32_t firstMip, uint32_t uploadMipCount, uint64_t dataSize, bool wait);
        // The uploaded mips, then keptMipCount mips of keptFrom (from its mip keptFromMip) into the image mips after them.
        uint64_t EndTextureUpload(const TextureUpload& upload, bool nextFrameReads, Nox::Texture2D* keptFrom = nullptr, uint32_t keptFromMip = 0,
                                  uint32_t keptMipCount = 0);
        void PublishTexture(Texture2D& texture);
        std::optional<MeshUpload> BeginMeshUpload(const MeshData& data, bool isOpaque, bool wait);
        // Any thread: the submesh's streams into its staging, with the offsets of its ranges, and its counts and bounds.
        static void WriteMeshUpload(const MeshData& data, MeshUpload& upload);
        // Whether the cluster is in the submesh's first BLAS: the original clusters, or for streamed geometry the finest of its root pages.
        static bool rtCluster(const MeshData& data, size_t cluster);
        uint64_t EndMeshUpload(const MeshUpload& upload, bool nextFrameReads);
        // Draws from now on, ray traced once its BLAS is built in a frame.
        MeshHandle PublishMesh(const MeshUpload& upload);
        // Staging of a Begin* whose copies were never recorded.
        void AbandonUpload(const StagingSpan& staging) { m_uploads.ReleaseStaging(staging); }
        // A mesh upload begun but never published (its copies not recorded): the staging and the ranges go back. Without a renderer: nothing.
        static void AbandonMeshUpload(const MeshUpload& upload);
        // Whether a published mesh is in the ray tracing scene yet (its BLAS built in a frame: until then its instances draw but rays
        // miss them). VX7: a voxel part's old mesh stays traced until its new one is.
        bool IsMeshRayTraced(const MeshHandle& handle) const;
        // Once everything that a started scene loads is there, a block of video memory is kept ready: what the game needs later does not
        // wait for the system (a frame of 20 to 50 ms).
        static void ReserveMemoryAfterLoading() { s_reserveMemory = true; }
        void ReserveMemory(bool loading);
        uint64_t GetCompletedUploadValue() const { return m_uploads.GetCompletedValue(); }
        // Meshes that draw but are not ray traced yet (their BLAS waits for a frame's build budget).
        size_t GetPendingBlasBuilds() const { return m_blasBuilds.size(); }
        // Geometry streaming (§5.7.2): once per frame from the asset manager, within the upload budget it shares with the loads.
        void UpdateGeometryStreaming(uint64_t& uploadBudget) { m_geometryStreamer.Update(uploadBudget); }
        GeometryStreamer& GetGeometryStreamer() { return m_geometryStreamer; }
        // Whether loads read only the root pages of geometry that streams (the rest follows the feedback); off: every page.
        bool IsGeometryStreamingEnabled() const { return m_geometryStreamer.IsEnabled(); }
        static bool StreamsGeometryPages();
        // Streaming virtual textures (§5.12.2): a loaded virtual texture's tail image and cooked header (its material texture index
        // carries shaderio::MaterialTextureVirtual from now on); false when it cannot stream (it draws with its tail).
        bool RegisterVirtualTexture(Texture2D& tail, const CookedTextureHeader& header);
        // Its tail image is being unloaded.
        void UnregisterVirtualTexture(uint32_t slot);
        // Once per frame from the asset manager, within the upload budget it shares with the loads.
        void UpdateVirtualTextures(uint64_t& uploadBudget) { m_virtualTextures.Update(uploadBudget); }
        VirtualTextureStreamer& GetVirtualTextures() { return m_virtualTextures; }
        // Whether textures cooked as virtual load as virtual textures (else mip streamed).
        bool IsVirtualTexturingEnabled() const { return m_virtualTextures.IsEnabled(); }
        // What a memory category holds and may hold (§5.8.3); the budget is 0 until the first sample.
        const MemoryCategoryStats& GetMemoryCategory(MemoryCategory category) const
        {
            return m_memoryBudget.GetCategories()[static_cast<size_t>(category)];
        }
        // The newest texture streaming feedback (one entry per image slot, MipFeedback.slang) and a number that changes
        // with every readback.
        const std::vector<uint32_t>& GetMipFeedback(uint64_t& outSerial) const
        {
            outSerial = m_mipFeedbackSerial;
            return m_mipFeedback;
        }
        // Textures finished loading: materials resolve their texture paths again (they drew without them so far).
        static void MarkTexturesLoaded();
        // What the shaders' material texture functions take for a loaded texture: its image's slot, marked when it is a virtual texture.
        static uint32_t GetMaterialTextureIndex(const Texture2D& texture);
        Ref<Texture2D> createSolidColorTexture(uint8_t r, uint8_t g, uint8_t b, uint8_t a);
        void InitializeEnvironmentLighting(const std::filesystem::path& environmentPath, float rotation);
        void releaseEnvironmentTextures(bool keepBrdfLut);
        Ref<Texture2D> createEnvironmentCube(uint32_t size, nri::ImageFormat format);
        void createIBLPipelines();
        void generateEnvironmentLighting();
        void createBRDFLut();
        void createProceduralSkyPipelines();
        void createProceduralSkyResources();
        void addProceduralSkyPass();
        void addPreviewEnvironmentPass();
        shaderio::PushConstantSkyAtmosphere makeSkyAtmospherePush(const SkyAtmosphereSettings& settings, const glm::vec2& cloudOffsetKm,
                                                                  float viewerAltitudeKm) const;
        // The height the sky is seen from (km): the settings' altitude of the world origin plus the camera's.
        float skyViewerAltitudeKm() const;
        RGTexture addAerialPerspectivePass();
        // The clouds' shadow map for this frame (SkyAtmosphere.slang cloudShadowMain) and its uniforms; none without clouds.
        void addCloudShadowPass();

        template <class T>
        void UploadBufferSlice(nri::Buffer& dstBuffer, const T* data, uint32_t elementOffset, uint32_t elementCount);

        MeshHandle UploadMeshGeometry(const MeshData& data, bool isOpaque = true);

        // Without a renderer (a headless server) no geometry is uploaded: the mesh asset keeps its CPU data (hierarchy, materials,
        // skeleton) with empty submesh handles.
        static MeshHandle UploadMesh(const MeshData& data, bool isOpaque = true)
        {
            if (!s_Instance)
                return {};
            return s_Instance->UploadMeshGeometry(data, isOpaque);
        }

        void UnloadMeshGeometry(const MeshHandle& handle);
        void deferAssetRelease(Ref<Asset> asset);

        // Keeps an unloaded asset alive until in-flight frames can no longer reference its GPU
        // resources; the asset's destructor (texture slot release, mesh free) runs afterwards.
        static void DeferAssetRelease(Ref<Asset> asset)
        {
            // Through a function, never into the members: inline access here bakes the renderer's layout into every
            // translation unit that includes this header.
            if (s_Instance && asset)
                s_Instance->deferAssetRelease(std::move(asset));
        }

        // Device-local (VRAM) bytes, as last sampled (a few times a second): what the engine's resources hold (allocated, not the
        // allocator's blocks, which stay when what is in them is freed), and what the process uses in all (VK_EXT_memory_budget).
        static uint64_t GetDeviceLocalAllocatedBytes();
        static uint64_t GetDeviceLocalMemoryUsage();

        // Drops cached path -> bindless-slot entries for the given (now freed) texture slots.
        static void InvalidateTextureDescriptorSlots(const std::vector<uint32_t>& slots);
        // A texture's settings that the material texture index carries changed (its Filter): every material and voxel world is packed again.
        static void OnTextureSettingsChanged();

        static void UnloadMesh(const MeshHandle& handle)
        {
            if (s_Instance)
                s_Instance->UnloadMeshGeometry(handle);
        }
        
        void setDLSSEnabled(bool enabled);
        bool isDLSSEnabled() const { return m_dlssEnabled; }
        void setUpscaleMode(nri::UpscalerMode mode);
        nri::UpscalerMode getUpscaleMode() const { return m_dlssMode; }
        // DLSS Super Resolution's network (NriUpscalerModel): the best for the mode, or the fast one.
        void setUpscaleModel(nri::UpscalerModel model);
        nri::UpscalerModel getUpscaleModel() const { return m_dlssModel; }
        bool isDLSSSupported() const
        {
            return static_cast<bool>(m_dlssSR);
        }
        void setDLSSRayReconstructionEnabled(bool enabled);
        bool isDLSSRayReconstructionEnabled() const { return m_dlssRayReconstructionEnabled; }
        bool isDLSSRayReconstructionSupported() const
        {
            return static_cast<bool>(m_dlssRR);
        }
        bool isMetalBackend() const
        {
            return m_device && m_device.getAPI() == NRI_GRAPHICS_API_METAL;
        }
        bool isNRDAvailable() const;
        uint64_t ComputeShaderSourceHash(const std::filesystem::path& sourcePath) const;
        bool isUsingMetalFX() const
        {
            if (m_upscalerSRType.has_value())
            {
                return *m_upscalerSRType == NRI_UPSCALER_TYPE_METALFX_TEMPORAL ||
                       *m_upscalerSRType == NRI_UPSCALER_TYPE_METALFX_DENOISED ||
                       *m_upscalerSRType == NRI_UPSCALER_TYPE_METALFX_SPATIAL;
            }
            if (m_upscalerRRType.has_value())
                return *m_upscalerRRType == NRI_UPSCALER_TYPE_METALFX_DENOISED;
            return isMetalBackend();
        }
        bool isUpscalerActive() const
        {
            return m_dlssEnabled && m_dlssMode != NRI_UPSCALER_MODE_OFF && isDLSSSupported();
        }
        bool isUpscalerDenoiserActive() const
        {
            return isUpscalerActive() && m_dlssRayReconstructionEnabled && isDLSSRayReconstructionSupported();
        }
        bool doesUpscalerNeedJitter() const
        {
            return isUpscalerActive() && (m_upscalerSRType != NRI_UPSCALER_TYPE_METALFX_SPATIAL || isUpscalerDenoiserActive());
        }
        const char* getUpscalerName() const
        {
            if (m_upscalerSRType.has_value())
            {
                switch (*m_upscalerSRType)
                {
                case NRI_UPSCALER_TYPE_DLSS_SR: return "DLSS";
                case NRI_UPSCALER_TYPE_METALFX_TEMPORAL: return "MetalFX";
                case NRI_UPSCALER_TYPE_METALFX_SPATIAL: return "MetalFX Spatial";
                default: break;
                }
            }
            return isMetalBackend() ? "MetalFX" : "DLSS";
        }
        const char* getUpscalerNativeAAModeName() const
        {
            return isUsingMetalFX() ? "Native AA" : "DLAA";
        }
        const char* getUpscalerDenoiserName() const
        {
            if (m_upscalerRRType.has_value())
            {
                switch (*m_upscalerRRType)
                {
                case NRI_UPSCALER_TYPE_DLSS_RR: return "DLSS Ray Reconstruction";
                case NRI_UPSCALER_TYPE_METALFX_DENOISED: return "MetalFX Denoised";
                default: break;
                }
            }
            return isUsingMetalFX() ? "MetalFX Denoised" : "DLSS Ray Reconstruction";
        }
        const char* getUpscalerDenoiserShortName() const
        {
            return isUsingMetalFX() ? "MetalFX Denoised" : "DLSS RR";
        }
        const char* getUpscalerDenoiserToggleName() const
        {
            return isUsingMetalFX() ? "MetalFX Denoised" : "Ray Reconstruction";
        }

    private:
        template <typename MeshAsset>
        bool addSubmeshInstances(const glm::dmat4& world, const MeshAsset& mesh, const MeshComponent& component, const MaterialComponent* material,
                                 int32_t entityID, std::vector<uint32_t>& outInstances, std::vector<AssetHandle>& outMissingAssets, bool hidden,
                                 bool rayTracedOnly, bool editorProxy = false, bool distant = false);
        // Shared material record of a submesh: its material asset when loaded, else the mesh's embedded material.
        MaterialData entityMaterialData(const MaterialData& meshMaterial, AssetHandle materialAsset, const MaterialComponent& component,
                                        uint32_t submesh, bool& outComplete, std::vector<AssetHandle>& outMissingAssets);
        uint32_t acquireEntityMaterial(int32_t entityID, uint32_t submesh, const MaterialData& data);
        template <typename MeshAsset>
        void refreshEntityMaterials(const MeshAsset& mesh, const MeshComponent& component, const MaterialComponent& material, int32_t entityID);
        uint32_t acquireGpuMaterial(uint64_t meshAsset, uint32_t submesh, const MaterialData& meshMaterial, AssetHandle materialAsset,
                                    bool& outComplete, std::vector<AssetHandle>& outMissingAssets);
        // Re-packs materials whose texture slots may have changed (texture imported or unloaded).
        void refreshGpuMaterials();
        void readPickResult(uint32_t frameSlot);
        void readRaycastResults(uint32_t frameSlot);
        void addEditorRaycastPass();
        void createEditorRaycastPipeline(bool forceCompile = false);
        void readTextureReadbacks(uint32_t frameSlot);
        void readInspectionProbe(uint32_t frameSlot);
        void readCullStats(uint32_t frameSlot);
        void readBlasCompactedSizes(uint32_t frameSlot);
        // BLAS residency under the ray tracing budget (§5.9 / §5.14): evicted BLAS a traced instance needs again are queued to
        // build; over the budget, the BLAS of meshes no traced instance needed for BlasEvictionFrames go, longest unneeded first.
        void manageBlasResidency();
        void readMipFeedback(uint32_t frameSlot);
        void readClusterStats(uint32_t frameSlot);
        void readGeometryFeedback(uint32_t frameSlot);

        void initRenderer();
        void cleanupSwapChain();
        void recreateSwapChain();
        void createSwapChain();
        void createCompiler();
        void watchShader(const std::filesystem::path& path, const std::string& pipelineKey, std::function<void()> reloadFn);
        void watchRayTracingShader(const std::filesystem::path& path, const std::string& pipelineKey, std::function<void()> reloadFn); // (once it is prepared)

        void createUnlitPipeline(bool forceCompile);
        void createTransparentLitPipeline(bool forceCompile);
        void createWireframePipeline(bool forceCompile = false);
        void createPresentPipeline(bool forceCompile);
        void createComputePipeline();
        void createSkyboxPipeline(bool forceCompile);
        void createLightShapesPipeline(bool forceCompile);
        void createCommandPool();

        void createSceneResources();
        // Recomputes m_renderSize from the current output size + DLSS mode. Graph-owned render targets follow the new
        // size by themselves; this resets every history and the size-dependent denoiser/upscaler/RTXDI state. Called on
        // viewport resize, DLSS enable/disable, and DLSS mode change.
        void applyRenderResolution();
        void applyPendingRenderResolutionIfNeeded();
        
        // Visability
        void createVisibilityPipeline(bool forceCompile);
        void createComputeSkinningPipeline(bool forceCompile = false);
        // G-Buffer
        void createGBufferPipeline(bool forceCompile = false);
        // The G-buffer resolve's pipeline description for a source (GBufferMaterial.slang, or its material graph variant).
        // The G-buffer resolve (GBufferMaterial.slang) in two draws: first the pixels of plain materials on rigid meshes with a small
        // shader (most of a frame), then the rest -- skinned, voxels, lobes, toon, subsurface, material graphs -- with the whole one. Each
        // comes with and without motion vectors and virtual textures.
        struct GBufferResolvePipelines
        {
            std::array<nri::Pipeline, 4> Plain;
            std::array<nri::Pipeline, 4> Rest;
            nri::Pipeline MipFeedback; // compute: the mips the visible pixels want (texture streaming), one pixel of each 8x8 block
            static size_t Index(bool writeVelocity, bool virtualTextures) { return (writeVelocity ? 0u : 1u) + (virtualTextures ? 0u : 2u); }
            explicit operator bool() const { return static_cast<bool>(Rest[0]); }
            void reset() { *this = {}; }
        };
        static nri::PipelineDesc gbufferPipelineDesc(const std::string& source, bool writeVelocity, bool virtualTextures, bool plain);
        static nri::PipelineDesc mipFeedbackPipelineDesc(const std::string& source);
        // PBR
        void createDeferredLightingPipeline(bool forceCompile = false);
        void createVariableRateLightingPipelines(bool forceCompile = false);
        // SSAO / RTAO
        void createSSAOPipeline(bool forceCompile = false);
        void createSSAOBlurPipeline(bool forceCompile = false);
        void createRTAOPipeline(bool forceCompile = false);
        void createSSAOKernel();
        void addSSAOPass();
        float ambientOcclusionShortRangePixels() const;
        void addRTAOPass();
        void addOcclusionBlurPass();
        // Post Process
        void createPostProcessPipeline(bool forceCompile = false);
        void createAutoExposurePipelines(bool forceCompile = false);
        void createColorPyramidPipelines(bool forceCompile = false);
        void createParticlePipeline(bool forceCompile = false);
        void createVfxComputePipelines(bool forceCompile = false);
        void addVfxSimulatePass();
        void createOITCompositePipeline(bool forceCompile = false);
        // Render graph texture inspection
        void createTextureInspectPipeline(bool forceCompile = false);
        // GPU instance culling (InstanceCulling.slang: cull, count, offset, write, late) and the depth pyramid build
        void createInstanceCullingPipelines(bool forceCompile = false);
        void createHiZBuildPipeline(bool forceCompile = false);
        void createRRGuidesPipeline(bool forceCompile = false);
        void createTAAPipeline(bool forceCompile = false);
        
        // NRD
        void createShadowMaskPipeline(bool forceCompile = false);
        void createNRDGuidesPipeline(bool forceCompile = false);
        void createReflectionPipeline(bool forceCompile = false);
        
        // Path Tracer
        void createPathTracerPipeline(bool forceCompile = false);

        // DDGI (Dynamic Diffuse Global Illumination)
        void createDDGIPipelines(bool forceCompile = false);
        void createScreenProbePipelines(bool forceCompile = false);
        void createRTUpsamplePipelines(bool forceCompile = false);

        // ReSTIR GI (Screen-Space Diffuse Path Resampling via RTXDI)
        void createRTXDINeighborOffsets();
        void createReSTIRGIPipelines(bool forceCompile = false);

        // ReSTIR DI (Screen-Space Resampled Direct Lighting via RTXDI)
        void createReSTIRDIPipelines(bool forceCompile = false);

        // ReSTIR PT (Screen-Space Path Resampling via RTXDI)
        // RTXDI's own buffer-index rotation and defaults; recreated with the render size.
        void createReSTIRPTContext();
        void createReSTIRPTPipelines(bool forceCompile = false);

        void createTextureImage();
        void initGeometryBuffers();
        void createUniformBuffers();
        void createDrawListBuffers(uint64_t bufferSize);
        void createSelectedEntityIDBuffers();
        void createDescriptorHeaps();
        nri::CommandBuffer beginSingleTimeCommands();
        void endSingleTimeCommands(nri::CommandBuffer&& commandBuffer);
        // Frame render graph (§5.4): recordFrame builds, compiles and executes it and returns the frame's command buffers
        // in submission order. prepareFrameGraph imports the renderer's resources and resolves this frame's CPU-side
        // state; the add* functions (Renderer/Passes/*.cpp) contribute each feature's passes in frame order and make every
        // CPU-side decision there: execute callbacks only record, possibly on worker threads.
        std::span<const RGSubmission> recordFrame(uint32_t imageIndex);
        std::vector<nri::TimelinePoint> m_submitWaitScratch;
        // Start of every frame command buffer: descriptor heaps and the dynamic state every pass builds on.
        void applyCommandBufferBaseline(nri::CommandBuffer& cmd) const;
        void prepareFrameGraph(uint32_t imageIndex);
        void addGpuSceneUpdatePass();
        void addComputeSkinningPass();
        void addAnimatedBLASPass();
        // Culls the draw list for the camera view into its visible instances, indirect commands and draw counts.
        void addInstanceCullingPass();
        // The culling dispatches of one view (the camera, or an extra view): its uniforms and CullView, the Hi-Z it tests against
        // (none: no occlusion test).
        void addCullingDispatchPass(const char* name, const ViewDrawResources& draws, RGBuffer flags, RGBuffer blocks, uint32_t entryCount,
                                    RGTexture hiZ, nri::Buffer* uniformBuffer, nri::Buffer* cullViewBuffer);
        // The same for several views in one pass (the lamps' shadow maps, the light probes).
        void addCullingDispatchPass(const char* name, std::vector<CullingJob> jobs, uint32_t entryCount, RGTexture hiZ);
        // The editor's extra views (SubmitExtraView): culling, one forward raster pass, tonemapping and the world overlay each.
        void addExtraViewPasses();
        // After resolveFrameUniforms: each extra view's copy of the frame's uniforms with its own camera.
        void updateExtraViewUniforms();
        // Depth pyramid of this frame's visibility depth, then phase 2: the occluded candidates against it.
        void addHiZBuildPass();
        void addInstanceCullingLatePass();
        // Draws what phase 2 found visible into the visibility buffer and depth.
        void addVisibilityLatePass();
        void addBLASBuildPass();
        void addVoxelRayBuildPass(); // this frame's chunks of the voxel world as boxes (VoxelRayScene)
        void addTLASBuildPass();
        void addVisibilityPass();
        void addGBufferPass();
        void addNRDGuidesPass();
        // Empties the frame's mip feedback, once: before the first pass whose pixels report into it.
        void addMipFeedbackClearPass();
        void addMipFeedbackPass(const std::function<shaderio::PushConstantVisibilityDebug(RGPassContext&, bool)>& makePush);
        void addMipFeedbackReadbackPass();
        void addClusterStatsReadbackPass();
        // Geometry streaming (§5.7.2): the frame's page activations and evictions (cluster records, resident flags), right after the
        // GPU scene update and before anything reads them; the feedback (which pages the LOD wants) and its readback.
        void addGeometryPagesUpdatePass();
        void addGeometryFeedbackPass();
        void createGeometryStreamingPipelines();
        void addRTShadowPasses();
        // The sun's cascaded shadow maps (Passes/ShadowMapPasses.cpp): culling and a depth pass per cascade, then the resolve into the
        // shadow mask; replaces addRTShadowPasses' sun mask (SunShadowMode::ShadowMaps).
        void addShadowMapPasses();
        // An orthographic depth view of the shadow casters from the sun (a cascade, the irradiance volume's sun map): its culling (the
        // view's side planes) and its depth pass into `map`, through `uniformBuffer` (the view's copy of the uniforms).
        // A map of the voxel world alone, kept from frame to frame (the sun cascades): Draw fills it again, else its contents stay; the
        // meshes go over a copy of it.
        struct SunVoxelLayer
        {
            RGTexture Map;
            bool Draw;
            const char* PassName;
            // Not whole: Previous moved by whole texels into Map, and these rectangles drawn again (ShadowMapScroll.h).
            RGTexture Previous;
            glm::ivec2 Offset; // (given with Previous)
            std::vector<TexelRect> Rects;
        };
        void addSunDepthPasses(const char* cullName, const char* depthName, const char* voxelCullName, RGTexture map, uint32_t resolution,
                               const glm::mat4& viewProj, const glm::vec3& lightForward, nri::Buffer* uniformBuffer, nri::Buffer* cullViewBuffer,
                               float slopeBiasClamp, bool voxels = true, bool depthClamp = true, SunVoxelLayer layer = {});
        // An asset preview's shadow map (ExtraViewScene::Shadows): its view, the depth pass, the table the forward pass looks it up
        // through (Passes/ExtraViewPasses.cpp). Invalid when the view has none this frame.
        RGTexture addExtraViewShadowPasses(uint32_t index);
        void createShadowMapPipelines(bool forceCompile = false);
        // Local lights' shadow maps (Passes/ShadowMapPasses.cpp): which lights, their views and tiles, culling per light, one depth pass
        // into the atlas; after Compile the atlas slot, the per-light view table and each view's copy of the uniforms.
        void addLocalShadowPasses();
        // The voxel shadow self-check's passes (after the atlas): coverage of each light's first tile, then a copy of the counts and the
        // coverage for readLocalShadowVoxelCheck; the CPU's expected counts at the start of each log window.
        void addLocalShadowVoxelCheck(RGBuffer check, const std::array<RGBuffer, MaxLocalShadowLights>& counts, uint32_t atlasSize);
        // Screen-space reflections (Passes/ReflectionPasses.cpp): the trace before the deferred lighting, and the lit scene with blur
        // mips it reflects next frame, after the forward passes.
        void createSSRPipeline(bool forceCompile = false);
        void addSSRPass();
        void addSSRHistoryPass();
        // SSR's Hi-Z: the closest depth of every 2 x 2, 4 x 4 ... block of `depth` (HiZBuild.slang keepClosest), half its size at mip 0
        // (level 0 of the trace is the depth itself). Returns the pyramid; `mipLevels` its mips.
        RGTexture screenTraceHiZ(); // FrameGraphResources::ScreenTraceHiZ, made by the first who asks for it
        RGTexture addSSRHiZPass(RGTexture depth, const char* name, uint32_t& mipLevels);
        // The depth of the pixels the half-resolution effects trace (HiZBuild.slang): one of each 2 x 2 block, as it is, and at the
        // smaller levels one of each 4 x 4, 8 x 8 ... -- the values they read from the depth buffer, close together in memory. Made by
        // the first pass of a frame that asks for it; invalid without the half resolution.
        RGTexture tracedDepth();
        void addSSGIPasses();
        void addLightProbeGatherPass();
        void addLampShadowPasses();
        void createVolumetricFogPipelines(bool forceCompile = false);
        void addVolumetricFogPass();
        // Post effects before the tonemapper: depth of field, motion blur, bloom's chain. Returns the image the tonemapper reads (the
        // input when neither runs) and the bloom (invalid without it).
        struct PostEffectOutputs
        {
            RGTexture Hdr;
            RGTexture Bloom;
            bool HdrChanged = false; // depth of field or motion blur ran: Hdr is theirs
        };
        void createPostEffectPipelines(bool forceCompile = false);
        PostEffectOutputs addPostEffectPasses(RGTexture hdrSource);
        // Outlines (PostProcessSettings::Outlines; SceneOutline.slang): over the lit scene at the render resolution, before TAA / DLSS.
        void createSceneOutlinePipeline(bool forceCompile = false);
        void createUIScreenEffectPipelines(bool forceCompile = false);
        // The Custom Lit pass's and the forward variant's pipelines from the generated sources (CustomLitShaders.h); false when they fail.
        bool createCustomLitPipelines(bool forceCompile);
        // A pipeline built now (desc.buildNow) that throws when it does not build -- for the builds with a fallback of their own (Custom
        // Lit, the graph variants): NoxRHI otherwise gives back a pipeline that did not build and skips its work. Any thread.
        nri::Pipeline createBuiltPipeline(const nri::PipelineDesc& desc);
        // The path tracer's pipeline for the current Path Tracer Dispatch, built on a worker thread the first time path tracing is on;
        // until then, and when it failed, isPathTracingShown is false (the hybrid renderer draws the frame). Not at start-up: the GPU driver keeps memory for the
        // largest shaders created, about 1 GB for these on an 8 GB card, whether they ever run or not.
        void preparePathTracerPipeline();
        bool isPathTracingWanted() const { return m_pathTracingEnabled || m_debugMode == 18 || m_debugMode == 19; }
        // `rays`: with ray tracing in it, or the version without (which never has the voxel world's boxes).
        nri::Pipeline buildCustomLitDeferredPipeline(bool forceCompile, bool rays, bool voxels); // (any thread; throws when it does not compile)
        // `withGraphs`: its mesh stage with the material graphs too (a graph's World Position Offset: CustomLitShaders::ForwardMeshSourcePath).
        static nri::PipelineDesc customLitDeferredDesc(bool forceCompile, bool rays, bool voxels);
        static nri::PipelineDesc customLitForwardDesc(bool forceCompile, bool withGraphs, const char* fragEntry, bool rays, bool voxels);
        // `voxels` (all four): with the voxel world's boxes in their rays.
        nri::Pipeline buildCustomLitForwardPipeline(bool forceCompile, bool withGraphs, const char* fragEntry, bool rays, bool voxels);
        // The ray tracing passes with the material graphs' Opacity Mask in their alpha tests (material graph step 4c part 2): `wanted`
        // while a graph connects Opacity Mask and the variants are ready; their pipelines are created again whenever it or the graphs'
        // masks (MaterialGraphMasks.slang) changed. Main thread, waits for them (a graph build hands them over ready instead:
        // CustomLitBuild::RayPipelines).
        void updateRayTracingGraphMasks(bool wanted);
        // The passes whose shaders alpha test ray hits: each in its graph variant (CustomLitShaders::RayTracingMaskVariants) or not.
        enum class RayTracingPass : uint8_t
        {
            ShadowMask, DeferredLighting, RTAO, Reflection, ScreenProbeTrace, DDGIRadiance, ReSTIRDIFinalShading, ReSTIRGIInitial,
            ReSTIRPTInitial, ReSTIRPTTemporal, PathTracer, PathTracerCompute,
            // Their shaders trace too, without an alpha test a graph changes: in their voxel version or not.
            ReSTIRGISpatial, EditorRaycast, VolumetricFogLight, Particles, TransparentLit, VoxelForward, VoxelForwardNear, Count
        };
        using RayTracingPassPipelines = std::array<nri::Pipeline, static_cast<size_t>(RayTracingPass::Count)>;
        static bool hasGraphVariant(RayTracingPass pass) { return pass < RayTracingPass::ReSTIRGISpatial; }
        // Its pipeline's description, with the graph variant of its shaders when `graphMasks` and their voxel version when `voxels` (the
        // create functions and the builds share it).
        static nri::PipelineDesc rayTracingPassDesc(RayTracingPass pass, bool graphMasks, bool voxels, bool forceCompile);
        // The passes that light with rays or without (DeferredLighting, VolumetricFogLight, Particles, TransparentLit, VoxelForward[Near]):
        // the same pass from the shaders without a ray query (assets/shaders/...Raster.slang) -- a shader with one anywhere in it needs a
        // graphics card with ray tracing, whether the query runs or not.
        static nri::PipelineDesc rasterPassDesc(RayTracingPass pass, bool forceCompile);
        nri::Pipeline& rayTracingPassPipeline(RayTracingPass pass);
        void createRayTracingPass(RayTracingPass pass, bool forceCompile); // its pipeline (nothing while ray tracing is not prepared)
        // A pipeline only ray tracing needs whose shader traces nothing itself (resampling, blending, denoiser guides).
        nri::Pipeline createRayTracingHelper(nri::PipelineDesc desc);
        void createRayTracingHelpers();
        void createEmissiveGridPipelines();
        // Ray tracing switched on in a program that started without it: everything it needs is built on worker threads, the picture stays as
        // it is until then. Main thread, once a frame while it is wanted.
        void prepareRayTracing();
        // What is asked for (m_rayTracingWanted, m_pathTracingWanted, m_debugModeWanted) into what the frames do.
        void applyRayTracingState();
        void createDenoiser(); // NRD at the render size (once ray tracing is prepared)
        // All of them built and ready to bind (in parallel; any thread; throws when one does not build): those with a graph variant, and
        // with `all` the others too (they change with the voxel version only).
        RayTracingPassPipelines buildRayTracingPassPipelines(bool graphMasks, bool voxels, bool all, bool voxelWorld = false);
        // Swapped in (main thread): what the GPU may still run waited for, the path tracer's shader table baked for its new pipeline.
        void installRayTracingPassPipelines(RayTracingPassPipelines pipelines, bool graphMasks, uint64_t masksHash);
        // The voxel world in the ray tracing scene (VX11): every pass that traces runs its voxel version while the scene has voxel boxes and
        // its plain one otherwise. Each frame: a change built on worker threads and swapped in whole when it is done; until then the boxes
        // are not in the TLAS.
        void updateVoxelRayVariants();
        bool wantVoxelRays() const;
        void bakePathTracerShaderTable();
        // The hash of what the ray tracing variants compile from (MaterialGraphMasks.slang, MaterialGraphSurfaces.slang).
        uint64_t rayTracingGraphsHash() const;
        void startCustomLitBuild(const std::vector<CustomLitSource>& sources, const std::vector<ProjectMaterialGraph>& graphs);
        // The G-buffer resolve compiled with the material graphs (CustomLitShaders::GBufferSourcePath; any thread; throws when it does
        // not compile).
        nri::Pipeline buildMaterialGraphGBufferPipeline(bool forceCompile, bool writeVelocity, bool virtualTextures);
        nri::Pipeline buildMaterialGraphMipFeedbackPipeline(bool forceCompile);
        // The visibility buffer's and the shadow maps' Masked pipelines with the graphs' Opacity Mask and World Position Offset
        // (CustomLitShaders::VisibilitySourcePath).
        nri::Pipeline buildMaterialGraphVisibilityPipeline(bool forceCompile, bool shadowDepth);
        // The editor's stable entity IDs / depth (`selection` false) or selection mask with the graphs' Opacity Mask.
        nri::Pipeline buildMaterialGraphEditorPipeline(bool selection);
        // The ray tracing scene's World Position Offset (CustomLitShaders::RayTracingOffsetSourcePath; any thread; throws when it does not
        // compile).
        nri::Pipeline buildMaterialGraphRayTracingOffsetPipeline(bool forceCompile);
        void pollCustomLitBuild();    // main thread, each frame: a finished build's pipelines swapped in
        void waitForCustomLitBuild();
        // Whether the forward shader traces rays this frame (shadows, refraction).
        bool forwardTracesRays() const
        {
            return (uniformData.enableRTShadows != 0 || (m_rtRefractionEnabled && m_rayTracingEnabled)) && uniformData.tlasDeviceAddress != 0;
        }
        // Whether a light of this frame is a rect or disc light: only then are the variants with their shading used.
        bool frameHasAreaLights() const
        {
            return std::any_of(m_lightBufferObjects.begin(), m_lightBufferObjects.end(), [](const shaderio::LightData& light) { return light.position.w >= 2.5f; });
        }
        // Whether this frame's shadows of the sun and the lights are rays (the particles', the fog's).
        bool shadowsTraceRays() const { return uniformData.enableRTShadows != 0 && uniformData.tlasDeviceAddress != 0; }
        // The version with rays while the frame traces (`traces`) and it is there, else the one without. (`traces` first: while ray tracing is
        // being prepared on another thread, the traced pipelines are that thread's.)
        static const nri::Pipeline& tracedOr(bool traces, const nri::Pipeline& traced, const nri::Pipeline& raster)
        {
            return traces && traced ? traced : raster;
        }
        const nri::Pipeline& particlePipeline() const { return tracedOr(shadowsTraceRays(), m_particleTracedPipeline, m_particlePipeline); }
        const nri::Pipeline& voxelForwardPipeline(bool nearBricks) const
        {
            return nearBricks ? tracedOr(forwardTracesRays(), m_voxelForwardNearTracedPipeline, m_voxelForwardNearPipeline)
                              : tracedOr(forwardTracesRays(), m_voxelForwardTracedPipeline, m_voxelForwardPipeline);
        }
        // The forward shader for lit surfaces: its Custom Lit variant while the project has Material Shaders (it shades every other
        // material as the plain one does), else the plain one.
        const nri::Pipeline* forwardLitPipeline() const
        {
            if (forwardTracesRays())
            {
                if (m_transparentLitCustomTracedPipeline)
                    return &m_transparentLitCustomTracedPipeline;
                if (m_transparentLitTracedPipeline && !m_transparentLitCustomPipeline)
                    return &m_transparentLitTracedPipeline;
            }
            const bool fastPath = !m_virtualTextures.HasRegisteredTextures();
            const bool needsAreaLights = frameHasAreaLights();
            const bool needsSceneGI = uniformData.screenGITextureIndex != 0xFFFFFFFF || uniformData.enableDDGI != 0;
            const bool needsLocalShadows = uniformData.localShadowsReference != 0 && uniformData.localShadowLightViewsReference != 0;
            const bool needsExtendedShading = m_gpuScene.GetExtendedShadingMaterialCount() > 0;
            const bool rasterLean = fastPath && !needsSceneGI && !needsLocalShadows && !needsAreaLights && !needsExtendedShading;
            if (m_transparentLitCustomPipeline)
            {
                if (rasterLean && m_transparentLitCustomRasterLeanPipeline)
                    return &m_transparentLitCustomRasterLeanPipeline;
                return (fastPath && m_transparentLitCustomNoRTPipeline) ? &m_transparentLitCustomNoRTPipeline : &m_transparentLitCustomPipeline;
            }
            if (m_transparentLitPipeline)
            {
                if (rasterLean && m_transparentLitRasterLeanPipeline)
                    return &m_transparentLitRasterLeanPipeline;
                return (fastPath && m_transparentLitNoRTPipeline) ? &m_transparentLitNoRTPipeline : &m_transparentLitPipeline;
            }
            return nullptr;
        }
        // The Masked buckets' visibility / shadow depth pipeline: the material graph variant (a graph's Opacity Mask; World Position Offset,
        // whose materials the GPU scene puts in these buckets) while a material has a graph and it is built, else the plain one.
        const nri::Pipeline* visibilityMaskPipeline() const
        {
            return (m_visibilityGraphPipeline && m_gpuScene.GetGraphMaterialCount() > 0) ? &m_visibilityGraphPipeline : (m_visibilityPipeline ? &m_visibilityPipeline : nullptr);
        }
        const nri::Pipeline* stableEntityDepthPipeline() const
        {
            return (m_stableEntityDepthGraphPipeline && m_gpuScene.GetGraphMaterialCount() > 0) ? &m_stableEntityDepthGraphPipeline
                                                                                                 : (m_stableEntityDepthPipeline ? &m_stableEntityDepthPipeline : nullptr);
        }
        const nri::Pipeline* selectionMaskPipeline() const
        {
            return (m_selectionMaskGraphPipeline && m_gpuScene.GetGraphMaterialCount() > 0) ? &m_selectionMaskGraphPipeline : (m_selectionMaskPipeline ? &m_selectionMaskPipeline : nullptr);
        }
        const nri::Pipeline* shadowDepthMaskPipeline() const
        {
            return (m_shadowDepthMaskGraphPipeline && m_gpuScene.GetGraphMaterialCount() > 0) ? &m_shadowDepthMaskGraphPipeline
                                                                                              : (m_shadowDepthMaskPipeline ? &m_shadowDepthMaskPipeline : nullptr);
        }
        void addSceneOutlinePass();
        // Reflection probes: the probe table of this frame and at most one probe's capture (six faces, assembled, prefiltered); after
        // Compile the capture faces' uniforms.
        void createReflectionProbePipelines(bool forceCompile = false);
        void addReflectionProbePasses();
        void updateReflectionProbeUniforms();
        // The irradiance volume: its table, a few probes' captures (one culling for all, one raster pass into a face atlas) and their
        // spherical harmonics; after Compile the capture faces' uniforms.
        void createIrradianceVolumePipelines(bool forceCompile = false);
        void addIrradianceVolumePasses();
        void updateIrradianceVolumeUniforms();
        void updateLocalShadowUniforms();
        // After Compile: the cascades' bindless slots into GpuShadowCascades, each cascade's copy of the frame's uniforms.
        void updateShadowMapUniforms();
        void addRTReflectionPasses();
        // Decides whether DDGI runs and declares its atlases up front: RT reflections and forward shading, which come
        // earlier in the frame, sample them too.
        void prepareDDGIFrame(FrameGraphResources& resources);
        // Once per frame: where the probe volume is (camera-following or fixed) and how far it scrolled, into the uniforms.
        void updateDDGIVolume();
        void addDDGIPasses();
        // Screen-probe GI (diffuse GI mode 3): placement, trace, convolution, spatial filter, per-pixel integration.
        void addScreenProbeGIPasses();
        // A lower ray tracing resolution (m_rtSubsample): the size the reduced RT passes render at, a target of that size, and the
        // pass bringing such a result back to the render resolution (RTUpsample.slang; mode 1: best match only).
        nri::Extent2D reducedRTExtent() const;
        RGTexture createReducedRTTarget(const char* name, nri::ImageFormat format);
        void addRTUpsamplePass(const char* name, RGTexture source, RGTexture target, nri::Pipeline* pipeline, uint32_t mode);
        void addLightPresamplingPasses();
        // RTXDI light sampling over this frame's presampled lights (RTXDILightSampling.slang), for ReSTIR DI and GI.
        shaderio::RTXDILightSamplingParams lightSamplingParams(const RGPassContext& context, RGBuffer risBuffer) const;
        void addReSTIRGIPasses();
        void addPreviousFrameCopyPass();
        void addReSTIRDIPasses();
        void addReSTIRPTPasses();
        void addPathTracerPasses();
        void addEmissiveLightGridPass();
        void addDeferredLightingPass();
        void addForward3DPass();
        void addParticlePass();
        // The order-independent transparency targets of this frame (created on first use; the first writer clears them), and
        // their resolve over the HDR scene once everything transparent is in them.
        void ensureOITTargets();
        // The lit scene so far with blur mips (resources.RefractionSource), for glass to refract: the HDR scene at the render
        // resolution, or (`source`, `extent`) the upscaled image the transparent surfaces are drawn over after DLSS-RR.
        void addRefractionSourcePasses();
        void addRefractionSourcePasses(RGTexture source, nri::Extent2D extent);
        // Under DLSS Ray Reconstruction: the transparent surfaces over its output at display resolution, without the jitter. Drawn into
        // its input they reached RR as part of the surface behind them -- RR moved a window's reflection with the room behind it
        // (it trailed after the camera) and took the glass's own shading for noise to filter.
        // What a pass drawing forward surfaces over the scene reads and targets (after its own color target): entity IDs, depth,
        // fog, and for lit surfaces the GI, AO and TLAS they sample.
        void declareForwardInputs(RGBuilder& builder, bool lit);
        // How far this frame's jitter moves a point on screen, in uv (y down): from the jittered and the plain projection.
        glm::vec2 jitterScreenOffsetUv() const;
        // Screen-probe GI's last frame (its history reprojection): the jittered projection and view it was drawn with, its jitter.
        glm::mat4 m_screenProbePrevProj{ 1.0f };
        glm::mat4 m_screenProbePrevView{ 1.0f };
        glm::vec2 m_screenProbePrevJitterUv{ 0.0f };
        glm::vec4 m_screenProbePrevCameraPos{ 0.0f }; // last frame's camera (UniformBufferObject::screenGIPreviousCameraPos)
        bool m_screenProbePrevMatricesValid = false;
        // Whether the transparent buckets have draws this frame.
        bool hasTransparentDraws() const;
        void addOITCompositePass();
        // AVBOIT's transmittance volume before the transparent surfaces are shaded (Passes/AVBOITPasses.cpp): the transparent meshes
        // (`meshes`: their draws are in this frame) and the alpha-blended particles, once per frame (the first OIT pass asks).
        void addAVBOITPasses(bool meshes);
        // Raster glass's screen-space reflections (SSRCommon.slang): a copy of the opaque depth the transparent passes read while they
        // draw into it, and the SSR settings in the uniforms -- with the refraction source (what the rays hit), where SSR stands in for
        // the RT reflections.
        void addTransparentSceneDepthCopy();
        void addTransparentReflectionInputs();
        void createAVBOITPipelines(bool forceCompile = false);
        void declareAVBOITPrepassInputs(RGBuilder& builder);
        // Lit transparent draws whose material transmits (glass) in this frame's draw list.
        bool hasTransmissiveDraws() const;
        // The skybox push constants of the sun's disc (procedural sky), without the uniforms and cubemap.
        shaderio::PushConstantSkybox makeSkyboxSunPush() const;
        void addDLSSPass();
        void addTAAPass();
        void addEntityDepthBlitPass();
        // The blit's replacement in the editor while the camera is jittered (setStableEditorDepth).
        void addStableEntityDepthPass();
        void addPostProcessPass();
        void addWorldUIPasses();
        void addEditorProxyPass();
        void add2DBackgroundPass();
        bool drawsOnly2D() const;
        // The background colour as a sky (3D content in front of it, or other views).
        shaderio::PushConstantSkybox makeBackground2DPush(uint32_t autoExposureSlot, bool unlit) const;
        void addLight2DShadowPass();
        void addOverlay2DPass();
        void addGameUIPass();
        void addUIScreenEffectPasses(RGTexture layer, RGTexture scene, const UIScreenEffect& effect, const NoxUI::UIDrawList& drawn);
        // Editor: the selected instances drawn again without camera jitter into a display-resolution mask the outline reads.
        void addSelectionMaskPass();
        void addOutlinePass();
        void addPresentPass();
        void addPickReadbackPass();
        void addTextureReadbackPasses();
        void addTextureInspection();
        // After Compile: writes the bindless slots of graph-owned textures into the uniforms uploaded for this frame.
        void resolveFrameUniforms();
        // Indirect meshlet draws of a view's visible instances, per bucket with the GPU-written draw count. Each pass keeps
        // its own cursor: passes may record in parallel.
        bool isNRDInitialized() const { return static_cast<bool>(m_denoiser); }
        // NRD's common settings for this frame (camera, motion vector scale, denoising range in the project's units); false without NRD.
        bool beginNRDFrame(glm::vec2 mvScale, uint32_t frameIdx, bool resetHistory);
        bool evaluateNRDShadows(nri::CommandBuffer& cmd, NriTexture inPenumbra, NriTexture inMV, NriTexture inNormalRough,
                                NriTexture inViewZ, NriTexture outShadow, const float lightDir[3], glm::vec2 mvScale,
                                uint32_t frameIdx, bool resetHistory);
        bool evaluateNRDReflections(nri::CommandBuffer& cmd, NRDReflectionDenoiser mode, NriTexture inSpec, NriTexture inMV,
                                    NriTexture inNormalRough, NriTexture inViewZ, NriTexture outSpec, glm::vec2 mvScale,
                                    uint32_t frameIdx, bool resetHistory);
        bool evaluateNRDDiffuseGI(nri::CommandBuffer& cmd, NRDDiffuseDenoiser mode, NriTexture inDiff, NriTexture inMV,
                                  NriTexture inNormalRough, NriTexture inViewZ, NriTexture outDiff, glm::vec2 mvScale,
                                  uint32_t frameIdx, bool resetHistory);
        bool evaluateNRDDiffuseSpecular(nri::CommandBuffer& cmd, NRDDiffuseDenoiser mode, NriTexture inDiff, NriTexture inSpec,
                                        NriTexture inMV, NriTexture inNormalRough, NriTexture inViewZ, NriTexture outDiff,
                                        NriTexture outSpec, glm::vec2 mvScale, uint32_t frameIdx, bool resetHistory);

        struct MeshletDrawCursor
        {
            shaderio::PushConstantMeshlets references{};
            NriBuffer commands = nullptr;
            NriBuffer counts = nullptr;
            const nri::Pipeline* boundPipeline = nullptr;
            bool late = false; // phase 2 draws its candidates with their own commands (empty while still occluded)
            uint32_t taskFlags = 0; // shaderio::MESHLET_* for PushConstantMeshlets::meshletCulling
        };
        MeshletDrawCursor beginMeshletDraws(const RGPassContext& context, const ViewDrawResources& draws, bool late = false) const;
        void drawMeshletBucket(nri::CommandBuffer& cmd, MeshletDrawCursor& cursor, RenderBucket bucket, const nri::Pipeline& pipeline, nri::CullMode cullMode, bool depthWrite, bool blendEnable) const;
        // The transparent buckets (both culling phases), blended over the HDR scene; the cursor carries the SSAO and refraction slots.
        // With `oit` into the order-independent transparency targets instead (accumulation, revealage, entity IDs).
        // How drawForwardTransparent blends: over what is drawn (back to front, premultiplied); the glass's two passes over the
        // scene, multiplied (what it lets through) and added (its own light), lit surfaces only.
        enum class TransparentBlend { Over, GlassMultiply, GlassAdd };
        void drawForwardTransparent(nri::CommandBuffer& cmd, const RGPassContext& context, const ViewDrawResources& draws, MeshletDrawCursor& cursor,
                                    bool oit = false, TransparentBlend blend = TransparentBlend::Over) const;
        // Draw list entries of a bucket (its visible instances are at most that many).
        uint32_t getBucketEntryCount(RenderBucket bucket) const
        {
            const size_t index = static_cast<size_t>(bucket);
            return m_drawBucketStarts[index + 1] - m_drawBucketStarts[index];
        }
        void updateEntityIDBuffer(uint32_t currentImage);
        void updateUniformBuffer(uint32_t currentImage);
        // This frame's draw list, culling view and GPU scene uploads (staged for the GPU Scene Update pass).
        void updateGpuScene(uint32_t currentImage);
        void updateSkinningLayout(uint32_t currentImage);
        void updateAnimatedBLAS(uint32_t currentImage);
        void updateDrawListBuffers(uint32_t currentImage);
        // Releases whose wait has passed; a mesh returns its ranges to the streams, the others die with their entry.
        void processDeferredReleases();
        std::vector<char> readFile(const std::string& filename);
        // Sub-allocates from a geometry stream, copying the stream into a larger buffer first when it no longer fits.
        GeometryRange allocateGeometry(GeometryArena& stream, uint32_t count);
        // A stream that grew (only without sparse buffers): its content copied into the larger buffer, the old one released later.
        void handleStreamGrowth(GeometryArena& stream, nri::Buffer grownFrom);
        void createLightBuffer(uint64_t bufferSize);
        void updateLightBuffer(uint32_t currentImage);
        void sampleMemoryStats();
        static inline bool s_reserveMemory = false;
        uint32_t m_framesWithoutLoads = 0;
        // What each category holds of the device budget, from the systems that own the memory (§5.8.3).
        void updateMemoryBudget();

    private:
        inline static Renderer* s_Instance = nullptr;
        std::unique_ptr<Renderer2D> m_renderer2D;
        std::shared_ptr<Nox::Window> m_window;
        std::function<void()> m_onWindowShown;
        nri::Device m_device{};
        // Profiling (NOX_PROFILING_ENABLED): timestamp queries for the frame command buffer.
        nri::GpuProfiler m_gpuProfiler{};
        // Sampled a few times a second in every build: the memory budget (texture streaming pool) and the stats.
        std::vector<nri::MemoryHeapStats> m_memoryHeapStats;
        std::chrono::steady_clock::time_point m_lastMemoryStatsSample{};
        nri::Swapchain m_swapChain{};
        nri::Extent2D m_swapChainExtent{640, 480};
        nri::Extent2D m_viewportSize{640, 480};
        // Resolution the pre-DLSS 3D pipeline (visibility, G-buffer, lighting) actually renders at.
        // Equal to the output size unless a DLSS mode other than Off/DLAA is active, in which case
        // it's whatever slDLSSGetOptimalSettings recommends for that mode - see applyRenderResolution().
        nri::Extent2D m_renderSize{640, 480};
        bool m_vSync = false;
        double m_acquireWait = 0.0;
        bool m_isEditor = false;

        Utils::NOXWatcher m_fileWatcher;
        std::mutex m_reloadMutex;
        std::unordered_map<std::string, std::function<void()>> m_pendingReloads;
        nri::ShaderCompiler m_shaderCompiler{};
        nri::Pipeline m_unlitPipeline{};
        nri::Pipeline m_transparentLitPipeline{};       // (without rays, as every one not named Traced)
        nri::Pipeline m_transparentLitTracedPipeline{}; // ray traced shadows, reflections and refraction
        nri::Pipeline m_transparentLitNoRTPipeline{};
        nri::Pipeline m_transparentLitRasterLeanPipeline{};
        // The same fragments into the order-independent transparency targets (accumulation, revealage, entity IDs).
        nri::Pipeline m_unlitOITPipeline{};
        nri::Pipeline m_transparentLitOITPipeline{};
        nri::Pipeline m_oitCompositePipeline{};
        nri::Pipeline m_presentPipeline{};
        nri::Pipeline m_computePipeline{};

        // Visability
        nri::Pipeline m_visibilityPipeline{};
        nri::Pipeline m_computeSkinningPipeline{};
        // G-Buffer
        GBufferResolvePipelines m_gbufferPipelines;
        // PBR
        nri::Pipeline m_deferredLightingTracedPipeline{}; // a frame with ray traced shadows of the other lights
        nri::Pipeline m_deferredLightingNoRTPipeline{};
        nri::Pipeline m_deferredLightingRasterLeanPipeline{};
        nri::Pipeline m_deferredLightingRasterPlainPipeline{};    // without rays: the pixels of the plain model ...
        nri::Pipeline m_deferredLightingRasterPlainNoAreaPipeline{}; // .. the same while the frame has no rect or disc light ..
        nri::Pipeline m_deferredLightingShadowedPlainPipeline{}, m_deferredLightingShadowedPlainNoAreaPipeline{}, m_deferredLightingShadowedExtendedPipeline{}; // the three with the shadows of addLampShadowPasses
        nri::Pipeline m_deferredLightingShadowedIndoorPipeline{}, m_deferredLightingShadowedIndoorNoAreaPipeline{}; // the plain ones for a frame without water, clouds, sky haze, voxel world, ray traced inputs
        // Variable Rate Lighting: LightingRate.slang's two, and the compute versions of the plain variants above (made when it is first on).
        nri::Pipeline m_lightingRateClearPipeline{}, m_lightingRateSortPipeline{};
        std::array<nri::Pipeline, 6> m_variableRateLightingPipelines{}; // (raster, shadowed, indoor) x (with, without area lights)
        nri::Pipeline m_deferredLightingRasterExtendedPipeline{}; // ... then the ones with lobes, toon, subsurface
        // SSAO: mutually exclusive with a future RTAO (both would only ever feed the same occlusion slot -- see
        // PushConstantSSAO's comment in shaderIO.h), so this is a plain toggle, not an enum with only one real member.
        nri::Pipeline m_ssaoPipeline{};
        nri::Pipeline m_ssaoBlurPipeline{};
        nri::Pipeline m_rtaoPipeline{};
        nri::Buffer m_ssaoKernelBuffer; // shared: both SSAO and RTAO sample the same hemisphere kernel
        bool m_ssaoEnabled = true;
        bool m_rtaoEnabled = false;
        int m_ssaoKernelSize = 16;
        static constexpr int RTAORaysPerPixel = 4;
        // Renderer is constructed before Project::Load sets WorldUnits. Keep
        // physical lengths in meters and convert when filling each frame's data.
        float m_ssaoRadiusMeters = 0.5f;
        float m_ssaoBiasMeters = 0.025f;
        float m_ssaoPower = 1.5f;
        nri::Pipeline m_gtaoPipeline;
        SSAOMethod m_ssaoMethod = SSAOMethod::Classic;
        uint32_t m_gtaoSlices = 2;
        uint32_t m_gtaoSteps = 4;
        // Post Process
        nri::Pipeline m_postProcessPipeline{};
        nri::Pipeline m_previewResolvePipeline{}; // ExtraViewSupersample: the 2 x 2 average into the view's image (PostProcess.slang)
        nri::Pipeline m_autoExposureBuildPipeline;
        nri::Pipeline m_autoExposureMeterPipeline;
        nri::Pipeline m_autoExposureAdaptPipeline;
        std::chrono::steady_clock::time_point m_autoExposureLastTime{};
        uint64_t m_autoExposureLastFrame = 0;
        // ColorPyramid.slang: the refraction source of glass (copy, downsample).
        nri::Pipeline m_colorPyramidCopyPipeline;
        // Particles (SubmitParticles): this frame's, uploaded into a host-visible buffer per frame in flight.
        struct ParticleBatch
        {
            ParticleBatchSettings Settings;
            uint32_t First = 0;
            uint32_t Count = 0;
            float Distance = 0.0f; // of its center from the camera: emitters draw far to near
            // Non-null for GPU-simulated VFX emitters (step V1): drawn via nri::drawMeshTasksIndirect.
            uint64_t GpuRenderParticlesRef = 0;
            uint64_t GpuCountersRef = 0;
            const nri::Buffer* GpuIndirectBuffer = nullptr;
        };
        struct GpuVfxPool
        {
            uint32_t Capacity = 0;
            uint32_t PingPong = 0;
            uint64_t LastUsedFrame = 0;
            bool Initialized = false;
            nri::Buffer Particles;
            nri::Buffer RenderParticles;
            nri::Buffer DeadList;
            nri::Buffer AliveLists[2];
            nri::Buffer Counters;
            nri::Buffer IndirectArgs;
            std::vector<nri::Buffer> ParamsBuffers;
            std::vector<void*> ParamsMapped;
        };
        struct GpuVfxSubmission
        {
            uint64_t EntityId = 0;
            int32_t SceneEntityHandle = -1;
            ParticleBatchSettings Settings;
            shaderio::GpuVfxEmitterParams Params{};
            bool Restart = false;
            VfxMeshParticleOptions MeshOptions;
        };
        std::unordered_map<uint64_t, std::unique_ptr<GpuVfxPool>> m_gpuVfxPools;
        std::vector<GpuVfxSubmission> m_gpuVfxSubmissions;
        nri::Pipeline m_vfxInitPipeline;
        nri::Pipeline m_vfxSpawnPipeline;
        nri::Pipeline m_vfxUpdatePipeline;
        nri::Pipeline m_vfxFinalizePipeline;
        uint64_t m_vfxFrameCounter = 0;

        // VFX Ribbons / Trails / Beams & Projected Decals (step V3a)
        struct VfxRibbonBatch
        {
            VfxRibbonSettings Settings;
            uint32_t FirstNode = 0;
            uint32_t NodeCount = 0;
        };
        std::vector<shaderio::GpuVfxRibbonNode> m_vfxRibbonNodes;
        std::vector<VfxRibbonBatch> m_vfxRibbonBatches;
        std::vector<nri::Buffer> m_vfxRibbonBuffers;
        std::vector<void*> m_vfxRibbonBuffersMapped;
        uint64_t m_vfxRibbonBufferCapacity = 0;
        nri::Pipeline m_vfxRibbonPipeline;

        std::vector<shaderio::GpuVfxDecal> m_vfxDecals;
        std::vector<nri::Buffer> m_vfxDecalBuffers;
        std::vector<void*> m_vfxDecalBuffersMapped;
        uint64_t m_vfxDecalBufferCapacity = 0;
        nri::Pipeline m_vfxDecalPipeline;

        // GPU Mesh Particles & Screen-Space Distortion (step V3b)
        struct GpuVfxMeshBatch
        {
            ParticleBatchSettings Settings;
            VfxMeshParticleOptions MeshOptions;
            uint64_t ParticlesRef = 0;
            uint64_t RenderParticlesRef = 0;
            uint64_t AliveListRef = 0;
            uint64_t CountersRef = 0;
            const nri::Buffer* IndirectBuffer = nullptr;
        };
        std::vector<GpuVfxMeshBatch> m_vfxMeshBatches;
        nri::Pipeline m_vfxMeshParticlePipeline;

        std::vector<shaderio::GpuVfxDistortion> m_vfxDistortions;
        std::vector<nri::Buffer> m_vfxDistortionBuffers;
        std::vector<void*> m_vfxDistortionBuffersMapped;
        uint64_t m_vfxDistortionBufferCapacity = 0;
        nri::Pipeline m_vfxDistortionPipeline;

        // Heterogeneous Volumes (step N2 — hardware Texture3D + async frame prefetch)
        struct GpuVolumeTexSlot
        {
            Ref<Texture2D> VolumeTex; // Hardware Texture3D (R16G16_SFLOAT: r=density, g=max(temp,flame))
            nri::Buffer Staging;      // Host-mapped upload staging buffer (NRI_BUFFER_USAGE_UNIFORM)
            void* Mapped = nullptr;
            uint64_t StagingCapacity = 0;
            uint32_t Width = 0;
            uint32_t Height = 0;
            uint32_t Depth = 0;
        };
        struct PrefetchedVolumeFrame
        {
            uint32_t FrameIndex = ~0u;
            uint32_t DimX = 0;
            uint32_t DimY = 0;
            uint32_t DimZ = 0;
            uint32_t Flags = 0;
            std::vector<uint16_t> PackedRG16F;
        };
        struct GpuVolumeStream
        {
            uint64_t AssetHandle = 0;
            uint64_t LastUsedFrame = 0;
            std::array<uint32_t, MAX_FRAMES_IN_FLIGHT> SlotFrame{};
            std::array<uint32_t, MAX_FRAMES_IN_FLIGHT> SlotDimX{};
            std::array<uint32_t, MAX_FRAMES_IN_FLIGHT> SlotDimY{};
            std::array<uint32_t, MAX_FRAMES_IN_FLIGHT> SlotDimZ{};
            std::array<uint32_t, MAX_FRAMES_IN_FLIGHT> SlotChannelFlags{};
            std::array<GpuVolumeTexSlot, MAX_FRAMES_IN_FLIGHT> Slots;
            std::future<PrefetchedVolumeFrame> PrefetchFuture;
            uint32_t PrefetchRequestedFrame = ~0u;
            PrefetchedVolumeFrame PrefetchReady;
            GpuVolumeStream() { SlotFrame.fill(~0u); }
            ~GpuVolumeStream()
            {
                if (PrefetchFuture.valid())
                    PrefetchFuture.wait();
            }
        };
        std::unordered_map<uint64_t, std::unique_ptr<GpuVolumeStream>> m_vfxVolumeStreams;
        std::vector<GpuVolumeSubmission> m_vfxVolumeSubmissions;
        std::vector<nri::Buffer> m_vfxVolumeBuffers;
        std::vector<void*> m_vfxVolumeBuffersMapped;
        uint64_t m_vfxVolumeBufferCapacity = 0;
        std::vector<shaderio::GpuLocalFogVolume> m_localFogVolumes;
        std::vector<nri::Buffer> m_localFogVolumeBuffers;
        std::vector<void*> m_localFogVolumeBuffersMapped;
        uint64_t m_localFogVolumeBufferCapacity = 0;

        nri::Pipeline m_vfxVolumePipeline;
        nri::Pipeline m_vfxVolumeCompositePipeline;

        void createVfxGraphicsPipelines(bool forceCompile = false);
        void addVfxDecalPass();
        void addVfxMeshParticlePass();
        void addVfxRibbonPass();
        void addHeterogeneousVolumePass();

        // The voxel world (Passes/VoxelPasses.cpp, Voxel.slang).
        struct VoxelGpuState
        {
            std::shared_ptr<const Voxel::VoxelSceneWorld> World; // resident (or still uploading)
            // Pool and palettes: an edit writes into spare room or ranges freed a few frames earlier (VX6; what a frame in flight reads
            // stays); the tables three times -- an
            // edit (VX5) writes them whole into a copy neither this frame nor the one in flight reads (its copies finish before the next
            // frame: it is drawn from then on, Pending), so the header switches copies a frame after the upload.
            nri::Buffer Pool, Palettes, Materials;
            // The materials as uploaded: the world's with the block textures' bindless slots filled in; re-uploaded when one finishes
            // loading (TexturesPending: some still load).
            std::vector<Voxel::Gpu::Material> MaterialData;
            bool TexturesPending = false;
            std::vector<Ref<Asset>> BlockTextures; // the textures whose slots MaterialData holds: kept loaded while it is uploaded
            std::vector<AssetHandle> WantedTextures; // every block texture asked for, loaded or still loading (CollectAssetReferences)
            std::array<nri::Buffer, 3> Chunks, BrickTable, Grid, SurfaceList, SkyLight;
            uint32_t Table = 0;                       // the copy this frame's header points at
            int32_t Pending = -1;                     // a copy uploaded this frame, drawn from the next
            uint64_t PendingFrame = 0;
            std::array<uint64_t, 3> ReadFrame{};      // the last frame each copy was drawn (+1: 0 never)
            std::array<uint32_t, 3> CopyChunks{}, CopySurface{}; // the chunk and surface brick counts each copy holds
            // Each copy's chunk grid (VX6: the grid moves and grows with streaming; a copy holds the grid it was uploaded with) and the
            // words its grid buffer has room for.
            std::array<glm::ivec3, 3> CopyGridMin{}, CopyGridSize{};
            std::array<uint64_t, 3> GridCapacity{};
            // What each copy holds of the world's small tables (VX6: streaming changes a few chunks nearly every frame -- a copy takes only
            // the slots changed since it was last written, VoxelSceneWorld::SlotWrites / SkyWrites; the grid and surface list whole when
            // they changed). CopyValid false: the copy is uploaded whole next time (never written, or filled chunk by chunk at the start).
            std::array<bool, 3> CopyValid{};
            std::array<uint64_t, 3> CopySlotSequence{}, CopyGridSequence{}, CopySurfaceSequence{};
            uint64_t WriteSequence = 0; // the world's GPU writes uploaded (VoxelSceneWorld::PoolWrites / PaletteWrites)
            uint64_t Generation = 0;   // the world's repack count these buffers were made for
            uint64_t EditRevision = 0; // its edits uploaded
            uint32_t PoolUploaded = 0, PaletteUploaded = 0; // words on the GPU
            uint32_t ResidentChunks = 0;
            bool Filled = false; // the first upload is done: chunks added since (streaming) come with the edits' uploads
            uint32_t ResidentSurface = 0;
            // The cull lists' length (render graph buffers, one per list and view): a capacity that changes rarely -- the graph's pool
            // reuses a buffer only of exactly the same size, and an endless world's surface count changes every frame (VX6: new buffers
            // every frame halved the frame rate and filled the pool). Grows with a quarter of headroom, shrinks below half.
            uint32_t ListEntries = 0;
            // The world's changed boxes (VoxelSceneWorld::ChangedBoxes) the pending copy holds: views that keep what they drew redraw
            // there from the frame it is drawn (PendingLost: the log no longer reached back -- everything counts as changed).
            std::vector<std::pair<glm::ivec3, glm::ivec3>> PendingBoxes;
            bool PendingLost = false;
            uint64_t Bytes = 0;
            uint64_t UploadedBytes = 0; // the last frame's
            // Chunk Meshes draw the world as meshes: nothing reads the bricks (pool, palettes, brick tables, surface list) -- only the sky
            // light (with the grid and the chunk records) for the darkening underground. Their uploads are skipped meanwhile (the user's
            // 1 m endless world: 16-18 ms frames uploading bricks no pass drew); true once one was: a switch away uploads everything again.
            bool BricksSkipped = false;
            // The surface bricks' bounds in world voxels (the automatic irradiance volume covers them; set with the world).
            glm::ivec3 SurfaceMinVoxel{ 0 };
            glm::ivec3 SurfaceMaxVoxel{ 0 };
            bool SurfaceBoundsValid = false;
        };
        VoxelWorldSubmission m_voxelSubmission;
        VoxelGpuState m_voxels;
        VoxelVisibility m_voxelVisibility = VoxelVisibility::BrickBoxes;
        // Counted when the drawn voxel world may differ anywhere (another world, a whole upload, Stop's write-back, a change log that no
        // longer reached back): part of voxelShadowRevision. Edits and streaming are not -- they add their boxes to m_frameChangedBounds.
        uint64_t m_voxelContentEpoch = 0;
        // This frame's voxel changes as render-space spheres (also in m_frameChangedBounds): the reflection probes check them.
        std::vector<glm::vec4> m_voxelFrameSpheres;
        VoxelVisibility m_voxelDrawMode = VoxelVisibility::BrickBoxes; // this frame's (Chunk Meshes chosen for a streamed world: Brick Boxes)
        VoxelChunkMeshStats m_voxelChunkMeshStats;
        float m_voxelUploadBudgetMB = 32.0f;
        float m_voxelLodDistanceVoxels = 640.0f;
        bool m_voxelShowLod = false;
        float m_voxelMeshLodDistanceVoxels = 192.0f;
        bool m_voxelRayTracing = true;
        bool m_voxelsInRayTracing = false;
        VoxelRayScene m_voxelRayScene; // the voxel world's boxes in the TLAS (while m_voxelBoxesTraced)
        bool m_voxelBoxesTraced = false;
        uint64_t m_voxelFillSequence = 0; // the world's slot writes when it was first uploaded (what a copy filled chunk by chunk holds)
        // The ray tracing passes' voxel versions (updateVoxelRayVariants).
        struct VoxelVariantBuild
        {
            struct Result
            {
                RayTracingPassPipelines Passes;
                nri::Pipeline CustomLit, TransparentLitCustom;
            };
            std::future<Result> Task;
            std::chrono::steady_clock::time_point Began;
            bool Voxels = false, GraphMasks = false;
            uint64_t GraphMasksHash = 0;
        };
        std::optional<VoxelVariantBuild> m_voxelVariantBuild;
        bool m_rayTracingVoxels = false;      // the passes run their voxel versions
        bool m_voxelVariantsFailed = false;   // they do not build: not tried again until a shader changes
        bool m_voxelsDrawn = false; // this frame records the voxel passes
        std::vector<nri::Buffer> m_voxelHeaderBuffers; // GpuVoxelWorld per frame slot (mapped)
        std::vector<void*> m_voxelHeaderMapped;
        std::vector<nri::Buffer> m_voxelCountsReadback; // VoxelCullCounts per frame slot, for the stats
        std::array<bool, MAX_FRAMES_IN_FLIGHT> m_voxelCountsPending{};
        shaderio::VoxelCullCounts m_voxelCounts{};
        nri::Pipeline m_voxelCullPipeline, m_voxelCullLatePipeline, m_voxelArgsPipeline;
        nri::Pipeline m_voxelBrickPipeline, m_voxelBrickNearPipeline;
        nri::Pipeline m_voxelRaysPipeline, m_voxelCompositePipeline;
        nri::Pipeline m_voxelShadowPipeline;     // the brick boxes into a shadow view (depth only, VX3)
        nri::Pipeline m_voxelShadowNearPipeline; // a local light's bricks around it (all faces, exact depth)
        nri::Pipeline m_voxelCapturePipeline;     // the irradiance volume's probe faces (albedo, emission + normal, depth)
        nri::Pipeline m_voxelCaptureNearPipeline; // a probe's bricks around its centre (all faces, exact depth)
        nri::Pipeline m_voxelStablePipeline;      // the editor's jitter-free entity IDs + depth (picking, outline, overlay depth)
        nri::Pipeline m_voxelStableNearPipeline;
        nri::Pipeline m_voxelMaskPipeline;        // the selection mask while the voxel world is selected
        nri::Pipeline m_voxelForwardPipeline;     // the forward views (extra viewports, reflection probe faces): lit as meshes are
        nri::Pipeline m_voxelForwardNearPipeline;
        nri::Pipeline m_voxelForwardTracedPipeline, m_voxelForwardNearTracedPipeline;
        nri::Pipeline m_voxelUnlitPipeline;       // an unlit extra view: the base colours
        nri::Pipeline m_voxelUnlitNearPipeline;
        // The surface bricks seen from points -- a local light's position, a probe's centre (VX3): per point, its culling (Voxel.slang
        // cullMain with useEye: the point's culling planes, no occlusion, the bricks around it in a near list) into its own lists, all
        // points in one pass (after one pass zeroing their counts), then drawn into the point's views by drawVoxelPointBricks.
        static constexpr uint32_t MaxVoxelPointViews = 16;
        struct VoxelPointView
        {
            const nri::Buffer* Uniforms = nullptr; // a view's uniforms (the culling's near-plane reach; the scene tables)
            const nri::Buffer* CullView = nullptr; // the point's culling planes (shaderio::CullView)
            glm::vec3 Eye{ 0.0f };                 // render space
            bool LodFade = false;                  // the camera's point: both brick mip levels in a fade band (VX6; PushConstantVoxelCull::lodFade)
        };
        struct VoxelPointLists
        {
            RGBuffer Counts, Early, Near, Late;
        };
        struct VoxelPointPassNames
        {
            const char* Clear;
            const char* Culling;
            const char* Counts;
            const char* Early;
            const char* Near;
            const char* Late;
        };
        using VoxelPointListArray = std::array<VoxelPointLists, MaxVoxelPointViews>;
        // `alsoClear` (optional): a buffer zeroed with the counts (the local lights' self-check results).
        VoxelPointListArray addVoxelPointCulling(const VoxelPointPassNames& names, std::span<const VoxelPointView> views, RGBuffer alsoClear = {},
                                                 uint64_t alsoClearBytes = 0);
        // In a raster pass: the reads its draws need (the counts as indirect arguments and as the shaders' list lengths, the lists).
        static void readVoxelPointLists(RGBuilder& builder, const VoxelPointLists& lists);
        // The point's near bricks (all faces, exact depth) then its early ones (faces towards it, conservative depth) into the bound view;
        // sets the state it relies on (cull mode none, depth writes on; depth bias is the caller's). shadowTexel / slopeBias: a shadow
        // view's slope bias (0 elsewhere).
        enum VoxelDrawOptions : uint32_t
        {
            VoxelDrawJitterFree = 1u, // the view's projection without the camera jitter (PushConstantVoxelBricks::jitterFree)
            VoxelDrawNoDepth = 2u,    // no depth test or write (a pass without a depth target: the selection mask)
            VoxelDrawLodFade = 4u,    // lists culled with LodFade: each pixel keeps one of a chunk's two levels (PushConstantVoxelBricks::lodFade)
        };
        void drawVoxelPointBricks(RGPassContext& context, const VoxelPointLists& lists, uint64_t matrixReference, const glm::vec3& eye, float shadowTexel,
                                  float slopeBias, const nri::Pipeline& nearPipeline, const nri::Pipeline& pipeline, uint32_t options = 0);
        // The surface bricks the camera sees (its frustum, the bricks around it in a near list, no occlusion), culled once a frame on
        // first use (the stable entity / depth pass, the selection mask); invalid lists when no voxel world is drawn.
        VoxelPointLists voxelCameraLists();
        uint64_t m_voxelCameraListsFrame = ~0ull;
        VoxelPointLists m_voxelCameraLists;
        std::array<nri::Buffer, MAX_FRAMES_IN_FLIGHT> m_voxelCameraCullViews;
        // The voxel shadow self-check (Passes/ShadowMapPasses.cpp): per shadowed light its culling counts (early / near bricks) and how many
        // sampled texels of its first atlas tile hold a caster, read back every frame and logged when they change from frame to frame,
        // next to the counts the CPU expects from the same world and light. Steady numbers mean the GPU drew the same shadow every frame.
        nri::Pipeline m_voxelCoveragePipeline;
        // Voxel World > Traced Occlusion's cache (shaderIO.h, GpuVoxelWorld::occlusionCacheReference) and its regions' versions: raised where
        // the drawn voxels change, copied into the frame slot's buffer when it is behind.
        nri::Buffer m_voxelOcclusionCache;
        std::vector<uint32_t> m_voxelOcclusionVersions;
        uint64_t m_voxelOcclusionChange = 1;
        std::vector<nri::Buffer> m_voxelOcclusionVersionBuffers;
        std::vector<void*> m_voxelOcclusionVersionMapped;
        std::array<uint64_t, MAX_FRAMES_IN_FLIGHT> m_voxelOcclusionCopied{};
        shaderio::GpuVoxelWorld m_voxelHeader{}; // this frame's header (the self-check's CPU side)
        std::vector<nri::Buffer> m_localVoxelCheckReadback; // per frame slot: VoxelCullCounts per light slot, then uint4 coverage per slot
        struct LocalVoxelCheckSlot
        {
            bool Pending = false;
            uint32_t Lights = 0;
            std::array<uint32_t, MaxLocalShadowLights> LightIndex{};
        };
        std::array<LocalVoxelCheckSlot, MAX_FRAMES_IN_FLIGHT> m_localVoxelCheckSlots{};
        struct LocalVoxelCheckWindow
        {
            uint32_t LightIndex = ~0u;
            uint32_t Frames = 0;
            uint32_t MinEarly = ~0u, MaxEarly = 0, MinNear = ~0u, MaxNear = 0;
            uint32_t MinTexels = ~0u, MaxTexels = 0, MinDepthSum = ~0u, MaxDepthSum = 0;
            uint32_t ExpectedEarly = 0, ExpectedNear = 0; // the CPU's, from the same world, light and views
            bool Expected = false;
        };
        std::array<LocalVoxelCheckWindow, MaxLocalShadowLights> m_localVoxelCheck{};
        std::chrono::steady_clock::time_point m_localVoxelCheckLogTime{};
        std::chrono::steady_clock::time_point m_localVoxelCheckStableTime{};
        std::string m_localVoxelCheckStableLine; // the last steady report (logged again only when it changes, or after 30 s)
        static constexpr uint32_t LocalVoxelCheckSamples = 256; // texels per side sampled in the tile
        void readLocalShadowVoxelCheck(uint32_t frameSlot);
        // The voxel world casts into the sun's shadow maps this frame (brick boxes; Chunk Meshes cast as meshes).
        bool voxelShadowsActive() const;
        // Which voxel world and how much of it a sun map would hold now (0: none): a cached map drawn with another value is stale.
        uint64_t voxelShadowRevision() const;
        uint64_t m_sunCascadeVoxelRevision = 0; // which voxel world and how much of it the cached cascades hold
        bool m_voxelPipelinesCreated = false;
        struct VoxelBenchmark
        {
            uint32_t Step = 0;    // 0 idle; 1 / 2: Brick Boxes warm-up / sampling; 3 / 4: Compute Rays; 5 / 6: Chunk Meshes
            uint32_t Frames = 0;  // frames in this step
            VoxelVisibility Before = VoxelVisibility::BrickBoxes;
            std::string Results[3];
            double Totals[3] = { 0.0, 0.0, 0.0 }; // the GPU frame
            double VoxelPasses[3] = { 0.0, 0.0, 0.0 };
            std::vector<std::pair<std::string, double>> Passes[3]; // every GPU pass's average (for the differences table)
            std::string Status;
        } m_voxelBenchmark;
        void advanceVoxelBenchmark();
        void createVoxelPipelines(bool forceCompile = false);
        // Before recording (after the GPU scene): the submitted world's uploads, this frame's GpuVoxelWorld, uniformData.voxelWorldReference.
        void updateVoxelWorld(uint32_t currentImage);
        void raiseVoxelOcclusionVersions(float reachVoxels); // where the pending copy's boxes changed the voxels (it is drawn from now on)
        void useVoxelOcclusionCache(shaderio::GpuVoxelWorld& header, uint32_t frameSlot);
        // The world's materials with their block textures' bindless slots (Renderer.cpp: the textures load in the background; pending:
        // some do not have a slot yet).
        static std::vector<Voxel::Gpu::Material> resolveVoxelBlockTextures(const Voxel::VoxelSceneWorld& world, bool& pending,
                                                                          std::vector<Ref<Asset>>& held, std::vector<AssetHandle>& wanted);
    public:
        // The assets the renderer uses that no scene component names (a voxel world's block textures, from the moment they are asked
        // for: a load that finishes is not swept before the renderer takes it). For the unused-asset sweep (EditorLayer, RuntimeLayer).
        void CollectAssetReferences(std::unordered_set<AssetHandle>& outHandles) const;
    private:
        void releaseVoxelWorld();
        void readVoxelCounts(uint32_t frameSlot);
        void addVoxelCullingPass();        // phase 1 + the early / near draw arguments (brick boxes)
        void addVoxelBrickPass(bool late); // the early + near lists, or the late list
        void addVoxelCullingLatePass();    // phase 2 (after the Hi-Z build)
        void addVoxelRayPasses();          // candidate (b): compute rays + their composite
        void addVfxDistortionPass();
        std::vector<shaderio::GpuParticle> m_particles;
        std::vector<ParticleBatch> m_particleBatches;
        std::vector<nri::Buffer> m_particleBuffers;
        std::vector<void*> m_particleBuffersMapped;
        uint64_t m_particleBufferCapacity = 0;
        nri::Pipeline m_particlePipeline;
        nri::Pipeline m_particleTracedPipeline; // lit particles with a shadow ray to the sun
        nri::Pipeline m_particleOITPipeline; // alpha-blended particles into the OIT targets
        // AVBOIT (Passes/AVBOITPasses.cpp): the prepasses' fragment stages (occupancy, splat) of the transparent lit / unlit meshes and
        // the particles, the depth warp and the integration; its buffers and volume (sized for the render size and slices).
        nri::Pipeline m_transparentLitAVBOITOccupancyPipeline;
        nri::Pipeline m_transparentLitAVBOITSplatPipeline;
        nri::Pipeline m_unlitAVBOITOccupancyPipeline;
        nri::Pipeline m_unlitAVBOITSplatPipeline;
        nri::Pipeline m_particleAVBOITOccupancyPipeline;
        nri::Pipeline m_particleAVBOITSplatPipeline;
        nri::Pipeline m_avboitLutPipeline;
        nri::Pipeline m_avboitIntegratePipeline;
        nri::Buffer m_avboitOccupancy;
        nri::Buffer m_avboitDepthWarp;
        nri::Buffer m_avboitExtinction;
        nri::Buffer m_avboitOverflow;
        Ref<Texture2D> m_avboitTransmittance;
        uint32_t m_avboitTransmittanceStorage = ~0u;
        glm::uvec3 m_avboitGrid{ 0 };
        OITMethod m_oitMethod = OITMethod::AVBOIT;
        uint32_t m_avboitSlices = 64;
        float m_avboitDistanceMeters = 500.0f;
        float m_avboitLinearMeters = 2.0f;
        nri::Pipeline m_particleMotionPipeline; // their motion into the velocity target (DLSS / TAA)
        nri::Pipeline m_colorPyramidDownsamplePipeline;
        bool m_refractionEnabled = true;
        bool m_oitEnabled = false;
        bool m_wireframeOverlay = false;
        uint32_t m_mainViewFlags = ExtraViewOutline;
        std::optional<glm::vec3> m_background2D; // this frame's (SetBackground2D)
        nri::Pipeline m_wireframePipeline;
        bool m_rtRefractionEnabled = true;
        // NRD
        nri::Pipeline m_shadowMaskPipeline{};
        // The sun's cascaded shadow maps (Passes/ShadowMapPasses.cpp): depth of opaque and of alpha-tested casters, the resolve into
        // the shadow mask; per frame slot and cascade a copy of the uniforms (the cascade's view) and its culling view, the
        // GpuShadowCascades buffer. m_shadowCascades / Views / Projections: this frame's, from addShadowMapPasses.
        nri::Pipeline m_shadowDepthPipeline;
        nri::Pipeline m_shadowDepthMaskPipeline;
        nri::Pipeline m_shadowMapResolvePipeline;
        nri::Pipeline m_shadowMapScrollPipeline;
        nri::Pipeline m_shadowTileClearPipeline; // empties a tile of the local lights' atlas
        std::array<std::array<nri::Buffer, shaderio::MaxShadowCascades>, MAX_FRAMES_IN_FLIGHT> m_shadowCascadeUniforms;
        std::array<std::array<void*, shaderio::MaxShadowCascades>, MAX_FRAMES_IN_FLIGHT> m_shadowCascadeUniformsMapped{};
        std::array<std::array<nri::Buffer, shaderio::MaxShadowCascades>, MAX_FRAMES_IN_FLIGHT> m_shadowCascadeCullViews;
        std::array<nri::Buffer, MAX_FRAMES_IN_FLIGHT> m_shadowCascadeBuffers;
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_shadowCascadeBuffersMapped{};
        shaderio::GpuShadowCascades m_shadowCascades{};
        std::array<glm::mat4, shaderio::MaxShadowCascades> m_shadowCascadeViews{};
        std::array<glm::mat4, shaderio::MaxShadowCascades> m_shadowCascadeProjections{};
        SunShadowMode m_sunShadowMode = SunShadowMode::RayTraced;
        uint32_t m_shadowMapResolution = 2048;
        uint32_t m_shadowCascadeCount = 4;
        float m_shadowDistanceMeters = 150.0f;
        float m_shadowCascadeExponent = 3.0f;
        float m_shadowCascadeBlend = 0.1f;
        uint32_t m_shadowFilter = shaderio::SHADOW_FILTER_PCSS;
        float m_shadowFilterTexels = 1.5f;
        float m_shadowMaxFilterTexels = 24.0f;
        float m_shadowDepthBias = 0.5f;
        float m_shadowNormalBias = 1.5f;
        float m_shadowSlopeBias = 2.0f;
        // Cached cascades: per cascade the view its map was drawn with, and whether something since needs it drawn again.
        struct SunCascadeCache
        {
            glm::mat4 View{ 1.0f };
            glm::mat4 Projection{ 1.0f };
            float TexelWorld = 0.0f;
            float DepthRange = 0.0f;
            uint64_t DrawnFrame = 0;
            bool Valid = false; // its map holds what View shows
            bool Dirty = true;  // drawn again when its turn comes
            bool WholeDirty = true; // ... with a new view or changed voxels (Dirty alone, with a voxel world: only its meshes)
            uint32_t Layer = 0;     // which of its two voxel maps holds them (the other: where it scrolls to)
            std::vector<glm::vec4> ChangedVoxels; // spheres (render space) changed since the voxels were drawn
        };
        std::array<SunCascadeCache, shaderio::MaxShadowCascades> m_sunCascadeCache{};
        uint64_t m_sunCascadeSettings = 0; // what the maps were drawn with (resolution, slope bias, count, ...)
        uint64_t m_sunCascadeFrame = 0;
        double m_sunCascadeAnchor = 0.0;    // along the sun (world): the middle of the voxel cascades' depth range
        glm::dvec3 m_sunCascadeOrigin{ 0.0 }; // the render origin their cached views are in
        uint64_t m_sunCascadePageEvents = 0; // geometry pages loaded + evicted when last checked
        bool m_shadowCascadeCaching = true;
        uint32_t m_shadowCascadesDrawn = 0;
        // This frame's changed regions of the drawn scene (GpuScene::TakeChangedBounds, in updateGpuScene): the first
        // m_frameChangedBoundsStatic changed, the rest are deformed instances.
        std::vector<glm::vec4> m_frameChangedBounds;
        uint32_t m_frameChangedBoundsStatic = 0;
        uint32_t m_frameChangedBoundsStill = 0; // the first ones that changed what stands still; the rest are things on the move
        SceneChange m_lastSceneChange;
        bool m_frameOriginMoved = false; // the render origin moved (every render-space position did)
        bool m_frameBoundsLost = true;   // more changed than was tracked: anything may have
        // The emissive light grid as last built (cached when nothing that feeds it changed: addEmissiveLightGridPass).
        glm::vec4 m_emissiveGridKey{ 0.0f }; // origin, total weight
        uint32_t m_emissiveGridTriangles = 0;
        bool m_emissiveGridValid = false;
        // Local lights' shadow maps: per frame slot a copy of the uniforms per view and a culling view per light, the GpuLocalShadows
        // and the per-light view table (grown with the light count); this frame's views, lights and their draws.
        struct LocalShadowLight
        {
            uint32_t LightIndex = 0;
            uint32_t FirstView = 0;
            uint32_t ViewCount = 0;
            uint32_t DrawnViews = 0; // bit per view: drawn this frame, the others still hold what they show
            uint32_t MovingViews = 0; // of them, the ones where only things on the move changed: the still layer, copied, and those over it
            std::array<glm::vec4, 6> MovedRects{}; // LocalShadowRecord's: only that much of a moving view is drawn
            uint32_t StillViews = 0;  // of those, the ones whose still layer has to be drawn first
        };
        // A light's tiles in the atlas, kept from frame to frame (a light out of sight keeps them while nobody needs the room): a tile is
        // drawn again when something in its view changed, when the light did, or when the camera came so much closer that the meshes'
        // coarser clusters in it would show.
        struct LocalShadowRecord
        {
            glm::vec4 Position{ 0.0f }, Direction{ 0.0f }, Spot{ 0.0f }; // LightData's
            uint32_t Tile = 0;       // texels
            uint32_t ViewCount = 0;
            uint32_t TileMask = 0;   // the views with a tile
            uint32_t DirtyViews = 0;
            uint32_t StillDirty = 0; // changed in what stands still: all of it is drawn again
            uint32_t StillValid = 0; // the still layer (the same tiles of m_localShadowStill...) holds the view without what moves
            std::array<glm::vec4, 6> MovedRects{}; // where things on the move changed since it was drawn: min x, y, max x, y in the tile (0..1)
            std::array<glm::uvec2, 6> Cells{};
            std::array<glm::mat4, 6> ViewProjections{};
            glm::vec3 CameraPosition{ 0.0f }; // when all of it was last drawn
            uint64_t LastUsed = 0;
            uint32_t Uses = 0;
        };
        std::vector<LocalShadowRecord> m_localShadowRecords;
        ShadowAtlasTiles m_localShadowTiles;
        uint64_t m_localShadowFrame = 0;
        uint64_t m_localShadowSettings = 0;
        uint64_t m_localShadowPageEvents = 0;
        bool m_localShadowsKept = false; // last frame's records saw every change of the scene
        uint32_t m_localShadowViewsDrawn = 0;
        uint32_t m_localShadowViewsMoving = 0; // of them, copied from the still layer
        bool m_localShadowStillLayer = false;  // the second atlas is there (made when something first moves in a lamp's light)
        std::array<std::array<nri::Buffer, shaderio::MaxLocalShadowViews>, MAX_FRAMES_IN_FLIGHT> m_localShadowViewUniforms;
        std::array<std::array<void*, shaderio::MaxLocalShadowViews>, MAX_FRAMES_IN_FLIGHT> m_localShadowViewUniformsMapped{};
        std::array<std::array<nri::Buffer, 3 * MaxLocalShadowLights>, MAX_FRAMES_IN_FLIGHT> m_localShadowCullViews; // all, still, moving
        std::array<nri::Buffer, MAX_FRAMES_IN_FLIGHT> m_localShadowBuffers;
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_localShadowBuffersMapped{};
        std::array<nri::Buffer, MAX_FRAMES_IN_FLIGHT> m_localShadowLightViewBuffers;
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_localShadowLightViewBuffersMapped{};
        std::array<uint32_t, MAX_FRAMES_IN_FLIGHT> m_localShadowLightViewCapacity{};
        shaderio::GpuLocalShadows m_localShadows{};
        std::array<glm::mat4, shaderio::MaxLocalShadowViews> m_localShadowViews{};
        std::array<glm::mat4, shaderio::MaxLocalShadowViews> m_localShadowProjections{};
        std::array<LocalShadowLight, MaxLocalShadowLights> m_localShadowLights{};
        uint32_t m_localShadowLightCount = 0;
        LocalShadowMode m_localShadowMode = LocalShadowMode::RayTraced;
        uint32_t m_localShadowMaxLights = 8;
        uint32_t m_localShadowAtlasSize = 4096;
        uint32_t m_localShadowMaxResolution = 1024;
        // Reflection probes: this frame's submissions, each probe's capture (kept by ID; dropped when no longer submitted), the table
        // and the capture's per-face uniforms / culling views / face matrices per frame slot.
        struct ReflectionProbeSubmission
        {
            uint64_t Id = 0;
            glm::dmat4 World{ 1.0 };
            glm::vec3 Extents{ 1.0f };
            float BlendDistance = 0.0f;
            float Intensity = 1.0f;
            uint32_t Resolution = 128;
            uint32_t Revision = 0;
            glm::dvec3 Center{ 0.0 };
            std::filesystem::path Map;
            float Rotation = 0.f;
        };
        struct ReflectionProbeCapture
        {
            Ref<Texture2D> Raw;         // the six faces assembled, with a mip chain (the prefilter's source)
            Ref<Texture2D> Prefiltered; // what the lighting samples: roughness by mip
            std::vector<uint32_t> RawStorage;
            std::vector<uint32_t> PrefilteredStorage;
            uint32_t Resolution = 0;
            bool Captured = false;
            glm::dmat4 CapturedWorld{ 0.0 };
            glm::vec3 CapturedExtents{ 0.0f };
            glm::dvec3 CapturedCenter{ 0.0 };
            std::filesystem::path Map;
            bool MapFailed = false;
            uint32_t CapturedRevision = ~0u;
            uint64_t CapturedVoxelRevision = 0; // voxelShadowRevision() it was captured with (another: captured again)
            bool VoxelsChanged = false;         // a voxel edit or streamed column within its box since it was captured
            uint64_t LastSubmittedFrame = 0;
        };
        std::vector<ReflectionProbeSubmission> m_probeSubmissions;
        std::unordered_map<uint64_t, ReflectionProbeCapture> m_probeCaptures;
        std::array<nri::Buffer, MAX_FRAMES_IN_FLIGHT> m_probeTableBuffers;
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_probeTableBuffersMapped{};
        std::array<std::array<nri::Buffer, 6>, MAX_FRAMES_IN_FLIGHT> m_probeFaceUniforms;
        std::array<std::array<void*, 6>, MAX_FRAMES_IN_FLIGHT> m_probeFaceUniformsMapped{};
        std::array<std::array<nri::Buffer, 6>, MAX_FRAMES_IN_FLIGHT> m_probeFaceCullViews;
        std::array<nri::Buffer, MAX_FRAMES_IN_FLIGHT> m_probeFaceBuffers; // mat4 viewProj[6], vec4 center
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_probeFaceBuffersMapped{};
        nri::Pipeline m_probeAssemblePipeline;
        nri::Pipeline m_probeDownsamplePipeline;
        nri::Pipeline m_probePrefilterPipeline;
        struct ProbeCaptureFrame
        {
            bool Active = false;
            glm::vec3 Center{ 0.0f };
            uint32_t Resolution = 0;
            std::array<glm::mat4, 6> Views{};
            std::array<glm::mat4, 6> Projections{};
        } m_probeCaptureFrame;
        bool m_reflectionProbesEnabled = true;
        PostEffectSettings m_postEffects;
        PostProcessSettings m_scenePostProcess;
        bool m_hasScenePostProcess = false;
        nri::Pipeline m_dofPipeline;
        nri::Pipeline m_sceneOutlinePipeline;
        // Custom Lit (CustomLitShaders.h): the deferred lighting and the forward shader compiled with the project's Material Shaders.
        nri::Pipeline m_customLitPipeline;
        nri::Pipeline m_customLitTracedPipeline; // (with ray tracing only, as the next)
        nri::Pipeline m_transparentLitCustomPipeline;
        nri::Pipeline m_transparentLitCustomTracedPipeline;
        nri::Pipeline m_transparentLitCustomNoRTPipeline;
        nri::Pipeline m_transparentLitCustomRasterLeanPipeline;
        std::vector<std::string> m_customLitPaths; // slot -> Material Shader path ("" : none), as the pass's pipeline in use has them
        std::vector<std::string> m_customLitRequestedPaths; // as the latest build request gave them (the next one keeps these slots)
        CustomLitStatus m_customLitStatus;
        // A build on a worker thread: its pipelines handed over as each is done (pollCustomLitBuild).
        struct CustomLitBuild
        {
            std::future<void> Task;
            std::mutex Mutex;
            nri::Pipeline Deferred;
            nri::Pipeline DeferredTraced; // (this and ForwardTraced with ray tracing only)
            nri::Pipeline Forward;
            nri::Pipeline ForwardNoRT;
            nri::Pipeline ForwardRasterLean;
            nri::Pipeline ForwardTraced;
            bool DeferredDone = false;
            bool ForwardDone = false;
            bool Failed = false;
            std::string Error;
            std::vector<std::string> Paths;
            size_t ShaderCount = 0;
            GBufferResolvePipelines GBuffer; // the material graphs' variant of the G-buffer resolve
            nri::Pipeline Visibility;
            nri::Pipeline ShadowDepthMask;
            nri::Pipeline StableDepth;
            nri::Pipeline SelectionMask;
            nri::Pipeline RayTracingOffset; // (the ray tracing scene's World Position Offset)
            bool GBufferDone = false;
            std::vector<std::string> GraphPaths;
            std::unordered_map<std::string, MaterialGraphProgram> GraphPrograms;
            size_t GraphCount = 0;
            // The ray tracing passes' graph variants (CustomLitShaders::RayTracingMaskVariants): on while a graph connects Opacity Mask
            // (RayMasksOn); built here only when the masks' text (RayMasksHash) or their state changed (RayPipelinesNeeded), handed over
            // ready (RayPipelines once RayPipelinesDone) and swapped in by the main thread after the G-buffer resolve's variant (its
            // slots: GBufferSwapped) -- the main thread used to create them itself and the next frame waited for the GPU driver.
            bool RayMasksOn = false;
            uint64_t RayMasksHash = 0;
            bool RayPipelinesNeeded = false;
            RayTracingPassPipelines RayPipelines;
            bool RayPipelinesDone = false;
            bool RayPipelinesInstalled = false; // (main thread)
            bool GBufferSwapped = false;        // (main thread)
            std::atomic<bool> Cancel{ false }; // set by the renderer's shutdown or a newer request: the build stops before its next stage
            bool Cancelled = false;            // it stopped so (not an error)
        };
        std::shared_ptr<CustomLitBuild> m_customLitBuild;
        struct CustomLitRequest
        {
            std::vector<CustomLitSource> Sources;
            std::vector<ProjectMaterialGraph> Graphs;
        };
        std::optional<CustomLitRequest> m_customLitPending; // the newest request while a build runs
        // Material graphs (MaterialGraph.h): the G-buffer resolve's variant with them, its slots and the programs (parameter layouts)
        // materials are packed with -- all three as the variant in use has them.
        GBufferResolvePipelines m_gbufferGraphPipelines; // (Rest and MipFeedback only: a graph's pixels are never plain ones)
        nri::Pipeline m_visibilityGraphPipeline;        // (Masked buckets of the visibility pass)
        nri::Pipeline m_shadowDepthMaskGraphPipeline;   // (Masked / unlit buckets of the shadow maps)
        nri::Pipeline m_stableEntityDepthGraphPipeline; // (the editor's stable entity IDs / depth)
        nri::Pipeline m_selectionMaskGraphPipeline;     // (the editor's selection outline)
        std::vector<std::string> m_materialGraphPaths;          // slot -> graph path ("": none)
        std::vector<std::string> m_materialGraphRequestedPaths; // as the latest build request gave them (the next one keeps these slots)
        std::unordered_map<std::string, MaterialGraphProgram> m_materialGraphPrograms;
        nri::Pipeline m_motionBlurPipeline;
        nri::Pipeline m_bloomDownsamplePipeline;
        nri::Pipeline m_bloomUpsamplePipeline;
        Ref<Texture2D> m_postLut;          // the grading LUT loaded from m_postLutLoadedPath
        std::string m_postLutLoadedPath;
        // Volumetric fog: the froxel lighting (two, last frame's read while this frame's is written), the integrated volume, their
        // storage slots, the grid they were made for.
        nri::Pipeline m_volumetricFogLightPipeline;
        nri::Pipeline m_volumetricFogLightTracedPipeline;
        nri::Pipeline m_volumetricFogIntegratePipeline;
        std::array<Ref<Texture2D>, 2> m_fogLighting;
        std::array<uint32_t, 2> m_fogLightingStorage{ ~0u, ~0u };
        Ref<Texture2D> m_fogIntegrated;
        uint32_t m_fogIntegratedStorage = ~0u;
        glm::uvec3 m_fogGrid{ 0 };
        uint32_t m_fogHistoryIndex = 0;
        bool m_fogHistoryValid = false;
        bool m_volumetricFog = false;
        float m_volumetricFogDistanceMeters = 64.0f;
        uint32_t m_volumetricFogSlices = 64;
        uint32_t m_volumetricFogCellPixels = 16;
        float m_volumetricFogAnisotropy = 0.2f;
        float m_volumetricFogExtinctionScale = 1.0f;
        glm::vec3 m_volumetricFogAlbedo{ 1.0f };
        bool m_volumetricFogLocalLights = true;
        // The irradiance volume (RS5a): this frame's submission, the volume's probes and their SH, per frame slot the table, the probe
        // list of this frame's captures, the culling view, each capture face's uniforms.
        struct IrradianceVolumeSubmission
        {
            bool Valid = false;
            uint64_t Id = 0;
            glm::dmat4 World{ 1.0 };
            glm::vec3 Extents{ 1.0f };
            float Spacing = 1.0f;
            float Intensity = 1.0f;
            uint32_t Revision = 0;
        } m_irradianceVolumeSubmission;
        struct IrradianceVolumeState
        {
            bool Active = false;
            uint64_t Id = 0;
            glm::dmat4 World{ 0.0 };
            glm::vec3 Extents{ 0.0f };
            float Spacing = 0.0f;
            uint32_t Revision = ~0u;
            glm::uvec3 Counts{ 0 };
            uint32_t ProbeCount = 0;
            uint32_t CacheFaceSize = 0;
            bool NeedsClear = false;
            bool RequeueAll = false;
            bool Automatic = false; // this frame's volume is the automatic one (no entity)
            nri::Buffer SH;
            nri::Buffer SurfaceCache;
            // Per probe: captured (its cache holds what it sees), waiting in the capture queue.
            std::vector<uint8_t> Cached;
            std::vector<uint8_t> Queued;
            std::vector<uint32_t> CaptureQueue; // from QueueHead on
            size_t QueueHead = 0;
            // The captured probes that no longer see what they captured: ahead of the ones never captured, in turn with them (behind them
            // all, a probe next to the camera kept its old view until the farthest corner was filled).
            std::vector<uint32_t> RecaptureQueue; // from RecaptureHead on
            size_t RecaptureHead = 0;
            bool RecaptureNext = true;
            uint32_t CachedCount = 0;
            uint32_t RelightCursor = 0;
            // The volume's sun shadow map (the whole box, cached like a cascade): the view it was drawn with.
            glm::mat4 SunView{ 1.0f };
            glm::mat4 SunProjection{ 1.0f };
            float SunTexelWorld = 0.0f;
            float SunDepthRange = 0.0f;
            uint64_t SunDrawnFrame = 0;
            uint64_t SunPageEvents = 0;
            uint64_t SunVoxelRevision = 0; // voxelShadowRevision() it was drawn with
            double CaptureCredit = 0.0; // probes that may be captured by now (a rate, not a number per frame)
            std::chrono::steady_clock::time_point CaptureClock{};
            uint64_t CaptureVoxelRevision = 0; // voxelShadowRevision() the probes were captured with (another: every probe again)
            bool SunValid = false;
            bool SunDirty = true;
        } m_irradianceVolume;
        shaderio::GpuIrradianceVolume m_irradianceTable{};
        RGTexture m_irradianceSunMap;      // this frame's handle (invalid: no sun map)
        bool m_irradianceSunDrawn = false; // drawn this frame (its view's uniforms are written)
        std::array<nri::Buffer, MAX_FRAMES_IN_FLIGHT> m_irradianceTableBuffers;
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_irradianceTableBuffersMapped{};
        std::array<nri::Buffer, MAX_FRAMES_IN_FLIGHT> m_irradianceProbeListBuffers;
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_irradianceProbeListBuffersMapped{};
        std::array<nri::Buffer, MAX_FRAMES_IN_FLIGHT> m_irradianceRelightListBuffers;
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_irradianceRelightListBuffersMapped{};
        std::array<std::array<nri::Buffer, shaderio::MaxIrradianceProbesPerFrame>, MAX_FRAMES_IN_FLIGHT> m_irradianceCullViews;
        std::array<std::array<nri::Buffer, 6 * shaderio::MaxIrradianceProbesPerFrame>, MAX_FRAMES_IN_FLIGHT> m_irradianceFaceUniforms;
        std::array<std::array<void*, 6 * shaderio::MaxIrradianceProbesPerFrame>, MAX_FRAMES_IN_FLIGHT> m_irradianceFaceUniformsMapped{};
        std::array<nri::Buffer, MAX_FRAMES_IN_FLIGHT> m_irradianceSunUniforms;
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_irradianceSunUniformsMapped{};
        std::array<nri::Buffer, MAX_FRAMES_IN_FLIGHT> m_irradianceSunCullViews;
        nri::Pipeline m_irradianceCapturePipeline;
        nri::Pipeline m_irradianceCaptureNoVTPipeline;
        nri::Pipeline m_irradiancePackPipeline;
        nri::Pipeline m_irradianceRelightPipeline;
        struct IrradianceCaptureFrame
        {
            uint32_t Count = 0; // probes captured this frame
            std::array<glm::vec3, shaderio::MaxIrradianceProbesPerFrame> Centers{};
        } m_irradianceCaptureFrame;
        // A capture costs ~1-2 ms a probe in a city scene: two a frame keep the frame rate steady while the volume fills (nearest the
        // camera first) and while the scene changes.
        uint32_t m_irradianceProbesPerFrame = 2;
        uint32_t m_irradianceRelightsPerFrame = 256;
        glm::vec3 m_sceneBoundsMin{ 0.0f };      // the automatic volume's box (render space), refreshed now and then
        glm::vec3 m_sceneBoundsMax{ 0.0f };
        uint64_t m_sceneBoundsFrame = 0;
        bool m_sceneBoundsValid = false;
        nri::Pipeline m_ssrPipeline;
        nri::Pipeline m_ssrFilterPipeline; // SSR.slang filterMain (the roughness blur)
        bool m_ssrEnabled = true; // SSR where the RT reflections do not run
        float m_ssrMaxDistanceMeters = 50.0f;
        float m_ssrThicknessMeters = 0.3f;
        uint32_t m_ssrMaxSteps = 128; // Hi-Z iterations (AMD FidelityFX SSSR's default)
        // SSR for the glossy surfaces (floors, glass, metal, wet): rougher ones keep the reflection probes. On rough cloth and plaster
        // the lobe's rays scatter wide (grain) and what they find is mostly near the screen's edges (a visible hand-over); UE's SSR
        // likewise leaves rough materials to the reflection captures.
        float m_ssrMaxRoughness = 0.4f;
        uint32_t m_ssrHistoryIndex = 0; // the history slot last frame wrote (this frame reads it)
        bool m_ssrHistoryValid = false; // it holds a lit scene (written last frame at this size)
        nri::Pipeline m_ssgiTracePipeline;
        nri::Pipeline m_lightProbeGatherPipeline; // LightProbeGather.slang
        nri::Pipeline m_lampShadowCheckPipeline;  // LampShadows.slang: checkMain, one pixel of each 2 x 2 block
        nri::Pipeline m_lampShadowsPipeline;      // ... fragMain, every pixel
        nri::Pipeline m_ssgiUpsamplePipeline{};
        nri::Pipeline m_ssgiDenoisePipeline;
        bool m_ssgiEnabled = false;
        uint32_t m_ssgiRays = 2;
        bool m_ssgiHalfResolution = true;
        bool m_halfResolutionEffects = true;
        bool m_variableRateLighting = false;
        uint32_t m_ssgiSteps = 16;
        float m_ssgiDistanceMeters = 5.0f;
        uint32_t m_ssgiHistoryIndex = 0;
        bool m_ssgiRanLastFrame = false;
        bool m_contactShadows = false;
        bool m_shadowsEnabled = true; // setShadowsEnabled
        float m_contactShadowLengthMeters = 0.3f;
        uint32_t m_contactShadowSamples = 12;
        nri::Pipeline m_nrdGuidesPipeline{}; // NRD view Z + normal/roughness (NRDGuides.slang)
        nri::Pipeline m_reflectionPipeline{};
        // Path Tracer
        nri::Pipeline m_pathTracerPipeline{};
        nri::Pipeline m_pathTracerComputePipeline{}; // the same path tracer with inline ray queries (getPathTracerCompute)
        struct PathTracerBuild // preparePathTracerPipeline: [0] the ray tracing pipeline, [1] the compute one
        {
            std::future<nri::Pipeline> Task;
            std::chrono::steady_clock::time_point Began;
            bool GraphMasks = false; // what it compiles from (m_rayTracingGraphMasks and their hash when it began)
            uint64_t GraphMasksHash = 0;
            bool Voxels = false;     // (m_rayTracingVoxels then)
            bool Failed = false;     // not tried again until its shaders change
            std::atomic<bool> Used{ false }; // asked for once: rebuilt with the other ray tracing passes from then on
        };
        std::array<PathTracerBuild, 2> m_pathTracerBuilds;
        std::filesystem::path m_playerShaderCache; // a packaged game's folder for what the driver makes of its shaders; else empty
        bool m_shadersInPack = false; // a packaged game's shaders are read from Shaders.npak
        std::filesystem::path m_shaderCacheDirectory;
        std::future<void> m_shaderCachePrune; // deletes the cache's old versions beside the start (the destructor waits for it)
        nri::Pipeline m_ptEnvironmentBuildPipeline;
        nri::Pipeline m_ptEnvironmentReducePipeline;
        nri::Buffer m_pathTracerSBTBuffer{};
        nri::ShaderTableState m_pathTracerSBTState{};
        // DDGI
        nri::Pipeline m_ddgiRadiancePipeline{};
        nri::Pipeline m_ddgiBlendIrradiancePipeline{};
        nri::Pipeline m_ddgiBlendDistancePipeline{};
        nri::Pipeline m_ddgiRelocationPipeline{};
        nri::Pipeline m_ddgiDebugSpheresPipeline{};
        // RT results at a lower ray tracing resolution back to the render resolution: RGBA16F (reflections), RG16F (shadow mask),
        // R16F (RTAO).
        std::array<nri::Pipeline, 3> m_rtUpsamplePipelines{};
        uint32_t m_rtSubsample = 1;
        // At a lower ray tracing resolution, reflections on surfaces smoother than this are traced again at full resolution.
        static constexpr float RTFullResolutionSmoothRoughness = 0.35f;
        uint32_t m_shadowRayLightLimit = 0;
        // Screen-probe GI
        nri::Pipeline m_screenProbePlacePipeline{};
        nri::Pipeline m_screenProbeTracePipeline{};
        nri::Pipeline m_screenProbeIrradiancePipeline{};
        nri::Pipeline m_screenProbeFilterPipeline{};
        nri::Pipeline m_screenProbeIntegratePipeline{};

        nri::CommandAllocator m_commandAllocator{}; // single-time commands

        // Render graph + the frame state its passes share. Resolved in prepareFrameGraph (and by passes that run
        // earlier in the same frame, e.g. denoiser results consumed by lighting).
        struct FrameGraphState
        {
            uint32_t imageIndex = 0;
            nri::Extent2D renderExtent{};  // what DLSS upscales from
            nri::Extent2D outputExtent{};  // editor viewport / swapchain
            shaderio::PushConstantMeshlets meshletReferences{};
            bool hiZReset = false; // the pyramid has no usable previous frame: no occlusion test
            bool resetNRD = false;
            bool resetDLSS = false;
            bool runPathTracer = false;
            bool pathTracerUsesRTXDI = false;
            uint32_t totalDDGIProbes = 0;
            uint32_t ddgiReadIndex = 0;
            uint32_t ddgiWriteIndex = 0;
            bool ddgiFirstFrame = false;
            uint32_t restirDIBufferA = 0;
            uint32_t restirDIBufferB = 0;
            uint32_t restirDIBufferC = 0;
            uint32_t ptInitialOutputBuffer = 0;
            uint32_t ptInitialPreservedBuffer = 0;
            uint32_t ptTemporalInputBuffer = 0;
            uint32_t ptFinalShadingInputBuffer = 0;
            bool restirPTActive = false;      // ReSTIR PT lighting path taken this frame
            bool pathTracerActive = false;    // plain path tracer lighting path taken this frame
            bool restirPTTemporalActive = false;
            bool restirPTCameraMoved = false;
            bool pathTracerCameraMoved = false;
            bool pathTracerAccumulate = false;
            uint32_t pathTracerReadIndex = 0;
            uint32_t pathTracerWriteIndex = 0;
            // Which passes were added this frame: consumers declare (and bind) only outputs that are produced.
            bool rtShadowsAdded = false;
            bool nrdShadowsAdded = false;
            bool shadowMapsAdded = false; // the sun's cascaded shadow maps, resolved into RawShadowMask
            bool localShadowsAdded = false; // local lights' shadow atlas
            bool ssrAdded = false;          // screen-space reflections (resources.SSR)
            bool ssgiAdded = false;         // screen-space GI (resources.SSGI)
            uint32_t ssrHistoryMips = 0;
            uint32_t screenTraceHiZLevels = 0; // FrameGraphResources::ScreenTraceHiZ's mips
            uint32_t shadowCascadeCount = 0;
            bool rtReflectionsAdded = false;
            bool nrdReflectionsAdded = false;
            bool ddgiAdded = false;
            bool screenProbeGIAdded = false;
            uint32_t screenProbeGIWriteIndex = 0; // the result this frame writes (resources.ScreenProbeGI)
            // Last frame's result (resources.ScreenProbeGI / ScreenProbeGIDistance [screenProbeGIReadIndex]) is this view's: the RT
            // reflections read it (UniformBufferObject::screenGIPrevious*).
            bool screenProbeGIHistoryValid = false;
            uint32_t screenProbeGIReadIndex = 0;
            bool restirGIAdded = false;
            bool nrdGIAdded = false;
            bool restirDIAdded = false;
            // RTXDI light presampling of this frame (addLightPresamplingPasses): ReSTIR DI and ReSTIR GI sample from it.
            bool lightPresamplingAdded = false;
            uint32_t risBufferOffset = 0; // where the ReGIR cells start in the RIS buffer
            bool regirActive = false;
            bool nrdDIAdded = false;
            bool ptNRDAdded = false;
            bool deferredLightingAdded = false;
            bool only2D = false; // the 3D passes are left out (drawsOnly2D)
            bool mipFeedbackCleared = false;
            bool oitTargetsCreated = false; // resources.OITAccum / OITReveal exist this frame
            bool oitWritten = false;        // something was drawn into them (the next writer loads, the composite runs)
            bool avboitAdded = false;       // AVBOIT's volume is built this frame (the shading passes weight by it)
            uint32_t occlusionStep = 1;     // it did so for one pixel of each step x step block (Half-Resolution Effects)
            bool occlusionRawAdded = false; // SSAO or RTAO wrote resources.SSAORaw this frame (never both)
            bool ssaoAdded = false;         // resources.SSAO (the blurred result) is valid this frame
            bool dlssAdded = false;
            // DLSS Ray Reconstruction is given the lit scene before any transparent surface (resources.RRColorBeforeTransparency).
            bool rrColorBeforeTransparency = false;
            bool taaAdded = false;      // resources.TAAHistory[taaWriteIndex] holds this frame's anti-aliased scene
            uint32_t taaWriteIndex = 0;
            bool gbufferVelocityWritten = false;
            bool computeSkinningAdded = false;
            bool skinnedHistoryValid = false;
            uint32_t skinningWorkCount = 0;
            uint32_t rayTracingOffsetWorkCount = 0; // (World Position Offset in the ray tracing scene: the Ray Tracing Offset pass's groups)
            bool animatedBLASAdded = false;
            bool inspectionProbe = false;
        };
        RenderGraph m_renderGraph;
        uint64_t m_renderGraphReportProfilerFrame = 0;
        FrameGraphState m_frame;

        // History keys: histories that live outside the graph (NRD, DLSS/NGX) are reset through the same keys.
        static constexpr const char* NRDHistoryKey = "NRD";
        static constexpr const char* DLSSHistoryKey = "DLSS";
        static constexpr const char* DDGIHistoryKey = "DDGI";
        static constexpr const char* ScreenProbeHistoryKey = "Screen Probe GI"; // also the history texture's key
        // DDGI atlas layout: probes per atlas row (atlas sizes, uniforms and the blend shaders agree on it).
        static constexpr uint32_t DDGIProbesPerRow = 64;

        //decsriptor
        nri::DescriptorHeap m_samplerHeap{};
        nri::DescriptorHeap m_resourceHeap{};

        // Unified cross-API shader buffer & TLAS references (device address on Vulkan, raw SRV/UAV/AS descriptor slot on D3D12).
        uint64_t bufferReadRef(const nri::Buffer& buffer);
        uint64_t bufferReadRef(NriBuffer buffer);
        uint64_t bufferWriteRef(const nri::Buffer& buffer);
        uint64_t bufferWriteRef(NriBuffer buffer);
        void releaseBufferRefs(NriBuffer buffer);
        uint64_t tlasRef() const;
        // RTXDI's local lights (the analytic ones and the emissive triangles) and where its infinite lights start (RTXDI/RTXDILights.slang).
        uint32_t rtxdiLocalLightCount() const { return m_restirDINumLocalLights + m_rtxdiEmissiveTriangles; }
        uint32_t rtxdiFirstInfiniteLight() const { return rtxdiLocalLightCount(); }
        mutable std::shared_mutex m_bufferRefMutex;
        std::unordered_map<NriBuffer, uint32_t> m_bufferReadSlots;
        std::unordered_map<NriBuffer, uint32_t> m_bufferWriteSlots;

        // Scene Data + Frustum Freeze
        std::vector<nri::Buffer> m_uniformBuffers;
        std::vector<void*> m_uniformBuffersMapped;
        shaderio::UniformBufferObject uniformData = {};
        shaderio::UniformBufferObject frozenUniformData = {};
        bool m_frozen = false;
        bool m_frozenDone = false;

        // EditorLayer Settings
        uint32_t m_debugMode = 0;       // what the frames show
        uint32_t m_debugModeWanted = 0; // (a ray tracing view waits until ray tracing is prepared)
        uint32_t m_tonemapMode = 3; // ACES Filmic with exposure boost (ACES_Hill_ExposureBoost, matching UE 5.8 brightness)
        float m_viewportExposureCompensation = 0.0f;
        float m_manualEV100 = 2.0f; // DefaultManualEV100 (Components.h)
        bool m_autoExposure = false;
        bool m_viewportAutoExposure = false;
        std::string m_settingsLogFor; // RequestSettingsLog: empty when none is asked for
        float m_exposureCompensation = 0.0f;
        float m_autoExposureMinEV = -16.0f;
        float m_autoExposureMaxEV = 16.0f;
        float m_gamma = 2.2f;
        float m_scaleIBLAmbient = 1.0f;

        // Visability

        // G-Buffer Render Targets (Decoupled Material Pass)

        // NRD
        bool m_nrdShadowsEnabled = true;
        Nox::NRDReflectionDenoiser m_nrdReflectionDenoiser = Nox::NRDReflectionDenoiser::Off;

        // DDGI (Dynamic Diffuse Global Illumination)
        uint32_t m_ddgiHistoryIndex = 0;

        bool m_ddgiEnabled = false;
        glm::vec3 m_ddgiGridOrigin = glm::vec3(-20.0f, -0.5f, -12.0f);
        glm::vec3 m_ddgiGridSpacing = glm::vec3(1.8f, 1.4f, 1.7f);
        uint32_t m_ddgiProbeCountX = 20;
        uint32_t m_ddgiProbeCountY = 12;
        uint32_t m_ddgiProbeCountZ = 20;
        uint32_t m_ddgiRaysPerProbe = 128;
        float m_ddgiHysteresis = 0.97f;
        bool m_ddgiRelocation = true;
        float m_ddgiNormalBias = 0.2f;
        float m_ddgiDebugSphereRadius = 0.15f; // meters
        bool m_ddgiDebugXRay = true;
        bool m_ddgiFollowCamera = true;
        glm::vec3 m_ddgiSpacingMeters = glm::vec3(2.0f, 2.0f, 2.0f); // the first cascade's
        uint32_t m_ddgiUpdateStride = 2;
        uint32_t m_ddgiCascadeCount = 3;
        float m_ddgiCascadeScale = 3.0f;
        // Per cascade (camera-following): grid coordinate of its first probe, the spacing that is in, and whether it is placed yet.
        std::array<glm::ivec3, 4> m_ddgiCascadeGridMin{};
        std::array<glm::vec3, 4> m_ddgiCascadeSpacing{};
        uint32_t m_ddgiPlacedCascades = 0;

        // ReSTIR GI (Screen-Space Diffuse Path Resampling via RTXDI) -- proper 3-pass pipeline
        // (Initial candidate -> Temporal -> Spatial), matching RTXPT's actual architecture instead
        // of the fused SpatioTemporal SDK function (see PushConstantReSTIRGITemporal comment).
        nri::Pipeline m_restirGIInitialPipeline{};
        nri::Pipeline m_restirGITemporalPipeline{};
        nri::Pipeline m_restirGISpatialPipeline{};
        nri::Buffer m_restirGINeighborOffsetsBuffer;

        uint32_t m_diffuseGIMode = 0; // 0 = Off (IBL), 1 = DDGI, 2 = ReSTIR GI, 3 = screen probes
        // Screen-probe GI
        uint32_t m_screenProbeTileSize = 16;
        uint32_t m_screenProbeFilterPasses = 2;
        uint32_t m_screenProbeMaxHistory = 24;
        uint32_t m_screenProbeHistoryIndex = 0; // which of the two results is last frame's
        uint64_t m_screenProbeLastFrame = ~0ull; // scene frame it last ran (its history is only good for the next one)
        float m_restirGISpatialRadius = 32.0f;
        uint32_t m_restirGINumSpatialSamples = 2;
        uint32_t m_restirGIMaxHistoryLength = 10;
        float m_restirGINormalThreshold = 0.6f;
        float m_restirGIDepthThreshold = 0.1f;
        bool m_restirGIEnableBoilingFilter = true;
        float m_restirGIBoilingFilterStrength = 0.35f;
        Nox::NRDDiffuseDenoiser m_nrdGIDenoiser = Nox::NRDDiffuseDenoiser::Off;

        // ReSTIR DI (Screen-Space Resampled Direct Lighting via RTXDI) -- Initial -> Temporal ->
        // Spatial -> FinalShading, 4 passes matching RTXPT's own DI architecture. Reservoir buffer
        // rotation is NOT GI's fixed scratch/persistent trick -- RTXDI's own ReSTIRDIContext rotates
        // through 3 physical buffers every frame (see PushConstantReSTIRDIInitial comment in
        // shaderIO.h for the exact rotation math); using only 2 here would reintroduce the read/write
        // race already found and fixed once for GI's spatial pass.
        nri::Pipeline m_restirDIInitialPipeline{};
        nri::Pipeline m_restirDITemporalPipeline{};
        nri::Pipeline m_restirDISpatialPipeline{};
        nri::Pipeline m_restirDIFinalShadingPipeline{};
        Nox::NRDDiffuseDenoiser m_nrdDIDenoiser = Nox::NRDDiffuseDenoiser::Off;
        uint32_t m_restirDILastFrameOutputReservoir = 0;

        // Local (point/spot) lights and infinite (directional) lights must occupy separate
        // contiguous regions of the uploaded light buffer for RTXDI_LightBufferRegion -- computed
        // each frame by partitioning m_lightBufferObjects before upload (see updateUniformBuffer).
        uint32_t m_restirDIFirstLocalLight = 0;
        uint32_t m_restirDINumLocalLights = 0;
        uint32_t m_restirDIFirstInfiniteLight = 0;
        // The first directional light: the one the RT shadow pass (NRD SIGMA) is for, ~0u for none (updateLightBuffer).
        uint32_t m_shadowMaskLightIndex = ~0u;
        glm::vec3 m_shadowMaskLightDirection{ 0.0f, 1.0f, 0.0f };
        uint32_t m_restirDINumInfiniteLights = 0;
        // RTXDI's light index space (RTXDI/RTXDILights.slang, UniformBufferObject::rtxdi*): the analytic local lights, then
        // m_rtxdiEmissiveTriangles emissive triangles (Direct Lighting: ReSTIR DI in the hybrid renderer), then the infinite lights.
        uint32_t m_rtxdiEmissiveTriangles = 0;
        uint64_t m_rtxdiLightSignature = 0; // what the index space was last frame (a change drops RTXDI's temporal history)

        // Defaults match RTXPT's own RtxdiApplicationSettings.cpp (getReSTIRDIInitialSamplingParams/
        // getReSTIRDITemporalResamplingParams/getReSTIRDISpatialResamplingParams) exactly, except
        // where we deliberately deviate (noted at each dispatch site): BASIC bias correction instead
        // of Raytraced (avoids extra shadow rays per neighbor/per history sample), and no initial
        // visibility ray yet (RTXPT's enableInitialVisibility = true).
        uint32_t m_directLightingMode = 0; // 0 = brute-force analytic loop, 1 = ReSTIR DI
        uint32_t m_restirDINumLocalLightSamples = 2;
        uint32_t m_restirDINumInfiniteLightSamples = 1;
        uint32_t m_restirDIMaxHistoryLength = 20;
        float m_restirDINormalThreshold = 0.5f;
        float m_restirDIDepthThreshold = 0.1f;
        uint32_t m_restirDINumSpatialSamples = 1;
        float m_restirDISpatialRadius = 32.0f;

        // RIS + ReGIR (phase 2 of ReSTIR DI): power-weighted local-light candidates instead of pure
        // uniform selection. Both presample passes are plain 1D compute dispatches (no G-buffer
        // involvement, unlike everything else in this engine's mesh-shader-fullscreen-triangle
        // pattern) -- see createReSTIRDIPipelines. RIS tiles are always built (cheap regardless of
        // light count, and serve as ReGIR's fallback for pixels outside the grid); ReGIR itself is
        // independently toggleable since it's a pure quality/perf layer on top.
        nri::Pipeline m_restirDIPresamplePipeline{};
        nri::Pipeline m_restirDIPresampleReGIRPipeline{};
        uint32_t m_restirDIRISTileSize = 256;
        uint32_t m_restirDIRISTileCount = 8;

        // Local-light PDF mip chain (Rtxdi/LightSampling/PresamplingFunctions.hlsli's real
        // RTXDI_PresampleLocalLights, not a hand-rolled O(numLights) draw) -- 128x128 supports up to
        // 16384 lights via Z-curve indexing, comfortably covering "thousands of lights" scenes while
        // staying cheap (a handful of small mips). Rebuilt every frame alongside the RIS/ReGIR
        // presample passes, same cadence as the rest of ReSTIR DI's per-frame light data.
        nri::Pipeline m_restirDIWriteLightPDFPipeline{};
        nri::Pipeline m_restirDIReduceLightPDFMipPipeline{};
        uint32_t m_lightPDFTextureSize = 128;
        uint32_t m_lightPDFMipLevels = 0; // == log2(m_lightPDFTextureSize); RTXDI_SamplePdfMipmap only
                                            // ever descends to a 2x2 mip, not all the way to 1x1

        bool m_regirEnabled = true;
        // Grid bounds informed by this scene's existing DDGI probe grid (m_ddgiGridOrigin/Spacing/
        // ProbeCount*), just generously padded -- ReGIR only needs to roughly cover where local lights
        // and camera-visible surfaces actually are, not be pixel-perfect.
        // NOTE: these defaults must roughly match whatever scene is loaded -- ReGIR's whole benefit is
        // localizing the light candidate list to a small region of world space, so the cell size needs
        // to be small relative to the scene's actual extent (a handful of meters for a small interior
        // like ShadowTest.nox, not Sponza's tens-of-meters scale). Too coarse and every surface in the
        // scene collapses into the same 1-2 cells, which shows up as flicker (cells are rebuilt with
        // fresh RNG every frame, so a near-tie between lights changes winner frame to frame) and no
        // noise reduction (no real spatial localization is happening). Retune via the editor's ReGIR
        // "Cell Size" / "Grid Center" controls to match whatever scene is actually loaded.
        glm::vec3 m_regirGridCenter = glm::vec3(0.0f, 0.5f, -0.5f);
        float m_regirCellSize = 0.5f;
        uint32_t m_regirCellsX = 16;
        uint32_t m_regirCellsY = 16;
        uint32_t m_regirCellsZ = 16;
        uint32_t m_regirLightsPerCell = 8;
        // 0 = fully static cell assignment (no per-frame randomness -- stable, but visible hard edges
        // right at grid cell boundaries), 1 = RTXPT's default full +/-0.5 cell jitter (diffuses that
        // discretization error across frames/pixels, but needs either heavy temporal accumulation or a
        // LOT of lights before the extra per-frame randomness pays for itself instead of just reading as
        // instability -- default lower than RTXPT's for small scenes with only a handful of lights).
        float m_regirSamplingJitter = 0.25f;
        // RTXPT's default: each cell slot combines this many weighted draws via streaming RIS
        // (RTXDI_PresampleLocalLightsForReGIR), rather than a single full-light-list pass.
        uint32_t m_regirNumBuildSamples = 8;

        // Path Tracer Accumulation Ping-Pong
        uint32_t m_pathTracerSampleCount = 0;
        glm::mat4 m_pathTracerPrevView = glm::mat4(1.0f);
        bool m_pathTracerUsesRTXDI = false; // RTXPT-style mode: run ReSTIR DI/GI alongside the plain path tracer

        // Path Tracer NRD Denoising (fallback for hardware/preference without DLSS Ray Reconstruction --
        // mutually exclusive with it, same as GI/DI/reflections; see setNRDPTDenoiser)
        Nox::NRDDiffuseDenoiser m_nrdPTDenoiser = Nox::NRDDiffuseDenoiser::Off;
        nri::Pipeline m_ycocgDecodePipeline{};
        nri::Pipeline m_ptCompositePipeline{}; // path tracer NRD composite (PTComposite.slang)

        // ReSTIR PT (Screen-Space Path Resampling via RTXDI) -- reuses the REAL rtxdi::ReSTIRPTContext
        // C++ class (Rtxdi/PT/ReSTIRPT.h) directly for buffer-index rotation and default parameters,
        // rather than hand-rolling an equivalent copy the way DI/GI's state is tracked: Source/ReSTIRPT.cpp
        // is already compiled into the build (CMakeLists.txt globs every vendors/RTXDI/Source/*.cpp), so
        // there's no reason to re-derive its switch-case buffer-index logic by hand and risk drifting
        // from the real thing.
        bool m_restirPTEnabled = false; // only meaningful while Path Tracing is active
        bool m_restirPTTemporalEnabled = false; // see getReSTIRPTTemporalEnabled's comment
        std::unique_ptr<rtxdi::ReSTIRPTContext> m_restirPTContext; // created lazily once render size is known
        nri::Pipeline m_restirPTInitialPipeline{};
        nri::Pipeline m_restirPTTemporalPipeline{};
        nri::Pipeline m_restirPTFinalShadingPipeline{};
        // Numeric defaults match RTXPT's own GetDefaultReSTIRPT*Params() (see ReSTIRPT.cpp)
        uint32_t m_restirPTNumInitialSamples = 1;
        uint32_t m_restirPTMaxBounceDepth = 3;
        uint32_t m_pathTracerMaxBounces = 18; // RTXPT's Balanced preset (18 total, 2 diffuse)
        bool m_pathTracerCompute = false;     // set by the constructor: true on D3D12
        uint32_t m_pathTracerLightSamples = 1;
        uint32_t m_restirPTMaxRcVertexLength = 5;
        uint32_t m_restirPTNumNeeSamples = 1;
        float m_restirPTRoughnessThreshold = 0.1f;
        float m_restirPTDistanceThreshold = 0.0f;
        // Temporal resampling tunables -- same defaults already established for ReSTIR GI's own
        // temporal pass (m_restirGiMaxHistoryLength/NormalThreshold/DepthThreshold), reused here since
        // they represent the same kind of reprojection validity check.
        uint32_t m_restirPTMaxHistoryLength = 8;
        uint32_t m_restirPTMaxReservoirAge = 30; // RTXDI_PTRESERVOIR_AGE_MAX caps this at 31
        float m_restirPTNormalThreshold = 0.6f;
        float m_restirPTDepthThreshold = 0.1f;
        bool m_restirPTEnablePermutationSampling = false;

        // Post Process

        Ref<Texture2D> m_whiteTexture;
        Ref<Texture2D> m_sceneResource;

        struct ExtraView
        {
            bool Submitted = false; // this frame (SubmitExtraView); cleared once the frame is recorded
            bool Recorded = false;  // its passes are in this frame's graph
            glm::mat4 View{ 1.0f };
            glm::mat4 Projection{ 1.0f };
            glm::vec3 Position{ 0.0f };
            float NearClip = 0.01f;
            bool Orthographic = false;
            nri::Extent2D Size{ 0, 0 };
            bool HasGrid = false;
            bool Preview = false; // an asset preview: no shadow rays (the scene is above its stage), no DDGI, the uniforms' exposure
            uint32_t Flags = 0;   // ExtraViewFlags
            shaderio::PushConstantGrid Grid{};
            Ref<Texture2D> Output; // LDR (Surface format) this frame draws into
            Ref<Texture2D> Shown;  // the last texture drawn completely: what the viewport window shows
            std::vector<nri::Buffer> UniformBuffers; // per frame slot, persistently mapped
            std::vector<void*> UniformBuffersMapped;
            std::vector<nri::Buffer> CullViewBuffers;
            // SetExtraViewLights: its own lights (LightCount 0: the scene's), copied each frame into its buffer of that frame slot.
            std::array<shaderio::LightData, MaxExtraViewLights> Lights{};
            uint32_t LightCount = 0;
            std::vector<nri::Buffer> LightBuffers;
            std::vector<void*> LightBuffersMapped;
            ExtraViewLod Lod; // SetExtraViewLod
            ExtraViewScene Scene; // SetExtraViewScene
            // Its shadow map (Scene.Shadows): per frame slot the depth pass's uniforms and culling view and the cascade table the
            // forward pass reads; this frame's map (graph-owned) and its table.
            std::vector<nri::Buffer> ShadowUniformBuffers;
            std::vector<void*> ShadowUniformBuffersMapped;
            std::vector<nri::Buffer> ShadowCullViewBuffers;
            std::vector<nri::Buffer> ShadowCascadeBuffers;
            std::vector<void*> ShadowCascadeBuffersMapped;
            RGTexture ShadowMap;
            glm::mat4 ShadowView{ 1.0f };
            glm::mat4 ShadowProjection{ 1.0f };
            shaderio::GpuShadowCascades ShadowCascades{};
        };
        std::array<ExtraView, MaxExtraViews> m_extraViews;
        // Images taken this frame (TakeExtraViewTexture): the present pass reads them once more, so the graph orders their last write
        // before ImGui samples them from now on.
        std::vector<Ref<Texture2D>> m_takenExtraViewImages;

        // Entity ID readback (entity IDs themselves are render graph textures, see Passes/FrameGraphResources.h)
        bool m_orthographic = false; // the editor camera is in an ortho view (no jitter, no upscaling, full mesh detail)
        std::vector<nri::Buffer> m_pickerStagingBuffers;
        std::vector<nri::Buffer> m_pickerDepthStagingBuffers;
        std::vector<PickRequest> m_pickerReadbackRequests;
        // ReadbackTexture: waiting (FrameSlot UINT32_MAX) or copied in the frame of that slot.
        struct TextureReadback
        {
            Ref<Texture2D> Texture;
            nri::Buffer Staging;
            TextureReadbackCallback Done;
            uint32_t Width = 0;
            uint32_t Height = 0;
            uint32_t FrameSlot = UINT32_MAX;
        };
        std::vector<TextureReadback> m_textureReadbacks;
        PickRequest m_pickRequest;
        PickResult m_pickResult;
        // RequestRaycast: waiting, and in flight per frame slot (its rays are in that slot's buffer).
        // The origin in the world (double precision): made relative to the render origin when it goes to the GPU (it may have moved).
        struct PendingRaycast { shaderio::EditorRay Ray; glm::dvec3 Origin{ 0.0 }; RaycastCallback Callback; };
        std::vector<PendingRaycast> m_raycastQueue;
        std::vector<std::vector<RaycastCallback>> m_raycastsInFlight;
        std::vector<nri::Buffer> m_raycastUploadBuffers;
        std::vector<nri::Buffer> m_raycastGpuBuffers;
        std::vector<nri::Buffer> m_raycastBuffers;
        nri::Pipeline m_editorRaycastPipeline;
        std::vector<int32_t> m_SelectedEntityIDs;

        // Render graph texture inspection (editor)
        nri::Pipeline m_textureInspectPipeline{};
        std::array<nri::Pipeline, 5> m_instanceCullingPipelines; // cull, count, offset, write, late
        nri::Pipeline m_hiZBuildPipeline{};
        nri::Pipeline m_rrGuidesPipeline{}; // DLSS Ray Reconstruction albedo guides
        nri::Pipeline m_taaPipeline{};      // TAA.slang
        bool m_taaEnabled = true;
        uint32_t m_taaHistoryIndex = 0; // the history the next TAA pass reads
        bool m_taaRanLastFrame = false; // its history is last frame's (else it starts over)
        TextureInspection m_textureInspection;
        NriTexture m_inspectionImage = nullptr;
        RGTextureKey m_inspectedTextureKey;
        std::vector<nri::Buffer> m_inspectionProbeBuffers; // per frame slot, 1x1 RGBA32F readback
        std::vector<uint8_t> m_inspectionProbePending;                     // per frame slot
        glm::vec4 m_inspectionProbeValue{ 0.0f };
        bool m_inspectionProbeValid = false;

        // Textures
        Ref<Texture2D> m_textureResource;
        Ref<Texture2D> m_textureResource2;
        Ref<Texture2D> m_textureResource3;
        uint32_t mipLevels;

        // Animations
        std::vector<glm::mat4> m_boneMatrices;
        // This frame's morph target weights (per deformed instance with morph targets: one per target), uploaded like the bones.
        std::vector<float> m_morphWeights;
        std::vector<nri::Buffer> m_morphWeightBuffers;
        std::vector<void*> m_morphWeightBuffersMapped;
        uint64_t m_morphWeightBufferCapacity = 0;
        std::vector<nri::Buffer> m_boneBuffers;
        std::vector<void*> m_boneBuffersMapped;
        uint64_t m_BoneBufferCapacity = 0;

        struct SkinningLayoutEntry
        {
            uint32_t instanceSlot = 0;
            uint32_t sourceVertexOffset = 0;
            uint32_t destinationVertexOffset = 0;
            uint32_t vertexCount = 0;
            bool operator==(const SkinningLayoutEntry&) const = default;
        };
        std::vector<shaderio::SkinningWorkItem> m_skinningWorkItems;
        std::vector<SkinningLayoutEntry> m_skinningLayout;
        std::vector<nri::Buffer> m_skinnedVertexBuffers;
        std::vector<nri::Buffer> m_skinningWorkItemBuffers;
        std::vector<void*> m_skinningWorkItemBuffersMapped;
        uint64_t m_skinnedVertexBufferCapacity = 0;
        uint64_t m_skinningWorkItemBufferCapacity = 0;
        bool m_hasSkinnedVertexHistory = false;
        bool m_skinnedVertexHistoryValid = false;

        void updateBoneBuffer(uint32_t currentImage);
        void updateParticleBuffer(uint32_t currentImage);
        void createBoneBuffer(uint64_t size);
        void createMorphWeightBuffers(uint64_t size);
        void updateMorphWeightBuffer(uint32_t currentImage);
        void createSkinningBuffers(uint64_t skinnedVertexSize, uint64_t workItemSize);
        // World Position Offset in the ray tracing scene (material graph step 4c part 4): the instances a graph moves, their work items for
        // the Ray Tracing Offset pass (RayTracingOffset.slang's graph variant) and the per-frame buffers; false when there is nothing to
        // move this frame. `skinningReady`: compute skinning runs this frame (a skinned instance starts from its skinned vertices).
        bool updateRayTracingOffsetLayout(uint32_t currentImage, bool skinningReady);
        void addRayTracingOffsetPass();
        struct RayTracingOffsetEntry
        {
            uint32_t instanceSlot = 0;
            uint32_t destinationVertexOffset = 0;
            uint32_t vertexCount = 0;
            bool skinned = false;
        };
        std::vector<uint32_t> m_rayTracingOffsetSlots;               // (scratch: GpuScene::GetVertexOffsetInstances)
        std::vector<RayTracingOffsetEntry> m_rayTracingOffsetLayout; // by slot
        std::vector<shaderio::RayTracingOffsetWorkItem> m_rayTracingOffsetWorkItems;
        std::vector<nri::Buffer> m_rayTracingOffsetVertexBuffers;   // SkinnedVertex, one per frame in flight
        std::vector<nri::Buffer> m_rayTracingOffsetWorkItemBuffers;
        std::vector<void*> m_rayTracingOffsetWorkItemBuffersMapped;
        uint64_t m_rayTracingOffsetVertexCapacity = 0;
        uint64_t m_rayTracingOffsetWorkItemCapacity = 0;
        nri::Pipeline m_rayTracingOffsetGraphPipeline; // (RayTracingOffsetMaterialGraph.slang; swapped with the G-buffer resolve's variant)

        // Meshes
        // Buffers, assets and geometry ranges wait here until no frame in flight can reference them (§5.8.4).
        // Guarded: an asset destructor queues its geometry, and the last reference to an asset can be dropped on any
        // thread (loader tasks included), while the main thread drains at the frame sync point.
        std::vector<DeferredRelease> m_deferredReleases;
        std::mutex m_deferredReleasesMutex;
        void deferTextureRelease(Ref<Texture2D> texture);

        // Unified geometry streams (§5.8.2): one buffer each, sub-allocated per mesh, addressed by offset.
        GeometryArena m_vertexStream; // shaderio::PackedVertex
        // Bone influences (shaderio::SkinVertex) of skinned meshes, at their vertices' own element ranges (GeometryArena::Reserve).
        GeometryArena m_skinStream;
        GeometryArena m_colorStream; // packed vertex colors, mirroring the vertex stream (only meshes with colors reserve their range)
        GeometryArena m_morphRangeStream; // GpuMorphRange per vertex of a mesh with morph targets, mirroring the vertex stream
        GeometryArena m_morphDeltaStream; // GpuMorphDelta, a range per mesh with morph targets
        GeometryArena m_meshletDrawStream;
        GeometryArena m_meshletBoundsStream;
        GeometryArena m_meshletVertexStream;
        GeometryArena m_meshletTriangleStream;
        GeometryArena m_rtIndexStream;
        MemoryBudget m_memoryBudget;
        std::vector<MeshBLAS> m_meshBLASes;
        std::vector<uint32_t> m_freeBLASIds;
        // What builds each BLAS again after an eviction (by BLAS id; ranges, not addresses: streams can grow).
        struct BlasSource
        {
            uint32_t meshSlot = UINT32_MAX;
            GeometryRange vertices;
            GeometryRange indices;
            bool isOpaque = true;
            bool valid = false;   // the mesh is loaded
            bool evicted = false; // its BLAS is freed until a traced instance needs it
            uint32_t streamingId = UINT32_MAX; // streamed geometry (§5.7.2): built from its leaf cut instead
            bool fastBuild = false;
        };
        std::vector<BlasSource> m_blasSources;
        uint32_t m_evictedBlasCount = 0;
        uint64_t m_memorySampleCount = 0;   // updateMemoryBudget calls
        uint64_t m_blasEvictionSample = ~0ull; // the sample the last eviction pass judged (one pass per fresh measurement)
        static constexpr uint64_t BlasEvictionFrames = 300;
        bool m_rtCullingEnabled = true;
        bool m_asyncComputeEnabled = true;
        float m_rtCullRadiusMeters = 300.0f;
        float m_rtCullAngleDegrees = 1.0f;

        struct AnimatedBLAS
        {
            MeshBLAS Resource;
            uint32_t meshSlot = UINT32_MAX;
            uint32_t vertexCount = 0;
            uint32_t indexOffset = 0;
            uint32_t triangleCount = 0;
            uint64_t buildScratchSize = 0;
            uint64_t updateScratchSize = 0;
            bool isOpaque = true;
            bool built = false;
            bool active = false;
        };
        struct AnimatedBLASUpdate
        {
            uint32_t instanceSlot = UINT32_MAX;
            ASBuildDesc desc;
            bool rebuild = false;
        };
        std::vector<AnimatedBLAS> m_animatedBLASes; // indexed by GPU scene instance slot
        std::vector<AnimatedBLASUpdate> m_animatedBLASUpdates;
        nri::Buffer m_animatedBLASScratch;
        uint64_t m_animatedBLASScratchCapacity = 0;

        // Uploads run on the transfer queue (§5.11.4); frames wait on the GPU for what they read.
        UploadManager m_uploads;

        // A mesh draws once its geometry is copied and is ray traced once its BLAS is built: builds wait here and run
        // in frames under a primitive budget, on the graphics queue (transfer queues cannot build acceleration
        // structures). Ranges, not addresses: a stream can grow before the build is recorded.
        struct BlasBuild
        {
            uint32_t blasId = UINT32_MAX;
            uint32_t meshSlot = UINT32_MAX;
            GeometryRange vertices;
            GeometryRange indices;
            bool isOpaque = true;
            // Streamed geometry (§5.7.2): the leaf cut is taken when the build is recorded (GeometryStreamer::PrepareBlasBuild), into a
            // new structure; its indices address the whole vertex stream.
            uint32_t streamingId = UINT32_MAX;
            bool absolute = false; // indices into the whole vertex stream (vertices unused)
            uint32_t maxVertex = 0; // absolute: the highest vertex the indices reach
            bool fastBuild = false; // MeshData::FastBuildBlas: PREFER_FAST_BUILD, no compaction
        };
        std::vector<BlasBuild> m_blasBuilds;
        nri::Buffer m_blasScratch; // shared by the builds of one frame, recorded one after another
        // Bounds each frame's build work while a large load streams in (one submission building thousands of BLAS
        // could exceed the driver timeout). 2M made a 42 ms GPU frame on Bistro (RTX, Release); a quarter keeps a
        // loading frame near a normal one and Bistro still ray traces within ~15 frames.
        static constexpr uint64_t BlasBuildPrimitivesPerFrame = 500'000;

        // BLAS compaction (§5.14, NVIDIA RT best practices): a frame's builds write their compacted sizes into its slot's
        // query pool; once the slot is done the compacted structures are created, and the next BLAS pass copies each BLAS
        // into its compacted one and hands the old one to the deferred release.
        struct BlasCompactionQuery
        {
            uint32_t blasId = UINT32_MAX;
            uint32_t meshSlot = UINT32_MAX;
            uint64_t serial = 0;
        };
        struct BlasCompaction
        {
            uint32_t blasId = UINT32_MAX;
            uint32_t meshSlot = UINT32_MAX;
            MeshBLAS compacted;
        };
        static constexpr uint32_t BlasCompactionQueriesPerFrame = 1024; // also caps the builds of one frame
        std::vector<nri::QueryPool> m_blasCompactionQueryPools; // per frame slot
        std::array<std::vector<BlasCompactionQuery>, MAX_FRAMES_IN_FLIGHT> m_blasCompactionQueries;
        std::vector<BlasCompaction> m_blasCompactions;
        uint64_t m_blasSerial = 0;
        ASBuildDesc blasBuildDesc(const BlasBuild& build) const;
        // --- Hardware Ray Tracing: Scene TLAS ---
        void updateSceneAccelerationStructure(uint32_t currentFrameIndex);
        void BuildSceneAccelerationStructure(nri::CommandBuffer& cmd);

        bool m_rayTracingEnabled = false; // this frame: asked for, available and prepared (applyRayTracingState)
        bool m_rayTracingWanted = false;
        bool m_pathTracingWanted = false;
        bool m_rayTracingSupported = false; // the graphics card's ray queries
        bool m_rayTracingAllowed = true;    // the project's setting
        bool m_rayTracingReady = false;     // every pipeline it needs is there; until then only prepareRayTracing's threads touch them
        bool m_rayTracingFailed = false;    // they could not be built: not tried again
        struct RayTracingPreparation // prepareRayTracing: what it was begun for, and what it built
        {
            std::future<void> Task;
            std::chrono::steady_clock::time_point Began;
            bool GraphMasks = false;
            uint64_t GraphMasksHash = 0;
            bool Voxels = false;
            bool VoxelWorld = false;
            uint64_t CustomLitVersion = 0;
            RayTracingPassPipelines Passes;
            nri::Pipeline CustomLit;
            nri::Pipeline TransparentLitCustom;
        };
        std::unique_ptr<RayTracingPreparation> m_rayTracingPreparation;
        // A ray traced quality preset picked before ray tracing is prepared: the picture keeps the one it has and changes once, complete.
        RenderQuality m_appliedQuality = RenderQuality::Custom; // the preset picked last (GetCurrentQuality)
        RenderQuality m_qualityWhenReady = RenderQuality::Custom;
        ProjectRendererSettings m_settingsWhenReady;
        bool m_rayTracingShadows = false;
        bool m_rayTracingReflections = false;
        bool m_pathTracingEnabled = false;
        bool m_pathTracingAccumulation = false;

        nri::AccelerationStructure m_sceneTLAS;
        nri::Buffer m_tlasBuffer;
        nri::Buffer m_tlasScratchBuffer;
        std::vector<nri::Buffer> m_rtInstanceBuffers; // per frame slot, written when this frame builds
        uint32_t m_sceneTLASCapacity = 0;
        uint32_t m_tlasHeapIndex = 0;
        uint32_t m_tlasHeapSlot = ~0u;
        bool m_hasTLASBuild = false;
        bool m_tlasNeedBuild = true; // sticky until a build is recorded (also while ray tracing is off)
        ASBuildDesc m_tlasBuildDesc{};

        // GPU scene and the draw list every view culls (instance slots in bucket order, uploaded per frame slot when changed)
        GpuScene m_gpuScene;
        uint64_t m_gpuSceneOwner = 0;
        std::vector<int32_t> m_invalidatedMeshEntities;
        bool m_gpuMaterialsDirty = false;
        std::vector<uint32_t> m_drawList;
        std::array<uint32_t, RenderBucketCount + 1> m_drawBucketStarts{};
        uint64_t m_DrawListBufferCapacity = 0;
        std::vector<nri::Buffer> m_drawListBuffers;
        std::array<bool, MAX_FRAMES_IN_FLIGHT> m_drawListStale{};

        // GPU culling: settings, the camera view's cull parameters and its visible counts (read back a frame late), per
        // frame slot
        bool m_instanceCullingEnabled = true;
        bool m_occlusionCullingEnabled = true;
        uint32_t m_meshletCulling = 0;
        std::vector<nri::Buffer> m_cullViewBuffers;
        std::vector<nri::Buffer> m_cullStatsBuffers;
        std::array<bool, MAX_FRAMES_IN_FLIGHT> m_cullStatsPending{};

        // Texture streaming feedback (§5.12): cleared each frame, written by the G-buffer and transparent passes, read back
        // per frame slot into m_mipFeedback.
        // The mip feedback (MipFeedbackSlots entries) and after it the virtual texture tile requests (VirtualTextureFeedback).
        static constexpr uint64_t MipFeedbackBytes = sizeof(uint32_t) * shaderio::MipFeedbackSlots + sizeof(shaderio::VirtualTextureFeedback);
        nri::Buffer m_mipFeedbackBuffer;
        std::vector<nri::Buffer> m_mipFeedbackReadback;
        std::array<bool, MAX_FRAMES_IN_FLIGHT> m_mipFeedbackPending{};
        std::vector<uint32_t> m_mipFeedback;
        uint64_t m_mipFeedbackSerial = 0;

        bool m_dlssCameraWarned = false; // addDLSSPass: a degenerate camera was reported (until it is fine again)

        // Cluster LOD (§5.7), and what the visibility passes drew with it: cleared each frame, read back per frame slot.
        float m_lodErrorPixels = 1.0f;
        bool m_lodFullDetail = false;
        float m_previousTimeSeconds = -1.0f;
        bool m_rayTracingGraphMasks = false;       // updateRayTracingGraphMasks: the ray tracing passes run their graph variants
        uint64_t m_rayTracingGraphMasksHash = 0;   // rayTracingGraphsHash() when they were created // UniformBufferObject::previousTimeSeconds (a World Position Offset's motion vectors)
        nri::Buffer m_clusterStatsBuffer;
        std::vector<nri::Buffer> m_clusterStatsReadback;
        std::array<bool, MAX_FRAMES_IN_FLIGHT> m_clusterStatsPending{};
        shaderio::ClusterStats m_clusterStats{};

        // Geometry streaming (§5.7.2). The page table (GpuGeometryPage per page of every streamed mesh) is a geometry stream too.
        friend class GeometryStreamer;
        GeometryArena m_geometryPageStream;
        // Changes the streamer makes to the draw stream and the page table, recorded by the frame (addGeometryPagesUpdatePass):
        // gathered here, copied into the frame slot's staging buffer once the slot is free.
        // Virtual textures (§5.12.2) change their page tables and descriptors the same way.
        enum class GeometryPatchTarget : uint8_t { Draws, Pages, VirtualPages, VirtualTextures };
        struct GeometryPatch
        {
            GeometryPatchTarget Target = GeometryPatchTarget::Draws;
            uint64_t Destination = 0; // bytes into the target buffer
            uint64_t Source = 0;      // bytes into m_geometryPatchData
            uint64_t Size = 0;
        };
        void stageGeometryPatch(GeometryPatchTarget target, uint64_t destination, const void* data, uint64_t size);
        // Into the frame slot's staging buffer (after its previous submission finished).
        void prepareGeometryPatches(uint32_t frameSlot);
        std::vector<uint8_t> m_geometryPatchData;
        std::vector<GeometryPatch> m_geometryPatches;
        std::array<nri::Buffer, MAX_FRAMES_IN_FLIGHT> m_geometryPatchStaging;
        std::array<std::vector<nri::BufferCopyRegion>, MAX_FRAMES_IN_FLIGHT> m_geometryDrawPatchRegions;
        std::array<std::vector<nri::BufferCopyRegion>, MAX_FRAMES_IN_FLIGHT> m_geometryPagePatchRegions;
        std::array<std::vector<nri::BufferCopyRegion>, MAX_FRAMES_IN_FLIGHT> m_virtualPagePatchRegions;
        std::array<std::vector<nri::BufferCopyRegion>, MAX_FRAMES_IN_FLIGHT> m_virtualTexturePatchRegions;
        nri::Buffer m_geometryFeedbackBuffer;
        std::vector<nri::Buffer> m_geometryFeedbackReadback;
        std::array<bool, MAX_FRAMES_IN_FLIGHT> m_geometryFeedbackPending{};
        nri::Pipeline m_geometryFeedbackPipeline;
        nri::Pipeline m_clusterIndicesPipeline;
        // Per frame slot: the cluster index jobs of the streamed BLAS builds recorded in it.
        std::array<nri::Buffer, MAX_FRAMES_IN_FLIGHT> m_clusterIndexJobBuffers;
        GeometryStreamer m_geometryStreamer{ *this };

        // Streaming virtual textures (§5.12.2): the page table (uint per entry of every virtual texture), the frame each entry was last
        // requested (written by the feedback), and a GpuVirtualTexture per material texture slot. Made with the first virtual texture.
        friend class VirtualTextureStreamer;
        nri::Buffer m_virtualPageTable;
        nri::Buffer m_virtualTileStamps;
        nri::Buffer m_virtualTextureTable;
        VirtualTextureStreamer m_virtualTextures{ *this };
        uint32_t m_visibleInstanceCount = 0;
        uint32_t m_lateCandidateCount = 0;
        uint32_t m_lateDrawnCount = 0;
        uint32_t m_visibleTriangleCount = 0;

        uint32_t frameIndex = 0;
        // Alive from the swapchain to finishStartup (destroyed first in ~Renderer: it uses the device and the swapchain).
        std::unique_ptr<StartupScreen> m_startupScreen;

        bool framebufferResized = false;
        // Debounces OS window-resize-driven swapchain recreation the same way m_viewportResizePending
        // debounces the editor's viewport panel (see that member's comment) -- SDL fires a resize event
        // per pixel during a live window-border drag, and recreateSwapChain() rebuilds the whole
        // G-buffer/ShadowMask/NRD-reinit/DDGI/ReSTIR resource stack, so reacting to every event tanks
        // perf. present() returning ResizeRequired still forces an immediate recreate regardless of this
        // timer -- this only debounces the proactive path driven by resizeWindow()'s SDL event handler.
        std::chrono::steady_clock::time_point m_lastWindowResizeRequestTime{};

        // Outline
        std::vector<nri::Buffer> m_selectedEntityIDBuffers;
        std::vector<void*> m_selectedEntityIDBuffersMapped;
        nri::Pipeline m_outlinePipeline{};
        // Selection mask (SelectionMask.slang): the selected instances' GPU scene slots for this frame slot (the task stage
        // reads them as its draw list) and one direct draw per slot.
        nri::Pipeline m_selectionMaskPipeline{};
        nri::Pipeline m_editorProxyPipeline{}; // EditorProxy.slang (post-tonemap constant studio-lit editor meshes)
        nri::Pipeline m_stableEntityDepthPipeline{}; // EditorStableDepth.slang
        std::vector<nri::Buffer> m_selectionInstanceBuffers;
        std::vector<void*> m_selectionInstanceBuffersMapped;
        std::vector<uint32_t> m_selectionTaskGroups; // per selected instance: task workgroups to cover its meshlets
        std::vector<nri::Buffer> m_editorProxyInstanceBuffers;
        std::vector<void*> m_editorProxyInstanceBuffersMapped;
        std::vector<uint32_t> m_editorProxyTaskGroups;

        void createOutlinePipeline(bool forceCompile = false);
        void createSelectionMaskPipeline(bool forceCompile = false);
        void createEditorProxyPipeline(bool forceCompile = false);
        void createStableEntityDepthPipeline(bool forceCompile = false);

        // PBR stuff
        Ref<Texture2D> m_environmentCubemap;
        std::filesystem::path m_environmentPath;
        float m_environmentRotation = 0.0f;
        // A new angle for the same map waits until it holds still (dragging it would reload and refilter every frame).
        bool m_environmentRotationPending = false;
        float m_pendingEnvironmentRotation = 0.0f;
        std::chrono::steady_clock::time_point m_environmentRotationChanged{};
        nri::Pipeline m_skyboxPipeline{};
        nri::Pipeline m_lightShapesPipeline{}; // LightShapes.slang: the rect lights' faces
        uint32_t m_rectLightCount = 0; // in this frame's light buffer
        Ref<Texture2D> m_irradianceCubemap;
        Ref<Texture2D> m_prefilteredEnvMap;
        uint32_t prefilterCubeMipLevels = 0;
        Ref<Texture2D> m_brdfLUT;

        // Procedural sky: the settings the environment shows, and the newest request waiting for its rebuild.
        // IBL filters (IrradianceConvolution / PrefilterEnv.slang), created once: for an HDR map and the procedural sky.
        nri::Pipeline m_irradiancePipeline{};
        nri::Pipeline m_prefilterPipeline{};

        // Procedural sky (SkyAtmosphere.slang): while it is the environment its textures stay (the environment, irradiance and
        // pre-filtered cubemaps, smaller than an HDR map's: the sky is smooth) and a frame whose settings changed rewrites
        // them in addProceduralSkyPass. The two atmosphere LUTs only change with the atmosphere, not with the sun.
        nri::Pipeline m_skyTransmittancePipeline{};
        nri::Pipeline m_skyMultiScatteringPipeline{};
        nri::Pipeline m_skyCubemapPipeline{};
        nri::Pipeline m_skyAerialPerspectivePipeline{};
        nri::Pipeline m_skyDownsamplePipeline{};
        nri::Pipeline m_skyCloudShadowPipeline{};
        nri::Pipeline m_skyHorizonBandPipeline{};
        nri::Pipeline m_skyCloudShapeNoisePipeline{};   // the cloud noise, written when the sky is made
        nri::Pipeline m_skyCloudDetailNoisePipeline{};
        nri::Pipeline m_skyCloudWeatherPipeline{};
        // The sky near the horizon at ~4x the cubemap's resolution, for the skybox (shaderIO.h SkyHorizonBand*), and its storage slot.
        Ref<Texture2D> m_skyHorizonBand;
        uint32_t m_skyHorizonBandStorageSlot = ~0u;
        // Cloud noise (CloudNoise.slang), made once when the sky is created: shape and detail 3D noise as 2D arrays, weather.
        Ref<Texture2D> m_skyCloudShape;
        Ref<Texture2D> m_skyCloudDetail;
        Ref<Texture2D> m_skyCloudWeather;
        Ref<Texture2D> m_skyAerialPerspective; // camera volume, rewritten every frame the scene is lit by deferred lighting
        // The clouds' shadow map, one per frame in flight (a frame writes its own while the one before may still read its), and
        // their storage slots.
        std::array<Ref<Texture2D>, MAX_FRAMES_IN_FLIGHT> m_skyCloudShadow;
        std::array<uint32_t, MAX_FRAMES_IN_FLIGHT> m_skyCloudShadowStorageSlots{};
        Ref<Texture2D> m_skyTransmittanceLut;
        Ref<Texture2D> m_skyMultiScatteringLut;
        // Storage slots: [transmittance, multiple scattering, environment mips..., irradiance mips..., prefiltered mips...,
        // aerial perspective].
        std::vector<uint32_t> m_skyStorageSlots;
        // SetPreviewEnvironment's sky: its LUTs and cubes, their storage slots (RecordSkyUpdate's order); Ready once rendered.
        struct PreviewEnvironment
        {
            Ref<Texture2D> TransmittanceLut;
            Ref<Texture2D> MultiScatteringLut;
            Ref<Texture2D> Environment;
            Ref<Texture2D> Irradiance;
            Ref<Texture2D> Prefiltered;
            std::vector<uint32_t> StorageSlots;
            SkyAtmosphereSettings Settings;
            bool Dirty = false;
            bool Ready = false;
            bool LutsDirty = true; // the atmosphere changed (a moving sun alone keeps the LUTs)
            // SetPreviewSceneEnvironment's file (none: the procedural sky): the image as loaded (a panorama, or a cube: MapIsCube),
            // turned by MapRotation (radians) when it is converted into Environment.
            std::filesystem::path MapPath;
            Ref<Texture2D> Map;
            bool MapIsCube = false;
            float MapRotation = 0.0f;
        };
        // Its textures, once (SetPreviewEnvironment, SetPreviewSceneEnvironment).
        void createPreviewEnvironmentResources(PreviewEnvironment& preview);
        void addPreviewEnvironmentPass(PreviewEnvironment& preview, const char* name);
        PreviewEnvironment m_previewEnvironment;      // the thumbnails' (and the previews without a scene)
        PreviewEnvironment m_previewSceneEnvironment; // the asset windows' preview scene (SetPreviewSceneEnvironment)
        nri::Pipeline m_previewEquirectPipeline;      // EquirectToCubemap.slang: a panorama into the scene environment's cube
        nri::Pipeline m_previewCubeResamplePipeline;  // CubemapResample.slang: a DDS cubemap into it
        HeightFogSettings m_heightFog;
        WaterSettings m_water;
        bool m_proceduralSkyActive = false;
        bool m_skyLutsDirty = false;
        bool m_skyDirty = false;
        SkyAtmosphereSettings m_proceduralSky;
        // Wind and viewer height re-render the sky in slices (addProceduralSkyPass): the cycle's stage (-1: none running), what
        // it renders, and the wind offset / height last rendered.
        int m_skySliceStage = -1;
        shaderio::PushConstantSkyAtmosphere m_skyCyclePush{};
        glm::vec2 m_skyWindOffsetKm{ 0.0f };
        glm::vec2 m_skyRenderedWindOffsetKm{ 0.0f };
        float m_skyRenderedAltitudeKm = 0.0f;
        std::chrono::steady_clock::time_point m_skyLastUpdateTime{};

        // Lighting
        std::vector<shaderio::LightData> m_lightBufferObjects;
        std::vector<float> m_lightVolumetricScattering; // of each of them, for the volumetric fog
        std::vector<nri::Buffer> m_lightBuffers;
        std::vector<void*> m_lightBuffersMapped;
        // The light grid (LightGrid.h): which lights reach which part of the camera's view, one buffer per frame slot.
        LightGrid m_lightGrid;
        std::array<nri::Buffer, MAX_FRAMES_IN_FLIGHT> m_lightGridBuffers;
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_lightGridBuffersMapped{};
        bool m_lightGridEnabled = true;
        uint64_t m_LightBufferCapacity = 0;
        // The path tracer's emissive lights (GpuScene::CollectEmissiveLights), one host-visible buffer per frame in flight.
        std::vector<shaderio::EmissiveLightInstance> m_emissiveLights;
        std::array<nri::Buffer, MAX_FRAMES_IN_FLIGHT> m_emissiveLightBuffers;
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_emissiveLightBuffersMapped{};
        uint64_t m_emissiveLightBufferCapacity = 0;
        // The emissive lights' local grid (EmissiveLightGrid.slang), rebuilt every frame the emissive lights are sampled.
        nri::Buffer m_emissiveGridBuffer;
        nri::Pipeline m_emissiveGridPipeline;
        // The path tracer's emissive triangle lights (EmissiveLightGrid.slang): their records and the running sum of their power.
        nri::Buffer m_emissiveTriangleBuffer;
        nri::Buffer m_emissiveTriangleCdfBuffer;
        nri::Buffer m_emissiveEmitterListBuffer{}; // the emitting triangles (EmissiveLightGrid.slang scanMain; RTXDI's triangle lights)
        uint32_t m_emissiveTriangleCapacity = 0;
        nri::Pipeline m_emissiveTrianglesPipeline;
        nri::Pipeline m_emissiveScanPipeline;

        // Temporal & Motion Vector State
        glm::mat4 m_prevView = glm::mat4(1.0f);
        glm::mat4 m_prevNonJitteredProj = glm::mat4(1.0f);
        glm::mat4 m_currentNonJitteredProj = glm::mat4(1.0f);
        glm::mat4 m_currentView = glm::mat4(1.0f);
        // Large world coordinates: the GPU's world space is relative to this (GetRenderOrigin). Moved by updateRenderOrigin, which
        // carries every piece of temporal state that holds a position over to the new origin.
        glm::dvec3 m_renderOrigin{ 0.0 };
        void updateRenderOrigin(const glm::dvec3& cameraWorld);
        glm::vec3 m_prevPrevCameraWorldPos = glm::vec3(0.0f);
        glm::vec3 m_prevCameraWorldPos = glm::vec3(0.0f);
        glm::vec3 m_currentCameraWorldPos = glm::vec3(0.0f);
        uint64_t m_sceneFrameCounter = 0;
        uint64_t m_lastSceneFrameCounter = UINT64_MAX;
        bool m_isFirstFrame = true;

        bool m_cameraJitterEnabled = false;
        bool m_stableEditorDepth = true;
        uint32_t m_jitterPhase = 0;
        glm::vec2 m_currentJitter = glm::vec2(0.0f);
        glm::vec2 m_prevJitter = glm::vec2(0.0f);
        
        // DLSS Super Resolution
        bool m_dlssEnabled = false;
        // RTXPT realtime defaults to DLSS-RR at Balanced resolution. DLSS itself remains opt-in in Nox.
        nri::UpscalerMode m_dlssMode = NRI_UPSCALER_MODE_BALANCED;
        nri::UpscalerModel m_dlssModel = NRI_UPSCALER_MODEL_BEST;
        bool m_pendingRenderResolutionUpdate = false;
        bool m_dlssRayReconstructionEnabled = true;

        // Live viewport-panel resize debounce: EditorLayer calls onViewportSizeChange() every frame the
        // ImGui panel's pixel size differs from ours, which during a drag is every single frame. Applying
        // applyRenderResolution() (full G-buffer/ShadowMask/NRD-reinit/DDGI/ReSTIR resource rebuild + a
        // GPU waitIdle) on every one of those tanks perf and spams NRD reinit logs. Instead we record the
        // latest requested size and only actually apply it once no new request has arrived for a short
        // settle window (see applyPendingRenderResolutionIfNeeded()).
        nri::Extent2D m_pendingViewportSize{};
        bool m_viewportResizePending = false;
        std::chrono::steady_clock::time_point m_lastViewportResizeRequestTime{};

        // Camera Cache (Reverse-Z: no far clip)
        glm::vec3 m_cameraPosition{0.0f};
        glm::vec3 m_cameraUp{0.0f, 1.0f, 0.0f};
        glm::vec3 m_cameraRight{1.0f, 0.0f, 0.0f};
        glm::vec3 m_cameraForward{0.0f, 0.0f, -1.0f};
        float m_cameraNear = 0.1f;
        float m_cameraFOV = 30.0f;
        nri::Upscaler m_dlssSR{};
        nri::Upscaler m_dlssRR{};
        std::optional<nri::UpscalerType> m_upscalerSRType;
        std::optional<nri::UpscalerType> m_upscalerRRType;
        nri::Denoiser m_denoiser{};
        NoxUI::UIDrawList m_uiDrawList;
        struct GameUILayer
        {
            const NoxUI::UIDrawList* DrawList = nullptr;
            UIScreenEffect Effect;
        };
        std::vector<GameUILayer> m_gameUILayers;
        std::vector<std::unique_ptr<NoxUI::UIDrawList>> m_gameUILists; // the shared layers' (kept from frame to frame), the first m_gameUIListsUsed of them
        size_t m_gameUIListsUsed = 0;
        nri::Pipeline m_uiEffectDownPipeline; // UIScreenEffect.slang: the layer halved (glow and shade)
        nri::Pipeline m_uiEffectPipeline;     // ... the layer over the screen
        std::vector<WorldUISurface> m_worldUISurfaces;
        bool m_noxUIInitialized = false;
        // The UI glyph cache's atlas (RendererGlyphAtlas.cpp): R8, created on first use. uploadGlyphAtlas copies the glyphs rasterized
        // since the last call (true when it recorded copies); resetGlyphAtlasIfFull empties a full atlas between frames.
        Ref<Texture2D> m_glyphAtlas;
        bool uploadGlyphAtlas();
        void resetGlyphAtlasIfFull();
    };
}

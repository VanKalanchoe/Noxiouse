#pragma once
#ifndef GLM_FORCE_RADIANS
#define GLM_FORCE_RADIANS
#endif
#ifndef GLM_FORCE_DEPTH_ZERO_TO_ONE
#define GLM_FORCE_DEPTH_ZERO_TO_ONE
#endif
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/hash.hpp>

namespace shaderio // Shader IO namespace -- shared layout between C++ and shaders
{
    using namespace glm; // GLSL-style types without the glm:: prefix inside the namespace
    #include "shaderIO.h"
}

#include <array>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_map>
#include <vector>

#include <NRIHPP/NRIExtensions.hpp>
#include "NoxCore/Utils/NOXWatcher.h"
#include "EditorCamera.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Asset/TextureImporter.h"

constexpr int MAX_FRAMES_IN_FLIGHT = 2; // currently in swapchainvk and devicevk headers seperate combine them in the future

namespace Nox
{
    struct RendererContext
    {
        nri::Device& device;
        nri::ShaderCompiler& shaderCompiler;
        Utils::NOXWatcher& fileWatcher;
        Ref<Texture2D>& whiteTexture;
        
        std::function<nri::CommandBuffer()> beginSingleTimeCommands;
        std::function<void(nri::CommandBuffer&&)> endSingleTimeCommands;
        std::function<uint64_t(const nri::Buffer&)> bufferReadRef;
        std::function<uint64_t(const nri::Buffer&)> bufferWriteRef;
        std::function<void(const nri::Buffer&)> releaseBufferRefs; // before a buffer that had one of the two is destroyed
    };

    // Where something 2D is in the drawing order: the sorting layer, the order in it, then what is sorted by Y (the lower on the screen
    // in front; all of it in front of what is not sorted by Y), then z, then who came first.
    struct Sort2D
    {
        int32_t Layer = 0; // -16..15
        int32_t Order = 0;
        bool ByY = false;
        float Y = 0.0f; // render space
    };

    // A picture, or a rectangle of one colour (no texture).
    struct SpriteDrawParams
    {
        glm::mat4 Transform{ 1.0f }; // to render space (Renderer::ToRenderSpace)
        glm::vec2 Size{ 1.0f };      // in the transform's space
        glm::vec2 Pivot{ 0.5f };     // the point of it at the transform's origin: 0,0 bottom left .. 1,1 top right
        const Texture2D* Texture = nullptr;
        glm::vec4 Region{ 0.0f };    // pixels of the texture: x, y from the top left, width, height; no size: all of it
        SpriteDrawMode Mode = SpriteDrawMode::Simple;
        glm::vec2 DrawnPixels{ 0.0f }; // Sliced / Tiled: Size in pixels of the texture; 0: as large as the region
        glm::vec4 SliceBorder{ 0.0f }; // Sliced: left, top, right, bottom in pixels
        bool FlipH = false;
        bool FlipV = false;
        glm::vec4 Color{ 1.0f }; // multiplied with the texture (linear, as every colour of the engine)
        glm::vec4 Flash{ 0.0f }; // a colour the picture turns into, alpha: how far
        SpriteFilter Filter = SpriteFilter::ProjectDefault;
        SpriteBlend Blend = SpriteBlend::Alpha;
        bool Unlit = false; // no 2D lights
        Sort2D Sort;
        int EntityID = -1;
    };

    // A thick line through points: one shape without overlaps, so a translucent one is as dark in its corners as anywhere.
    struct LineStripParams
    {
        glm::mat4 Transform{ 1.0f }; // the points' space to render space
        float StartWidth = 1.0f;
        float EndWidth = 1.0f;
        glm::vec4 StartColor{ 1.0f };
        glm::vec4 EndColor{ 1.0f };
        bool Closed = false;
        bool RoundJoints = true; // else mitred corners
        const Texture2D* Texture = nullptr; // repeated along the line, its height across it
        SpriteFilter Filter = SpriteFilter::ProjectDefault;
        SpriteBlend Blend = SpriteBlend::Alpha;
        bool Unlit = false;
        Sort2D Sort;
        int EntityID = -1;
    };

    // Tilemaps draw through their own path: tiles are uploaded once as batches (a chunk of a map each) and stay on the GPU, a frame
    // names the ranges of them it draws and what each kind of tile looks like now.
    struct Tile2DInstance
    {
        glm::vec2 Position; // the tile's centre, in the map's space
        uint32_t Tile;      // index into the draw's definitions
        uint32_t Flags;     // shaderio::TILE2D_FLIP_H, _FLIP_V, _TRANSPOSE (transposed first, then flipped)
    };
    static_assert(sizeof(Tile2DInstance) == sizeof(shaderio::GpuTile2D));

    struct Tile2DDefinition
    {
        const Texture2D* Texture = nullptr; // none: such tiles are not drawn
        glm::vec4 Region{ 0.0f };           // pixels: x, y from the top left, width, height
        glm::vec2 Size{ 1.0f };             // in the map's space (a transposed tile's sides swapped)
        glm::vec2 Offset{ 0.0f };           // of the tile's centre
        glm::vec4 Color{ 1.0f };            // multiplied with the draw's
    };

    using Tile2DBatch = uint32_t; // 0: none
    struct Tile2DRange
    {
        Tile2DBatch Batch = 0;
        uint32_t First = 0;
        uint32_t Count = 0;
    };

    struct Tile2DDraw
    {
        glm::mat4 Transform{ 1.0f }; // the map's space to render space
        glm::vec4 Color{ 1.0f };
        SpriteFilter Filter = SpriteFilter::ProjectDefault;
        SpriteBlend Blend = SpriteBlend::Alpha;
        int SortingLayer = 0;
        int OrderInLayer = 0;
        bool SortByY = false;
        float SortY = 0.0f; // render space
        int EntityID = -1;
        std::span<const Tile2DDefinition> Definitions; // read during DrawTiles; draws naming the same span share one copy per frame
        std::span<const Tile2DRange> Ranges;           // drawn in this order
        bool Unlit = false;
    };

    // One light of the frame (Light2DComponent, in render space).
    struct Light2DParams
    {
        Light2DComponent::Kind Type = Light2DComponent::Kind::Point;
        glm::vec2 Position{ 0.0f };
        glm::vec2 Direction{ 0.0f, -1.0f }; // where it shines (Spot, Directional)
        glm::vec3 Color{ 1.0f };            // times the energy; negative: takes light away
        float Radius = 1.0f;
        float InnerRadius = 0.0f;
        float Falloff = 1.5f;
        float SpotAngleDegrees = 60.0f; // the whole cone
        uint32_t LayerMask = ~0u;       // bit = sorting layer + 16
        bool CastShadows = false;
        float ShadowStrength = 1.0f;
        float ShadowSoftness = 0.0f;
    };
    
    class Renderer2D
    {
    public:
        Renderer2D(bool isEditor, RendererContext ctx);
        ~Renderer2D();
        
        // actual Render Path
        bool BeginFrame();
        // frameUniforms: this frame's camera uniforms; the screen-space batch draws with a copy of them whose matrices map
        // output pixels instead. Sorts everything and fills this frame's buffers.
        void Update(uint32_t currentImage, const shaderio::UniformBufferObject& frameUniforms);
        void Flush(nri::CommandBuffer& commandBuffer, const nri::Buffer& currentUniformBuffer, uint32_t frameIndex);
        // The world-space batch alone (no screen-space content) with the given camera uniforms and grid (none when null): the
        // editor's extra views draw the same lines, sprites and text with their own camera (Renderer::addExtraViewPasses).
        void FlushWorld(nri::CommandBuffer& commandBuffer, const nri::Buffer& currentUniformBuffer, uint32_t frameIndex, const shaderio::PushConstantGrid* grid);
        void EndFrame();
        // Anything with a texture in this frame: its pixels say which mips they want (Renderer::addMipFeedbackReadbackPass).
        bool HasPictures() const { return !m_Pictures.empty(); }

        // Screen space: DrawQuad / DrawString calls between these two record positions in output pixels (origin top left,
        // x right, y down; quads and glyphs keep their y-up local axes) and are drawn last, on top of the scene, through a
        // pixel projection instead of the camera. For HUD-like text (the Nox Stats overlay) that must look the same in
        // every view: no camera precision, no ortho depth range, never hidden by geometry. Circles and lines stay world space.
        void BeginScreenSpace(const glm::vec2& outputSize);
        void EndScreenSpace();
        
        // Render Data. The camera the scene is submitted for: what no camera sees is left out, and which z is in front follows from
        // where it looks (forward, render space).
        void BeginScene(const glm::mat4& viewProjection, const glm::vec3& forward);
        void EndScene();
        // Another camera that draws this frame's world-space 2D, too (the editor's extra views). They come after the scene was
        // submitted, so what is left out for them follows from the last frame's, a little wider.
        void AddView(const glm::mat4& viewProjection);
        // Does a rectangle of a transform's space (to render space) lie in the picture of any camera? After BeginScene.
        bool IsVisible(const glm::mat4& transform, const glm::vec2& localMin, const glm::vec2& localMax) const;

        void DrawSprite(const SpriteDrawParams& params);
        // What is drawn between them is one thing in the order, at `sort`, drawn as it came (a particle system, a text).
        void BeginGroup(const Sort2D& sort, float z);
        void EndGroup();
        void DrawLineStrip2D(std::span<const glm::vec2> points, const LineStripParams& params);

        // Tiles. Create / Update may run on the thread that submits the scene, Destroy on the main thread at any time; the frames in
        // flight keep what they draw.
        Tile2DBatch CreateTileBatch(std::span<const Tile2DInstance> tiles);
        void UpdateTileBatch(Tile2DBatch& batch, std::span<const Tile2DInstance> tiles);
        void DestroyTileBatch(Tile2DBatch batch);
        void DrawTiles(const Tile2DDraw& draw); // one thing in the order
        // Expires with the renderer: for owners of batches that may outlive it.
        std::weak_ptr<void> GetLifetime() const { return m_Lifetime; }

        // 2D lighting of this frame: the ambient light turns it on. Lights come before occluders (NeedsOccluders: casts any shadows?).
        void SetAmbientLight(const glm::vec3& ambient);
        void AddLight(const Light2DParams& light);
        bool NeedsOccluders() const { return m_Lighting && m_ShadowLights > 0; }
        // Segments (x0, y0, x1, y1 in the transform's space) that block the lights whose layer mask shares a bit.
        void AddOccluder(const glm::mat4& transform, std::span<const glm::vec4> segments, uint32_t layerMask = ~0u);
        // The frame's shadow rows (after Update): a compute dispatch before the first 2D pass, writing GetShadowBuffer.
        uint32_t GetShadowRowCount() const { return m_ShadowRowCount; }
        const nri::Buffer& GetShadowBuffer() const { return m_ShadowBuffer; }
        void DispatchShadows(nri::CommandBuffer& commandBuffer, uint32_t frameIndex);

        // Unlit, in front of nothing but what came before it at its z: the engine's own quads (UI canvases in the world, the overlay).
        void DrawQuad(const glm::mat4& transform, const glm::vec4& color, int entityID = -1);
        // The texture as it is stored, its first row at the bottom.
        void DrawQuad(const glm::mat4& transform, const Ref<Texture2D>& texture, float tilingFactor = 1.0f, const glm::vec4& tintColor = glm::vec4(1.0f), int entityID = -1);

        void DrawCircle(const glm::mat4& transform, const glm::vec4& color, float thickness = 1.0f, float fade = 0.005f, int entityID = -1,
                        const Sort2D& sort = {}, bool unlit = true);
        
        struct TextParams
        {
            glm::vec4 Color{ 1.0f };
            float Kerning = 0.0f;
            float LineSpacing = 0.0f; // of the font's line height; 0: 1
            glm::vec4 OutlineColor{ 0.0f, 0.0f, 0.0f, 1.0f };
            float OutlineThickness = 0.0f; // 0..1 of the font's distance range
            glm::vec4 BackgroundColor{ 0.0f }; // a rectangle behind the text's bounds (alpha 0: none)
            float BackgroundPadding = 0.1f;    // its margin, in em
            // Which part of each line, and of the whole text, is at the transform's origin.
            TextComponent::HAlign HorizontalAlign = TextComponent::HAlign::Left;
            TextComponent::VAlign VerticalAlign = TextComponent::VAlign::Baseline;
            float WrapWidth = 0.0f; // in the transform's space (a line is 1 high), 0: no wrapping
            bool HardEdges = false; // glyphs without smoothing (pixel fonts)
            bool Unlit = true;
            Sort2D Sort;
        };
        
        // UTF-8. A line is 1 high in the transform's space.
        void DrawString(const std::string& string, Ref<Font> font, const glm::mat4& transform, const TextParams& textParams, int entityID = -1);
        
        void DrawLine(const glm::vec3& p0, const glm::vec3& p1, const glm::vec4& color, int entityID = -1);
        // One pixel wide (DrawLine's are thick): the editor's world grid, measuring lines. Same pass, depth tested.
        void DrawThinLine(const glm::vec3& p0, const glm::vec3& p1, const glm::vec4& color);
        // A thin line drawn with depth testing off, so it stays visible even embedded inside opaque geometry (a physics collider
        // wireframe is usually about the same size as the mesh it wraps, so a depth-tested line would mostly be hidden behind it --
        // UE5/Godot draw collision debug shapes the same "always on top" way).
        void DrawXRayLine(const glm::vec3& p0, const glm::vec3& p1, const glm::vec4& color);
        // The editor's world grid on y = 0 (GridMesh.slang): computed per pixel, so it costs nothing per line. cell = smallest cell size.
        // planeAxis: the plane's normal (1 = the ground, y = 0); focus: where the grid is centered; cameraDistance: how far the camera is
        // from the plane (the ortho size in an ortho view).
        // focus: in the world (double precision); renderOrigin: Renderer::GetRenderOrigin (the grid is drawn relative to it).
        void DrawGrid(const glm::dvec3& focus, const glm::dvec3& renderOrigin, float cell, int planeAxis, float cameraDistance);
        // DrawGrid's numbers without drawing it (an extra view's own grid, Renderer::SubmitExtraView).
        static shaderio::PushConstantGrid MakeGrid(const glm::dvec3& focus, const glm::dvec3& renderOrigin, float cell, int planeAxis,
                                                   float cameraDistance);
        void DrawRect(const glm::vec3& position, const glm::vec2& size, const glm::vec4& color, int entityID = -1);
        void DrawRect(const glm::mat4& transform, const glm::vec4& color, int entityID = -1);
        
    private:
        // A mapped buffer per frame in flight that grows with what a frame needs (Update: the frame's last GPU work is over).
        struct FrameBuffer
        {
            std::array<nri::Buffer, MAX_FRAMES_IN_FLIGHT> Buffers;
            std::array<void*, MAX_FRAMES_IN_FLIGHT> Mapped{};
            std::array<uint64_t, MAX_FRAMES_IN_FLIGHT> Sizes{};
        };
        void* reserve(FrameBuffer& buffer, uint32_t frame, uint64_t bytes, const char* name);
        void upload(FrameBuffer& buffer, uint32_t frame, const void* data, uint64_t bytes, const char* name);
        uint64_t reference(const FrameBuffer& buffer, uint32_t frame) const { return m_context.bufferReadRef(buffer.Buffers[frame]); }

        void createPipelines(bool forceCompile);
        void createScreenUniformBuffers();

        // What a texture is for the 2D shaders, looked up once a frame.
        struct Picture
        {
            uint32_t Index = 0;     // material texture index
            bool Nearest = false;   // what Project Default means for it
            bool Flipped = false;   // imported upside down
            glm::vec2 Size{ 1.0f }; // the picture's, whatever mips are loaded
        };
        const Picture& pictureOf(const Texture2D* texture);
        // A region in pixels (from the top left of the picture) in 0..1 of the texture as it is stored.
        static glm::vec4 regionOf(const Picture& picture, const glm::vec4& pixels);
        static uint32_t filterFlag(const Picture& picture, SpriteFilter filter);
        static uint32_t commonFlags(const Sort2D& sort, SpriteBlend blend, bool unlit);

        // One thing in the drawing order.
        struct Item
        {
            uint64_t Major = 0; // layer, order
            uint32_t Y = 0;
            float Z = 0.0f;
            uint32_t First = 0; // sprites, or the tile draw
            uint32_t Count = 0;
            bool Tiles = false;
            bool Multiply = false;
        };
        struct SortEntry
        {
            uint64_t Major;
            uint64_t Minor;
            uint64_t Item;
        };
        void addItem(const Sort2D& sort, float z, uint32_t first, uint32_t count, bool tiles, bool multiply);
        // The sprite goes to the open group, or is an item of its own.
        void addSprite(const shaderio::GpuSprite2D& sprite, const Sort2D& sort);
        bool isVisible(const glm::vec3& origin, const glm::vec3& axisX, const glm::vec3& axisY) const;
        void sortItems();

        // Tiles on the GPU: pages the batches are placed in.
        struct TilePage
        {
            nri::Buffer Buffer;
            shaderio::GpuTile2D* Mapped = nullptr;
            std::map<uint32_t, uint32_t> Free; // first tile -> count
        };
        struct TilePlace
        {
            uint32_t Page = 0;
            uint32_t First = 0;
            uint32_t Capacity = 0; // 0: none
        };
        struct TileBatchData
        {
            std::vector<Tile2DInstance> Pending; // uploaded by the next Update
            TilePlace Place;
            uint32_t Count = 0;
            bool Dirty = false;
        };
        void uploadTileBatches();
        TilePlace placeTiles(uint32_t count);
        void freeTiles(const TilePlace& place);
        // Neighbours in the order that one draw covers.
        struct Run
        {
            uint32_t First = 0;
            uint32_t Count = 0;
            bool Tiles = false;
            bool Multiply = false;
        };
        void buildRuns(uint32_t frame);
        void buildLighting(uint32_t frame);
        void drawRuns(nri::CommandBuffer& commandBuffer, const shaderio::PushConstantSprite2D& references, std::span<const Run> runs);

        struct TileDrawData
        {
            shaderio::GpuTileDraw2D Draw;
            uint32_t FirstRange = 0;
            uint32_t RangeCount = 0;
        };
        struct DefinitionKey
        {
            const Tile2DDefinition* Data;
            size_t Count;
            SpriteFilter Filter;
            bool operator==(const DefinitionKey&) const = default;
        };
        struct DefinitionKeyHash
        {
            size_t operator()(const DefinitionKey& key) const
            {
                return std::hash<const void*>()(key.Data) ^ (key.Count * 31u + static_cast<size_t>(key.Filter));
            }
        };
        struct OccluderSegment
        {
            glm::vec4 Ends;
            uint32_t LayerMask;
        };

    private:
        bool m_isEditor = false;
        RendererContext m_context;
        std::shared_ptr<int> m_Lifetime = std::make_shared<int>(0);
        
        nri::Pipeline m_SpritePipeline;
        nri::Pipeline m_TilePipeline;
        nri::Pipeline m_LineMeshPipeline;
        nri::Pipeline m_GridMeshPipeline;
        nri::Pipeline m_ShadowPipeline;

        // This frame, as submitted.
        std::vector<shaderio::GpuSprite2D> m_Sprites;
        std::vector<Item> m_Items;
        bool m_GroupOpen = false;
        Sort2D m_GroupSort;
        float m_GroupZ = 0.0f;
        uint32_t m_GroupFirst = 0;
        std::vector<TileDrawData> m_TileDraws;
        std::vector<Tile2DRange> m_TileRanges;
        std::vector<shaderio::GpuTileDefinition2D> m_TileDefinitions;
        std::unordered_map<DefinitionKey, uint32_t, DefinitionKeyHash> m_DefinitionSets;
        std::unordered_map<const Texture2D*, Picture> m_Pictures;
        const Texture2D* m_LastTexture = nullptr;
        const Picture* m_LastPicture = nullptr;
        std::vector<shaderio::LineData> m_Lines;
        std::vector<shaderio::LineData> m_ThinLines;
        std::vector<shaderio::LineData> m_XRayLines; // drawn with depth testing off
        // Screen space (BeginScreenSpace): rectangles, then glyphs over them.
        std::vector<shaderio::GpuSprite2D> m_ScreenQuads;
        std::vector<shaderio::GpuSprite2D> m_ScreenGlyphs;

        // The cameras; none known: everything is visible.
        struct View
        {
            std::array<glm::vec4, 4> Planes; // left, right, bottom, top
            glm::vec2 Min{ 0.0f }, Max{ 0.0f }; // what it shows of the plane z = 0
            bool Bounded = false;               // it shows a part of it, not the horizon
        };
        static View makeView(const glm::mat4& viewProjection, float wider);
        std::vector<View> m_Views;
        std::vector<View> m_ExtraViews; // the last frame's
        std::vector<View> m_NextExtraViews;
        glm::vec3 m_Forward{ 0.0f, 0.0f, -1.0f };

        // This frame, as drawn (Update).
        std::vector<SortEntry> m_Order;
        std::vector<SortEntry> m_OrderScratch;
        std::vector<Run> m_Runs;
        Run m_ScreenRun;
        std::vector<shaderio::GpuTileGroup2D> m_TileGroups;
        std::vector<shaderio::GpuTileDraw2D> m_GpuTileDraws;
        FrameBuffer m_SpriteBuffer;
        FrameBuffer m_TileGroupBuffer;
        FrameBuffer m_TileDrawBuffer;
        FrameBuffer m_TileDefinitionBuffer;
        FrameBuffer m_LineBuffer; // thick, thin, x-ray
        std::vector<nri::Buffer> m_ScreenUniformBuffers; // the frame's uniforms with a pixel projection
        std::vector<void*> m_ScreenUniformBuffersMapped;

        std::mutex m_TileMutex;
        std::unordered_map<Tile2DBatch, TileBatchData> m_TileBatches;
        std::vector<Tile2DBatch> m_DirtyBatches;
        Tile2DBatch m_NextBatch = 1;
        std::vector<TilePage> m_TilePages;
        std::vector<std::pair<uint32_t, TilePlace>> m_ReleasedTiles; // Updates until no frame in flight draws them

        // 2D lights
        bool m_Lighting = false;
        glm::vec3 m_Ambient{ 1.0f };
        std::vector<Light2DParams> m_Lights;
        std::vector<OccluderSegment> m_Occluders;
        uint32_t m_ShadowLights = 0;
        uint32_t m_ShadowRowCount = 0;
        bool m_LightingReady = false; // this frame's buffers hold it
        FrameBuffer m_LightingBuffer; // GpuLighting2D
        FrameBuffer m_LightBuffer, m_LightCellBuffer, m_LightIndexBuffer, m_ShadowRowBuffer, m_ShadowSegmentBuffer;
        nri::Buffer m_ShadowBuffer; // written by the GPU
        uint32_t m_ShadowBufferRows = 0;
        std::vector<std::pair<uint32_t, nri::Buffer>> m_ReleasedBuffers; // Updates until no frame in flight reads them

        shaderio::PushConstantGrid m_Grid{};
        bool m_GridDraw = false; // set by DrawGrid, one frame
        bool m_ScreenSpace = false; // between BeginScreenSpace / EndScreenSpace
        glm::vec2 m_ScreenSize{ 0.0f }; // output size in pixels the screen-space batch was recorded for
    };
}

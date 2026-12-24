#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "DataTypes.h"
#include "SkinBounds.h"
#include <NRIHPP/NRIExtensions.hpp>
#include <NRIHPP/NRI.hpp>
#include <NRIHPP/NRI.hpp>

namespace nri
{
    class Device;
}

namespace Nox
{
    // Draw buckets in draw-list order (pipeline, cull mode and blending differ per bucket).
    enum class RenderBucket : uint8_t
    {
        Opaque,
        OpaqueDoubleSided,
        Mask,
        MaskDoubleSided,
        Unlit,
        UnlitDoubleSided,
        Transparent,
        TransparentDoubleSided,
        TransparentUnlit,
        TransparentUnlitDoubleSided,
        Count
    };

    constexpr size_t RenderBucketCount = static_cast<size_t>(RenderBucket::Count);
    static_assert(RenderBucketCount == shaderio::CULL_BUCKET_COUNT);

    // Identity of a shared material record: a material asset (Submesh = AssetMaterial) or the material embedded in a
    // mesh asset's submesh.
    struct GpuMaterialKey
    {
        static constexpr uint32_t AssetMaterial = ~0u;

        uint64_t Asset = 0;
        uint32_t Submesh = AssetMaterial;

        bool operator==(const GpuMaterialKey&) const = default;
    };

    struct GpuMaterialKeyHash
    {
        size_t operator()(const GpuMaterialKey& key) const { return std::hash<uint64_t>()(key.Asset ^ (static_cast<uint64_t>(key.Submesh) * 0x9E3779B97F4A7C15ull)); }
    };

    // One persistent GPU table of fixed-size records (slot index = GPU id). A CPU mirror keeps the records; only slots
    // edited since the last upload are staged and copied into the device buffer by the frame that stages them (§5.5.2).
    template <typename Record>
    class GpuSceneTable
    {
    public:
        void Initialize(nri::Device& device, uint32_t framesInFlight);

        uint32_t Allocate();
        void Free(uint32_t slot);
        // Tables that share another table's slots (transforms follow instances).
        void Grow(uint32_t count);
        const Record& Get(uint32_t slot) const { return m_Records[slot]; }
        // Marks the slot for upload.
        Record& Edit(uint32_t slot);

        uint64_t GetDeviceAddress() const { return m_Buffer ? m_Buffer.getDeviceAddress() : 0; }
        const nri::Buffer* GetBuffer() const { return m_Buffer ? &m_Buffer : nullptr; }
        const nri::Buffer* GetStagingBuffer(uint32_t frameSlot) const { return m_Staging[frameSlot].Buffer ? &m_Staging[frameSlot].Buffer : nullptr; }

        // Main thread before recording. Grows the device buffer when needed (the old one is handed back for deferred
        // release and every record is uploaded again), then stages this frame's edited records.
        void PrepareUpload(uint32_t frameSlot, std::vector<nri::Buffer>& outReleased);
        bool HasUpload(uint32_t frameSlot) const { return !m_Staging[frameSlot].Regions.empty(); }
        void RecordUpload(nri::CommandBuffer& cmd, uint32_t frameSlot) const;

    private:
        struct Staging
        {
            nri::Buffer Buffer;
            uint64_t Capacity = 0; // records
            std::vector<nri::BufferCopyRegion> Regions;
        };

    private:
        nri::Device* m_Device = nullptr;
        std::vector<Record> m_Records;
        std::vector<uint8_t> m_Dirty;
        std::vector<uint32_t> m_DirtySlots;
        struct Run
        {
            uint32_t Begin = 0, End = 0; // slots [Begin, End)
        };
        std::vector<Run> m_Runs;         // PrepareUpload's scratch
        std::vector<uint32_t> m_FreeSlots;
        nri::Buffer m_Buffer;
        uint64_t m_Capacity = 0; // records
        std::vector<Staging> m_Staging;
    };

    // Ray tracing culling (§5.14, Unreal's ray tracing culling radius and angle): an instance farther than Radius whose bounds look
    // smaller than MinAngle from the camera is left out of the TLAS -- far small things add traversal cost and memory for little
    // light. Everything within the radius, and anything large enough, stays, in front of the camera or behind it (reflections and
    // GI see behind).
    struct TlasCulling
    {
        bool Enabled = true;
        glm::vec3 Camera{ 0.0f };
        float Radius = 0.0f;   // world units
        float MinAngle = 0.0f; // radians, the bounding sphere's angular diameter
    };

    // The renderer's persistent scene (§5.5): instances (one per mesh entity submesh) with their transforms, shared
    // materials and meshes, draw buckets and the TLAS instance records. Changed only through this API, so uploads and
    // acceleration structure work follow what changed. Main thread.
    class GpuScene
    {
    public:
        static constexpr uint32_t InvalidSlot = ~0u;
        static constexpr uint32_t NoBoneMatrices = 0xFFFFFFFF;

        void Initialize(nri::Device& device, uint32_t framesInFlight);

        // Meshes: one per uploaded submesh. blasAddress 0: not ray traced.
        // skinBounds: a skinned mesh's (UpdatePosedBounds; without them its instances are drawn in every view).
        uint32_t AddMesh(const shaderio::GpuMesh& mesh, uint64_t blasAddress, std::shared_ptr<const SkinBounds> skinBounds = nullptr);
        // The mesh's BLAS is built (it is ray traced from the next TLAS on).
        void SetMeshBlas(uint32_t meshSlot, uint64_t blasAddress);
        uint64_t GetMeshBlasAddress(uint32_t meshSlot) const { return meshSlot < m_MeshBlasAddresses.size() ? m_MeshBlasAddresses[meshSlot] : 0; }
        // An instance moved between drawn and ray traced only (VX7: a voxel part's old mesh, kept in the TLAS until its new one is traced).
        void SetInstanceRayTracedOnly(uint32_t instanceSlot, bool rayTracedOnly);
        // A streamed mesh's new BLAS input (§5.7.2): the RT index range its hit shaders read, and the triangles and vertex count it
        // holds. Uploaded with the next frame's records, as the TLAS references the new BLAS from the next frame on.
        void UpdateMeshGeometry(uint32_t meshSlot, uint32_t indicesOffset, uint32_t triangleCount, uint32_t vertexCount);
        // Where the geometry streams live now: the ray tracing records hold absolute addresses (the hit lookups read one
        // flat record), so they are rewritten whenever a stream that grew moved its contents.
        void SetGeometryBases(uint64_t vertexBase, uint64_t indexBase, uint64_t colorBase);
        // Instances still using the mesh stop drawing and tracing; their slots are reported so the owner registers them
        // again (with the reloaded mesh).
        void RemoveMesh(uint32_t meshSlot, std::vector<uint32_t>& outDeactivatedInstances);

        // Materials: shared by key and referenced by instances; released with their last instance.
        uint32_t FindMaterial(const GpuMaterialKey& key) const;
        // The new material has no reference until an instance uses it.
        uint32_t AddMaterial(const GpuMaterialKey& key, const shaderio::GpuMaterial& material);
        void UpdateMaterial(uint32_t materialSlot, const shaderio::GpuMaterial& material);
        void ForEachMaterial(const std::function<void(uint32_t materialSlot, const GpuMaterialKey& key)>& function) const;
        // How many material records are Custom Lit (CustomLitShaders.h): the renderer adds its Custom Lit pass only while some are.
        uint32_t GetCustomLitMaterialCount() const { return m_CustomLitMaterials; }
        // Materials with a material graph (GpuMaterial::graphSlot): the G-buffer resolve uses its graph variant while there are any.
        uint32_t GetGraphMaterialCount() const { return m_GraphMaterials; }
        // Materials using extended shading (clearcoat/sheen/specular/iridescence/anisotropy lobes, toon, or subsurface).
        uint32_t GetExtendedShadingMaterialCount() const { return m_ExtendedShadingMaterials; }

        // Instances. AddInstance references the material, RemoveInstance releases it. World transforms are double precision
        // (large world coordinates, Engine_Architecture_Plan_2026.md §5.14a); the tables hold them relative to the render origin.
        // A hidden instance keeps its records (uploaded, ready) but is neither drawn nor ray traced: a streamed level's instances are
        // added hidden over several frames and shown together once all of it is in (Unreal's ULevel::bRequireFullVisibilityToRender).
        // A ray traced only instance (VX7: a voxel world drawn by Brick Boxes or Compute Rays, in the ray tracing scene as its chunk meshes)
        // is in the TLAS but in no draw bucket: rays see it, the raster passes do not draw it.
        uint32_t AddInstance(uint32_t meshSlot, uint32_t materialSlot, const glm::dmat4& world, int32_t entityID, bool hidden = false,
                             bool rayTracedOnly = false, bool editorProxy = false, bool distant = false);
        void SetInstanceHidden(uint32_t instanceSlot, bool hidden);
        void RemoveInstance(uint32_t instanceSlot);
        void RemoveAllInstances();
        void SetTransform(uint32_t instanceSlot, const glm::dmat4& world);
        // Where the GPU's world space is centred (Renderer::GetRenderOrigin). A new origin rewrites every instance's transforms
        // (their previous ones too, so motion vectors stay right), bounds and TLAS records once.
        void SetRenderOrigin(const glm::dvec3& origin);
        const glm::dvec3& GetRenderOrigin() const { return m_RenderOrigin; }
        void SetBoneMatrixOffset(uint32_t instanceSlot, uint32_t boneMatrixOffset);
        void SetSkinnedVertexOffset(uint32_t instanceSlot, uint32_t skinnedVertexOffset);
        // Morph targets: an instance of a submesh with them is deformed (compute skinning) every frame, with the weights set this frame
        // (an offset into the renderer's morph weights; NoMorphWeights: its targets' default weights).
        void SetInstanceMorphs(uint32_t instanceSlot, std::shared_ptr<const MorphTargetInfo> morphs);
        const MorphTargetInfo* GetInstanceMorphs(uint32_t instanceSlot) const
        {
            return instanceSlot < m_InstanceStates.size() ? m_InstanceStates[instanceSlot].Morphs.get() : nullptr;
        }
        void SetMorphWeightOffset(uint32_t instanceSlot, uint32_t offset);
        uint32_t GetMorphWeightOffset(uint32_t instanceSlot) const
        {
            return instanceSlot < m_InstanceStates.size() ? m_InstanceStates[instanceSlot].MorphWeightOffset : shaderio::NoMorphWeights;
        }
        // At the start of a frame: every instance's weights back to its defaults until set again.
        void ResetMorphWeightOffsets();
        // The instances with bone matrices, by slot: the skinning layout walks these, not every instance.
        const std::set<uint32_t>& GetSkinnedInstances() const { return m_SkinnedInstances; }
        // The drawn instances whose material graph offsets their vertices (World Position Offset), by slot: the ray tracing scene moves
        // them too (Renderer::updateAnimatedBLAS). Cheap without such materials.
        void GetVertexOffsetInstances(std::vector<uint32_t>& outSlots) const;
        RenderBucket GetBucket(uint32_t instanceSlot) const { return m_InstanceStates[instanceSlot].Bucket; }
        // A skinned instance owns a dynamic BLAS while ray tracing is active. A zero override restores its mesh's
        // shared static BLAS; the optional skinned vertex address is used only by hit shading.
        void SetInstanceRayTracingGeometry(uint32_t instanceSlot, uint64_t blasAddressOverride, uint64_t skinnedVertexAddress);
        int32_t GetInstanceEntity(uint32_t instanceSlot) const { return m_Instances.Get(instanceSlot).entityID; }
        uint32_t GetInstanceCount() const { return m_InstanceCount; }
        // The box around every drawn instance's world bounding sphere (render space); false without any.
        bool ComputeWorldBounds(glm::vec3& outMin, glm::vec3& outMax) const;
        // Where the drawn scene changed since the last call, for views that keep what they drew (the sun's cached shadow cascades):
        // world bounding spheres (render space) of instances added, removed, moved (their old and new place) or given another material,
        // then (from outChangedCount on) every deformed (skinned / morphed, or moved by a material graph's World Position Offset) instance's,
        // around its last pose and this one while they differ, and what a light probe's capture leaves out (SetCaptureMinimumRadius):
        // what only shadows need, not what a GI capture keeps. outMoved: every position moved (a new render origin); outLost: more
        // changed than was tracked (or nothing was yet), so anything may have. Once a frame, before the views decide what to redraw.
        // Skinned instances' bounds as this frame's joint matrices and morph weights pose them (the offsets set this frame), and whether they
        // moved at all. Once a frame, before TakeChangedBounds.
        void UpdatePosedBounds(std::span<const glm::mat4> bones, std::span<const float> morphWeights);
        // What a light probe's capture leaves out (GpuInstanceNotCaptured; changes to it are none a capture sees): deformed instances --
        // they never stay where they were captured -- and dark ones of less than this radius (render space units).
        void SetCaptureMinimumRadius(float radius);
        // outStillCount: the first ones changed what stands still (outChangedCount of them seen by captures), the rest are only things on
        // the move (GpuInstanceMoving): a shadow map that keeps the still ones apart redraws just the moving ones for those.
        void TakeChangedBounds(std::vector<glm::vec4>& outSpheres, uint32_t& outChangedCount, uint32_t& outStillCount, bool& outMoved, bool& outLost);

        // Per frame, main thread before recording.
        // The draw list every view culls: instance slots in bucket order (transparent buckets back to front), outBucketStarts
        // the entry range of each bucket. Rebuilt when bucket membership changed; otherwise only the transparent entries are
        // re-sorted. Returns whether the list changed.
        bool UpdateDrawList(const glm::vec3& cameraPosition, std::vector<uint32_t>& drawList, std::array<uint32_t, RenderBucketCount + 1>& outBucketStarts);
        // Settles the previous transforms of instances that stopped moving, then stages every table's changes.
        void PrepareUploads(uint32_t frameSlot, std::vector<nri::Buffer>& outReleased);
        bool HasUploads(uint32_t frameSlot) const;
        void RecordUploads(nri::CommandBuffer& cmd, uint32_t frameSlot) const;

        const GpuSceneTable<shaderio::GpuInstance>& GetInstances() const { return m_Instances; }
        const GpuSceneTable<shaderio::GpuTransform>& GetTransforms() const { return m_Transforms; }
        const GpuSceneTable<shaderio::GpuMaterial>& GetMaterials() const { return m_Materials; }
        const GpuSceneTable<shaderio::GpuMesh>& GetMeshes() const { return m_Meshes; }
        // Device bytes of the tables (the memory category the scene owns).
        uint64_t GetDeviceBytes() const;
        const GpuSceneTable<shaderio::GpuRayTracingInstance>& GetRayTracingInstances() const { return m_RayTracingInstances; }

        const std::vector<uint32_t>& GetEditorProxyInstances() const { return m_EditorProxyInstances; }

        // Ray traced instances (all render buckets with a BLAS; instanceCustomIndex = instance slot). Opaque geometry
        // skips any-hit, while mask/blend geometry uses the alpha-aware hit group. The TLAS is compacted in bucket order.
        uint32_t GetTlasInstanceCount() const { return m_TlasInstanceCount; }
        // Once a frame before the TLAS is prepared: which ray traced instances culling leaves out (a change rebuilds the TLAS), and
        // which meshes ray tracing needs this frame (an instance in a traced bucket that is not culled, with or without its BLAS).
        // A culled instance comes back within 90% of the radius or above 110% of the angle (no rebuild after rebuild at the edge).
        void UpdateTlasCulling(const TlasCulling& culling);
        // The instances the TLAS is built from (ray traced, not culled), and those culling leaves out.
        uint32_t GetTlasBuildCount() const { return m_TlasInstanceCount - m_TlasCulledCount; }
        uint32_t GetTlasCulledCount() const { return m_TlasCulledCount; }
        // The last UpdateTlasCulling call that needed the mesh for ray tracing, and the current one (BLAS eviction).
        uint64_t GetMeshLastTracedFrame(uint32_t meshSlot) const { return meshSlot < m_MeshLastTraced.size() ? m_MeshLastTraced[meshSlot] : 0; }
        uint64_t GetCullingFrame() const { return m_CullingFrame; }
        // The build's instances: GetTlasBuildCount of them.
        void WriteTlasInstances(std::span<nri::AccelerationStructureInstance> outInstances) const;
        // Whether any ray traced instance was added, removed, moved or re-flagged since the last call (the TLAS is rebuilt,
        // not refitted: NVIDIA RT best practices).
        bool ConsumeTlasChanged() { return std::exchange(m_TlasChanged, false); }
        // The ray traced instances whose material emits light, in slot order, for the path tracer to sample as lights
        // (shaderIO.h EmissiveLightInstance). Returns the sum of their weights.
        float CollectEmissiveLights(std::vector<shaderio::EmissiveLightInstance>& outLights) const;

    private:
        struct InstanceState
        {
            uint32_t Mesh = InvalidSlot;     // InvalidSlot: deactivated (mesh removed) or free
            uint32_t Material = InvalidSlot; // InvalidSlot: free
            RenderBucket Bucket = RenderBucket::Count; // Count: not drawn
            uint32_t BucketIndex = 0;
            uint64_t LastMovedFrame = ~0ull;
            uint64_t BlasAddressOverride = 0;
            uint64_t SkinnedVertexAddress = 0;
            std::shared_ptr<const MorphTargetInfo> Morphs;
            uint32_t MorphWeightOffset = shaderio::NoMorphWeights;
            bool Hidden = false; // SetInstanceHidden: in no bucket, not in the TLAS
            bool RayTracedOnly = false; // AddInstance: in m_RayTracedOnly instead of a bucket (when not hidden)
            bool NoRayTracing = false;  // AddInstance: rasterized only, omitted from TLAS/shadows (editor proxy meshes)
            bool Distant = false;       // AddInstance: far away -- no cached shadow map or probe is redrawn for it
            bool EditorProxy = false;   // AddInstance: drawn post-tonemap in m_EditorProxyInstances, omitted from scene/PiP/TLAS
            bool InEditorProxyList = false;
            uint32_t EditorProxyIndex = 0;
            bool InRayList = false;
            uint32_t RayListIndex = 0;
            // The world bounding sphere of its mesh's box (center, radius), kept with its transform: the ray tracing culling reads
            // it every frame for every instance (Unreal keeps a primitive's world bounds the same way).
            glm::vec4 WorldSphere{ 0.0f };
            // Around its pose this frame (UpdatePosedBounds; radius 0: not known), and of what that pose was made.
            glm::vec4 PosedSphere{ 0.0f };
            uint64_t PoseHash = 0;
            // On the move (UpdateRestless): how many moves in a row, when the last one was, and whether captures leave it out for that.
            uint32_t Moves = 0;
            uint64_t MovedAt = 0;
            bool Restless = false;
        };

        void InsertIntoBucket(uint32_t instanceSlot);
        void RemoveFromBucket(uint32_t instanceSlot);
        void WriteTlasInstance(uint32_t instanceSlot);
        // The instance's ray tracing record from its mesh, material and transform.
        void WriteRayTracingInstance(uint32_t instanceSlot);
        void ReleaseMaterial(uint32_t materialSlot);
        // Records a changed region for TakeChangedBounds (unread for long, e.g. while nothing renders: everything changed instead).
        void MarkChanged(const InstanceState& state)
        {
            if (state.Distant)
                return;
            // (what a capture leaves out: only the shadows' business)
            const uint32_t flags = m_Instances.Get(static_cast<uint32_t>(&state - m_InstanceStates.data())).flags;
            if ((flags & shaderio::GpuInstanceMoving) != 0)
                m_ChangedMoving.push_back(state.PosedSphere.w > 0.0f ? state.PosedSphere : state.WorldSphere);
            else if ((flags & shaderio::GpuInstanceNotCaptured) != 0)
                m_ChangedUncaptured.push_back(state.PosedSphere.w > 0.0f ? state.PosedSphere : state.WorldSphere);
            else
                MarkChanged(state.WorldSphere);
        }
        // Instances on the move for a while (UpdateTransform) that came to rest: seen by the captures again.
        void UpdateRestless();
        void MarkChanged(const glm::vec4& sphere)
        {
            if (m_ChangedSpheres.size() >= 65536)
            {
                m_ChangedSpheres.clear();
                m_ChangesLost = true;
            }
            if (!m_ChangesLost)
                m_ChangedSpheres.push_back(sphere);
        }

    private:
        GpuSceneTable<shaderio::GpuInstance> m_Instances;
        GpuSceneTable<shaderio::GpuTransform> m_Transforms;
        GpuSceneTable<shaderio::GpuMaterial> m_Materials;
        GpuSceneTable<shaderio::GpuMesh> m_Meshes;
        GpuSceneTable<shaderio::GpuRayTracingInstance> m_RayTracingInstances; // same slots as m_Instances

        std::vector<InstanceState> m_InstanceStates;
        std::set<uint32_t> m_SkinnedInstances;
        std::vector<std::shared_ptr<const SkinBounds>> m_MeshSkinBounds; // by mesh slot
        std::vector<glm::vec4> m_ChangedUncaptured; // changes no capture sees (MarkChanged, UpdatePosedBounds)
        std::vector<glm::vec4> m_ChangedMoving;     // changes of what is on the move (GpuInstanceMoving)
        float m_CaptureMinimumRadius = 0.0f;
        std::vector<uint32_t> m_Restless; // instance slots with InstanceState::Restless
        void RefreshCaptured(uint32_t instanceSlot);
        uint32_t m_InstanceCount = 0;
        std::array<std::vector<uint32_t>, RenderBucketCount> m_Buckets;
        std::vector<uint32_t> m_RayTracedOnly; // ray traced only instances shown (in the TLAS, in no bucket)
        std::vector<uint32_t> m_EditorProxyInstances; // post-tonemap studio-lit editor proxies (in no scene bucket, not in TLAS)
        bool m_BucketsChanged = true;
        std::vector<std::pair<float, uint32_t>> m_TransparentSort;

        std::vector<uint32_t> m_MaterialReferences;
        uint32_t m_CustomLitMaterials = 0;
        uint32_t m_GraphMaterials = 0;
        uint32_t m_OffsetMaterials = 0; // of them, with a World Position Offset (TakeChangedBounds: drawn moved every frame)
        uint32_t m_ExtendedShadingMaterials = 0;
        std::vector<GpuMaterialKey> m_MaterialKeys;
        std::unordered_map<GpuMaterialKey, uint32_t, GpuMaterialKeyHash> m_MaterialByKey;

        std::vector<uint64_t> m_MeshBlasAddresses;
        uint64_t m_GeometryVertexBase = 0;
        uint64_t m_GeometryColorBase = 0;
        uint64_t m_GeometryIndexBase = 0;
        // Byte offset shift for shader BufferRef handles (0 on Vulkan BDA, 32 on D3D12 where high 32 bits hold byte offset).
        uint32_t m_BufferRefOffsetShift = 0;
        uint64_t offsetBufferRef(uint64_t base, uint64_t byteOffset) const
        {
            return base ? (base + (byteOffset << m_BufferRefOffsetShift)) : 0ull;
        }

        std::vector<nri::AccelerationStructureInstance> m_TlasInstances; // by instance slot, inactive: no BLAS reference
        uint32_t m_TlasInstanceCount = 0;
        bool m_TlasChanged = false;
        std::vector<uint8_t> m_TlasCulled; // by instance slot
        uint32_t m_TlasCulledCount = 0;    // culled instances with a TLAS record
        std::vector<uint64_t> m_MeshLastTraced; // by mesh slot
        uint64_t m_CullingFrame = 0;

        // Per-object motion: an instance moved in frame N keeps the world of N-1 as its previous transform; once it stops
        // moving, its previous transform is settled to its world.
        uint64_t m_Frame = 0;
        std::vector<uint32_t> m_MovedInstances;

        // TakeChangedBounds: this frame's changed spheres so far, whether the render origin moved, whether changes were lost.
        std::vector<glm::vec4> m_ChangedSpheres;
        bool m_OriginMoved = false;
        bool m_ChangesLost = true;

        // Large world coordinates: each instance's world translation in double precision (by slot; the rotation and scale are
        // the tables' own), and the origin the tables are relative to.
        std::vector<glm::dvec3> m_WorldTranslations;
        glm::dvec3 m_RenderOrigin{ 0.0 };
    };
}

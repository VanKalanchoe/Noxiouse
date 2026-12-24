#include <limits>
#include "GpuScene.h"

#include "NoxCore/Math/Math.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <glm/gtc/constants.hpp>

#include <NRIHPP/NRIExtensions.hpp>
#include "NoxCore/Core/Log.h"

namespace Nox
{
    namespace
    {
        constexpr uint32_t MinimumTableCapacity = 64;
        constexpr uint32_t RestlessMoves = 8; // frames with a move, none further apart than RestFrames, until something counts as on the move
        constexpr uint64_t RestFrames = 30;   // without one until it rests again

        // A material graph's World Position Offset moves the material's vertices (MaterialGraph.slang).
        bool HasVertexOffset(const shaderio::GpuMaterial& material)
        {
            return material.graphSlot != 0xFFFFFFFFu && (material.graphOutputs & shaderio::MaterialGraphOutputWorldPositionOffset) != 0;
        }

        // A material graph's Pixel Depth Offset writes custom fragment depth (step R2), so it runs in the programmable Mask bin.
        bool HasPixelDepthOffset(const shaderio::GpuMaterial& material)
        {
            return material.graphSlot != 0xFFFFFFFFu && (material.graphOutputs2 & shaderio::MaterialGraphOutput2PixelDepthOffset) != 0;
        }

        // Materials using extended shading models or extra BRDF lobes beyond core Default Lit PBR.
        bool HasExtendedShading(const shaderio::GpuMaterial& material)
        {
            constexpr uint32_t kGraphLobeOutputs = 0x007FC000u; // Specular, ClearCoat, Sheen, Anisotropy graph output pins (bits 14..22)
            return material.lobes != 0u ||
                   material.shadingModel == shaderio::ShadingModelToon ||
                   material.shadingModel == shaderio::ShadingModelSubsurface ||
                   (material.graphSlot != 0xFFFFFFFFu && ((material.graphOutputs & kGraphLobeOutputs) != 0u || material.graphOutputs2 != 0u));
        }

        RenderBucket SelectRenderBucket(const shaderio::GpuMaterial& material)
        {
            const bool doubleSided = material.doubleSided != 0;
            const bool unlit = material.shadingModel == shaderio::ShadingModelUnlit; // (toon: drawn as Default Lit, lit differently)

            // A closed, single-sided translucent shape needs its backface culled like the opaque buckets do; otherwise
            // both hemispheres blend on top of each other (meshlets are not depth-sorted), so transparent buckets respect
            // doubleSided too.
            //
            // KHR_materials_transmission is orthogonal to alphaMode in the glTF spec -- real glass is standardly
            // authored as alphaMode OPAQUE with a transmissionFactor, not alphaMode BLEND (transmission through a
            // material isn't the same thing as the material's own coverage being partial). Without this check, glass
            // authored that way -- Bistro's windows -- landed in the opaque bucket, rendered through the deferred
            // G-buffer path, which has no transmission handling at all: a solid, bright panel instead of glass.
            // Material_TransparentLit_Mesh.slang already reads transmissionFactor and reduces alpha for it correctly;
            // it was just never getting these materials routed to it.
            // See-through only from shaderio::SeeThroughTransmission on, and never alpha-masked (leaves with some transmission are
            // cut-out solid surfaces, as RTXPT renders them).
            const bool seeThrough = material.transmissionFactor >= shaderio::SeeThroughTransmission &&
                                    material.alphaMode != static_cast<uint32_t>(AlphaMode::Mask);
            if (material.alphaMode == static_cast<uint32_t>(AlphaMode::Blend) || seeThrough)
            {
                if (unlit)
                    return doubleSided ? RenderBucket::TransparentUnlitDoubleSided : RenderBucket::TransparentUnlit;
                return doubleSided ? RenderBucket::TransparentDoubleSided : RenderBucket::Transparent;
            }

            // Opaque and alpha-mask unlit materials share the unlit buckets.
            if (unlit)
                return doubleSided ? RenderBucket::UnlitDoubleSided : RenderBucket::Unlit;
            // A World Position Offset: the Masked buckets, whose geometry passes run the material graph variant (Unreal's programmable
            // raster bins, which take Masked and World Position Offset materials alike) -- the Opaque buckets' fixed-function pipelines
            // would draw the mesh unmoved. An opaque material there is not alpha tested (the test is for alphaMode Mask only).
            if (material.alphaMode == static_cast<uint32_t>(AlphaMode::Mask) || HasVertexOffset(material) || HasPixelDepthOffset(material))
                return doubleSided ? RenderBucket::MaskDoubleSided : RenderBucket::Mask;
            return doubleSided ? RenderBucket::OpaqueDoubleSided : RenderBucket::Opaque;
        }

        bool IsTransparentBucket(RenderBucket bucket)
        {
            return bucket >= RenderBucket::Transparent && bucket < RenderBucket::Count;
        }

        // Ray tracing sees every raster bucket. Alpha-blended geometry uses the same any-hit group as masks,
        // with stochastic alpha in PathTracerBridge::AlphaTest; excluding these buckets made decals, foliage,
        // and transparent surfaces disappear entirely from path-traced primary and shadow rays.
        bool IsRayTracedBucket(RenderBucket bucket)
        {
            return bucket < RenderBucket::Count;
        }

        // What picks an instance's draw bucket and its TLAS record (WriteTlasInstance): the alpha mode, unlit, double-sided -- and the
        // transmission, which makes glass a transparent draw and a non-opaque instance shadow rays see through. It used to be left
        // out: a material that gained its transmission after its instances were placed (the mesh's own material standing in until the
        // .nmat loads, an edit) kept glass opaque to every shadow ray in the TLAS.
        // Whether a material still looks the same to a view that keeps what it drew (the sun's cached cascades, the irradiance volume's
        // probe captures): everything but which slot a texture sits in. Texture streaming re-packs the materials whenever textures move
        // between slots (mips streamed in and out, virtual pages) without changing what they show; counting that as a change had every
        // streaming burst capture the probes and draw the cascades again all over the scene (seconds of low frame rate). A texture
        // appearing or going (a slot to or from none) still counts.
        bool SameLook(const shaderio::GpuMaterial& a, const shaderio::GpuMaterial& b)
        {
            constexpr uint32_t None = 0xFFFFFFFF;
            shaderio::GpuMaterial moved = b;
            auto keep = [](uint32_t& slot, uint32_t previous)
            {
                if (slot != None && previous != None)
                    slot = previous;
            };
            keep(moved.baseColorTextureIndex, a.baseColorTextureIndex);
            keep(moved.metallicRoughnessTextureIndex, a.metallicRoughnessTextureIndex);
            keep(moved.normalTextureIndex, a.normalTextureIndex);
            keep(moved.occlusionTextureIndex, a.occlusionTextureIndex);
            keep(moved.emissiveTextureIndex, a.emissiveTextureIndex);
            keep(moved.transmissionTextureIndex, a.transmissionTextureIndex);
            keep(moved.clearcoatTextureIndex, a.clearcoatTextureIndex);
            keep(moved.clearcoatRoughnessTextureIndex, a.clearcoatRoughnessTextureIndex);
            keep(moved.clearcoatNormalTextureIndex, a.clearcoatNormalTextureIndex);
            keep(moved.sheenColorTextureIndex, a.sheenColorTextureIndex);
            keep(moved.sheenRoughnessTextureIndex, a.sheenRoughnessTextureIndex);
            keep(moved.specularColorTextureIndex, a.specularColorTextureIndex);
            keep(moved.specularStrengthTextureIndex, a.specularStrengthTextureIndex);
            keep(moved.iridescenceTextureIndex, a.iridescenceTextureIndex);
            keep(moved.iridescenceThicknessTextureIndex, a.iridescenceThicknessTextureIndex);
            keep(moved.anisotropyTextureIndex, a.anisotropyTextureIndex);
            return std::memcmp(&a, &moved, sizeof(shaderio::GpuMaterial)) == 0;
        }

        bool SameBucketInputs(const shaderio::GpuMaterial& a, const shaderio::GpuMaterial& b)
        {
            return a.alphaMode == b.alphaMode && a.shadingModel == b.shadingModel && a.doubleSided == b.doubleSided &&
                   SelectRenderBucket(a) == SelectRenderBucket(b) && (a.transmissionFactor > 0.0f) == (b.transmissionFactor > 0.0f);
        }
    }

    template <typename Record>
    void GpuSceneTable<Record>::Initialize(nri::Device& device, uint32_t framesInFlight)
    {
        m_Device = &device;
        m_Staging.resize(framesInFlight);
    }

    template <typename Record>
    uint32_t GpuSceneTable<Record>::Allocate()
    {
        if (!m_FreeSlots.empty())
        {
            const uint32_t slot = m_FreeSlots.back();
            m_FreeSlots.pop_back();
            return slot;
        }

        const uint32_t slot = static_cast<uint32_t>(m_Records.size());
        Grow(slot + 1);
        return slot;
    }

    template <typename Record>
    void GpuSceneTable<Record>::Free(uint32_t slot)
    {
        m_FreeSlots.push_back(slot);
    }

    template <typename Record>
    void GpuSceneTable<Record>::Grow(uint32_t count)
    {
        if (count <= m_Records.size())
            return;
        m_Records.resize(count);
        m_Dirty.resize(count, 0);
    }

    template <typename Record>
    Record& GpuSceneTable<Record>::Edit(uint32_t slot)
    {
        if (!m_Dirty[slot])
        {
            m_Dirty[slot] = 1;
            m_DirtySlots.push_back(slot);
        }
        return m_Records[slot];
    }

    template <typename Record>
    void GpuSceneTable<Record>::PrepareUpload(uint32_t frameSlot, std::vector<nri::Buffer>& outReleased)
    {
        Staging& staging = m_Staging[frameSlot];
        staging.Regions.clear();

        if (m_Records.size() > m_Capacity)
        {
            // Frames in flight keep reading the old buffer (their uniforms hold its address).
            if (m_Buffer)
                outReleased.push_back(std::move(m_Buffer));
            m_Capacity = std::max<uint64_t>({ MinimumTableCapacity, m_Records.size(), m_Capacity * 2 });
            m_Buffer = m_Device->createBuffer(nri::BufferDesc{
                .size = sizeof(Record) * m_Capacity,
                .usage = NRI_BUFFER_USAGE_STORAGE
            });

            m_DirtySlots.clear();
            for (uint32_t slot = 0; slot < m_Records.size(); ++slot)
            {
                m_Dirty[slot] = 1;
                m_DirtySlots.push_back(slot);
            }
        }

        if (m_DirtySlots.empty())
            return;

        // The edited slots as runs, in slot order. Runs a few clean records apart are joined (the clean records in between are copied
        // too): many instances moving every second slot -- items of moving and standing belts interleaved -- made one copy region
        // per record before. With many edits the dirty flags are scanned in order instead of sorting the list.
        constexpr uint32_t JoinGap = 8;
        m_Runs.clear();
        auto addSlot = [&](uint32_t slot)
        {
            if (!m_Runs.empty() && slot <= m_Runs.back().End + JoinGap)
                m_Runs.back().End = std::max(m_Runs.back().End, slot + 1);
            else
                m_Runs.push_back({ slot, slot + 1 });
        };
        if (static_cast<uint64_t>(m_DirtySlots.size()) * 16 >= m_Records.size())
        {
            for (uint32_t slot = 0; slot < m_Records.size(); ++slot)
                if (m_Dirty[slot])
                {
                    m_Dirty[slot] = 0;
                    addSlot(slot);
                }
        }
        else
        {
            std::sort(m_DirtySlots.begin(), m_DirtySlots.end());
            for (uint32_t slot : m_DirtySlots)
            {
                m_Dirty[slot] = 0;
                addSlot(slot);
            }
        }
        uint64_t recordCount = 0;
        for (const Run& run : m_Runs)
            recordCount += run.End - run.Begin;

        // This slot's previous frame has finished (the frame slot was acquired), so its staging buffer is free.
        if (staging.Capacity < recordCount)
        {
            staging.Capacity = std::max<uint64_t>({ MinimumTableCapacity, recordCount, staging.Capacity * 2 });
            staging.Buffer = m_Device->createBuffer(nri::BufferDesc{
                .size = sizeof(Record) * staging.Capacity,
                .usage = NRI_BUFFER_USAGE_STAGING
            });
        }

        const uint64_t byteCount = sizeof(Record) * recordCount;
        auto* mapped = static_cast<Record*>(staging.Buffer.map(0, byteCount));
        uint64_t index = 0;
        for (const Run& run : m_Runs)
        {
            const uint32_t count = run.End - run.Begin;
            std::copy(m_Records.begin() + run.Begin, m_Records.begin() + run.End, mapped + index);
            staging.Regions.push_back({
                .srcOffset = sizeof(Record) * index,
                .dstOffset = sizeof(Record) * run.Begin,
                .size = sizeof(Record) * count
            });
            index += count;
        }
        staging.Buffer.unmap();
        m_DirtySlots.clear();
    }

    template <typename Record>
    void GpuSceneTable<Record>::RecordUpload(nri::CommandBuffer& cmd, uint32_t frameSlot) const
    {
        const Staging& staging = m_Staging[frameSlot];
        if (!staging.Regions.empty())
            cmd.copyBuffer(staging.Buffer, m_Buffer, std::span<const nri::BufferCopyRegion>(staging.Regions));
    }

    template class GpuSceneTable<shaderio::GpuInstance>;
    template class GpuSceneTable<shaderio::GpuTransform>;
    template class GpuSceneTable<shaderio::GpuMaterial>;
    template class GpuSceneTable<shaderio::GpuMesh>;
    template class GpuSceneTable<shaderio::GpuRayTracingInstance>;

    void GpuScene::Initialize(nri::Device& device, uint32_t framesInFlight)
    {
        m_BufferRefOffsetShift = (device.getAPI() == NRI_GRAPHICS_API_D3D12 || device.getAPI() == NRI_GRAPHICS_API_METAL) ? 32u : 0u;
        m_Instances.Initialize(device, framesInFlight);
        m_Transforms.Initialize(device, framesInFlight);
        m_Materials.Initialize(device, framesInFlight);
        m_Meshes.Initialize(device, framesInFlight);
        m_RayTracingInstances.Initialize(device, framesInFlight);
    }

    uint32_t GpuScene::AddMesh(const shaderio::GpuMesh& mesh, uint64_t blasAddress, std::shared_ptr<const SkinBounds> skinBounds)
    {
        const uint32_t slot = m_Meshes.Allocate();
        m_Meshes.Edit(slot) = mesh;
        if (m_MeshBlasAddresses.size() <= slot)
            m_MeshBlasAddresses.resize(slot + 1, 0);
        m_MeshBlasAddresses[slot] = blasAddress;
        if (m_MeshSkinBounds.size() <= slot)
            m_MeshSkinBounds.resize(slot + 1);
        m_MeshSkinBounds[slot] = std::move(skinBounds);
        return slot;
    }

    void GpuScene::SetMeshBlas(uint32_t meshSlot, uint64_t blasAddress)
    {
        if (meshSlot >= m_MeshBlasAddresses.size())
            return;

        m_MeshBlasAddresses[meshSlot] = blasAddress;
        for (uint32_t instanceSlot = 0; instanceSlot < static_cast<uint32_t>(m_InstanceStates.size()); ++instanceSlot)
        {
            if (m_InstanceStates[instanceSlot].Mesh == meshSlot)
                WriteTlasInstance(instanceSlot);
        }
    }

    void GpuScene::UpdateMeshGeometry(uint32_t meshSlot, uint32_t indicesOffset, uint32_t triangleCount, uint32_t vertexCount)
    {
        shaderio::GpuMesh& mesh = m_Meshes.Edit(meshSlot);
        mesh.indicesOffset = indicesOffset;
        mesh.triangleCount = triangleCount;
        mesh.vertexCount = vertexCount;
        for (uint32_t instanceSlot = 0; instanceSlot < static_cast<uint32_t>(m_InstanceStates.size()); ++instanceSlot)
        {
            if (m_InstanceStates[instanceSlot].Mesh == meshSlot)
                WriteRayTracingInstance(instanceSlot);
        }
    }

    uint64_t GpuScene::GetDeviceBytes() const
    {
        uint64_t bytes = 0;
        for (const nri::Buffer* buffer : { m_Instances.GetBuffer(), m_Transforms.GetBuffer(), m_Materials.GetBuffer(),
                                           m_Meshes.GetBuffer(), m_RayTracingInstances.GetBuffer() })
        {
            if (buffer)
                bytes += buffer->getSize();
        }
        return bytes;
    }

    void GpuScene::SetGeometryBases(uint64_t vertexBase, uint64_t indexBase, uint64_t colorBase)
    {
        if (m_GeometryVertexBase == vertexBase && m_GeometryIndexBase == indexBase && m_GeometryColorBase == colorBase)
            return;
        m_GeometryVertexBase = vertexBase;
        m_GeometryIndexBase = indexBase;
        m_GeometryColorBase = colorBase;

        for (uint32_t instanceSlot = 0; instanceSlot < static_cast<uint32_t>(m_InstanceStates.size()); ++instanceSlot)
        {
            if (m_InstanceStates[instanceSlot].Mesh != InvalidSlot)
                WriteRayTracingInstance(instanceSlot);
        }
    }

    void GpuScene::RemoveMesh(uint32_t meshSlot, std::vector<uint32_t>& outDeactivatedInstances)
    {
        for (uint32_t instanceSlot = 0; instanceSlot < m_InstanceStates.size(); ++instanceSlot)
        {
            InstanceState& state = m_InstanceStates[instanceSlot];
            if (state.Mesh != meshSlot)
                continue;

            if (!state.Hidden && !state.RayTracedOnly)
                MarkChanged(state);
            RemoveFromBucket(instanceSlot);
            state.Mesh = InvalidSlot;
            WriteTlasInstance(instanceSlot);
            outDeactivatedInstances.push_back(instanceSlot);
        }

        m_MeshBlasAddresses[meshSlot] = 0;
        m_MeshSkinBounds[meshSlot].reset();
        m_Meshes.Free(meshSlot);
    }

    uint32_t GpuScene::FindMaterial(const GpuMaterialKey& key) const
    {
        auto found = m_MaterialByKey.find(key);
        return found != m_MaterialByKey.end() ? found->second : InvalidSlot;
    }

    uint32_t GpuScene::AddMaterial(const GpuMaterialKey& key, const shaderio::GpuMaterial& material)
    {
        const uint32_t slot = m_Materials.Allocate();
        m_Materials.Edit(slot) = material;
        if (m_MaterialReferences.size() <= slot)
        {
            m_MaterialReferences.resize(slot + 1, 0);
            m_MaterialKeys.resize(slot + 1);
        }
        m_MaterialReferences[slot] = 0;
        m_MaterialKeys[slot] = key;
        m_MaterialByKey[key] = slot;
        if (material.shadingModel == shaderio::ShadingModelCustomLit)
            ++m_CustomLitMaterials;
        if (material.graphSlot != 0xFFFFFFFFu)
            ++m_GraphMaterials;
        if (HasVertexOffset(material))
            ++m_OffsetMaterials;
        if (HasExtendedShading(material))
            ++m_ExtendedShadingMaterials;
        return slot;
    }

    void GpuScene::UpdateMaterial(uint32_t materialSlot, const shaderio::GpuMaterial& material)
    {
        if (std::memcmp(&m_Materials.Get(materialSlot), &material, sizeof(material)) == 0)
            return;

        const bool bucketsChange = !SameBucketInputs(m_Materials.Get(materialSlot), material);
        const bool lookChanges = !SameLook(m_Materials.Get(materialSlot), material);
        const bool wasCustomLit = m_Materials.Get(materialSlot).shadingModel == shaderio::ShadingModelCustomLit;
        const bool isCustomLit = material.shadingModel == shaderio::ShadingModelCustomLit;
        m_CustomLitMaterials += (isCustomLit ? 1u : 0u) - (wasCustomLit ? 1u : 0u);
        const bool hadGraph = m_Materials.Get(materialSlot).graphSlot != 0xFFFFFFFFu;
        const bool hasGraph = material.graphSlot != 0xFFFFFFFFu;
        m_GraphMaterials += (hasGraph ? 1u : 0u) - (hadGraph ? 1u : 0u);
        m_OffsetMaterials += (HasVertexOffset(material) ? 1u : 0u) - (HasVertexOffset(m_Materials.Get(materialSlot)) ? 1u : 0u);
        m_ExtendedShadingMaterials += (HasExtendedShading(material) ? 1u : 0u) - (HasExtendedShading(m_Materials.Get(materialSlot)) ? 1u : 0u);
        m_Materials.Edit(materialSlot) = material;

        // Instances copy material fields into their ray tracing records; alpha mode, unlit and double-sided also pick the
        // draw bucket and the TLAS flags.
        for (uint32_t instanceSlot = 0; instanceSlot < m_InstanceStates.size(); ++instanceSlot)
        {
            const InstanceState& state = m_InstanceStates[instanceSlot];
            if (state.Material != materialSlot)
                continue;

            RefreshCaptured(instanceSlot);
            if (state.Mesh != InvalidSlot && !state.Hidden && lookChanges)
                MarkChanged(state); // (its colors, alpha cutout, double-sidedness: what a capture or shadow map drew)
            WriteRayTracingInstance(instanceSlot);
            if (!bucketsChange || state.Mesh == InvalidSlot || state.Hidden)
                continue;

            RemoveFromBucket(instanceSlot);
            InsertIntoBucket(instanceSlot);
            WriteTlasInstance(instanceSlot);
        }
    }

    void GpuScene::ForEachMaterial(const std::function<void(uint32_t materialSlot, const GpuMaterialKey& key)>& function) const
    {
        for (const auto& [key, slot] : m_MaterialByKey)
            function(slot, key);
    }

    namespace
    {
        glm::vec4 WorldBoundingSphere(const shaderio::GpuMesh& mesh, const glm::mat4& world)
        {
            const float scale = std::max({ glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])) });
            const float radius = 0.5f * glm::length(glm::max(mesh.boundsMax - mesh.boundsMin, glm::vec3(0.0f))) * scale;
            const glm::vec3 center = glm::vec3(world * glm::vec4(0.5f * (mesh.boundsMin + mesh.boundsMax), 1.0f));
            return glm::vec4(center, radius);
        }
    }

    uint32_t GpuScene::AddInstance(uint32_t meshSlot, uint32_t materialSlot, const glm::dmat4& worldTransform, int32_t entityID, bool hidden,
                                   bool rayTracedOnly, bool editorProxy, bool distant)
    {
        const uint32_t slot = m_Instances.Allocate();
        m_Transforms.Grow(slot + 1);
        m_RayTracingInstances.Grow(slot + 1);
        if (m_InstanceStates.size() <= slot)
            m_InstanceStates.resize(slot + 1);
        if (m_WorldTranslations.size() <= slot)
            m_WorldTranslations.resize(slot + 1);
        m_WorldTranslations[slot] = glm::dvec3(worldTransform[3]);
        const glm::mat4 world = Math::RelativeTo(worldTransform, m_RenderOrigin);

        shaderio::GpuInstance& instance = m_Instances.Edit(slot);
        instance.meshIndex = meshSlot;
        instance.materialIndex = materialSlot;
        instance.boneMatrixOffset = NoBoneMatrices;
        m_SkinnedInstances.erase(slot); // (a reused slot)
        instance.skinnedVertexOffset = shaderio::NoSkinnedVertices;
        instance.entityID = entityID;
        instance.flags = 0;

        shaderio::GpuTransform& transform = m_Transforms.Edit(slot);
        transform.world = world;
        transform.normal = glm::transpose(glm::inverse(world));
        transform.previousWorld = world;

        m_InstanceStates[slot] = InstanceState{ .Mesh = meshSlot, .Material = materialSlot, .Hidden = hidden,
                                                .RayTracedOnly = rayTracedOnly, .NoRayTracing = editorProxy, .Distant = distant, .EditorProxy = editorProxy,
                                                .WorldSphere = WorldBoundingSphere(m_Meshes.Get(meshSlot), world) };
        ++m_MaterialReferences[materialSlot];
        ++m_InstanceCount;
        RefreshCaptured(slot);
        WriteRayTracingInstance(slot);
        if (!hidden)
        {
            if (!rayTracedOnly) // (nothing a raster view drew changes)
                MarkChanged(m_InstanceStates[slot]);
            InsertIntoBucket(slot);
        }

        if (m_TlasInstances.size() <= slot)
        {
            m_TlasInstances.resize(slot + 1);
        }
        if (slot < m_TlasCulled.size())
            m_TlasCulled[slot] = 0; // (a reused slot: culling decides again for this instance)
        WriteTlasInstance(slot);
        return slot;
    }

    void GpuScene::RemoveInstance(uint32_t instanceSlot)
    {
        if (instanceSlot >= m_InstanceStates.size())
            return;

        // Removing the same instance twice (the entity is destroyed and its mesh component's signal fires) must not
        // release its material a second time: a free slot holds InvalidSlot for both.
        InstanceState& state = m_InstanceStates[instanceSlot];
        if (state.Mesh == InvalidSlot && state.Material == InvalidSlot)
            return;

        if (state.Mesh != InvalidSlot && !state.Hidden && !state.RayTracedOnly)
            MarkChanged(state);
        RemoveFromBucket(instanceSlot);
        ReleaseMaterial(state.Material);
        state = InstanceState{};
        m_SkinnedInstances.erase(instanceSlot);
        WriteTlasInstance(instanceSlot);

        m_Instances.Free(instanceSlot);
        --m_InstanceCount;
    }

    void GpuScene::SetInstanceHidden(uint32_t instanceSlot, bool hidden)
    {
        if (instanceSlot >= m_InstanceStates.size())
            return;
        InstanceState& state = m_InstanceStates[instanceSlot];
        if (state.Material == InvalidSlot || state.Hidden == hidden)
            return;

        state.Hidden = hidden;
        if (state.Mesh == InvalidSlot)
            return; // deactivated (its mesh went): registered again by its owner
        if (!state.RayTracedOnly)
            MarkChanged(state);
        if (hidden)
            RemoveFromBucket(instanceSlot);
        else
            InsertIntoBucket(instanceSlot);
        WriteTlasInstance(instanceSlot);
    }

    void GpuScene::SetInstanceRayTracedOnly(uint32_t instanceSlot, bool rayTracedOnly)
    {
        if (instanceSlot >= m_InstanceStates.size())
            return;
        InstanceState& state = m_InstanceStates[instanceSlot];
        if (state.Material == InvalidSlot || state.RayTracedOnly == rayTracedOnly)
            return;
        const bool shown = state.Mesh != InvalidSlot && !state.Hidden;
        if (shown)
        {
            MarkChanged(state); // (the raster views stop or start drawing it)
            RemoveFromBucket(instanceSlot);
        }
        state.RayTracedOnly = rayTracedOnly;
        if (shown)
            InsertIntoBucket(instanceSlot);
        WriteTlasInstance(instanceSlot);
    }

    void GpuScene::RemoveAllInstances()
    {
        for (uint32_t instanceSlot = 0; instanceSlot < m_InstanceStates.size(); ++instanceSlot)
        {
            if (m_InstanceStates[instanceSlot].Material != InvalidSlot)
                RemoveInstance(instanceSlot);
        }
    }

    void GpuScene::SetTransform(uint32_t instanceSlot, const glm::dmat4& worldTransform)
    {
        m_WorldTranslations[instanceSlot] = glm::dvec3(worldTransform[3]);
        const glm::mat4 world = Math::RelativeTo(worldTransform, m_RenderOrigin);
        InstanceState& state = m_InstanceStates[instanceSlot];
        shaderio::GpuTransform& transform = m_Transforms.Edit(instanceSlot);

        // The first move of a frame keeps last frame's world as the previous transform.
        if (state.LastMovedFrame != m_Frame)
        {
            if (state.LastMovedFrame == ~0ull)
                m_MovedInstances.push_back(instanceSlot);
            transform.previousWorld = transform.world;
            state.LastMovedFrame = m_Frame;
        }
        // Set again to where it is (a parent marked dirty, a script writing the same transform): nothing a cached view drew changed,
        // so the shadow cascades and irradiance probes around it are left as they are.
        const bool moved = transform.world != world;
        transform.world = world;
        transform.normal = glm::transpose(glm::inverse(world));
        if (state.Mesh != InvalidSlot && moved)
        {
            if (!state.Hidden)
                MarkChanged(state); // where it was
            state.WorldSphere = WorldBoundingSphere(m_Meshes.Get(state.Mesh), world);
            // What keeps moving (a weapon in the hand, a fan, a lift) would have the light probes around it captured again every frame, and
            // each only to be wrong the next: left out from its RestlessMoves-th move until it rests (UpdateRestless).
            if (state.Moves == 0 || m_Frame - state.MovedAt > RestFrames)
                state.Moves = 1;
            else if (state.MovedAt != m_Frame) // (a parent and the thing itself in one frame: one move)
                ++state.Moves;
            state.MovedAt = m_Frame;
            if (state.Moves >= RestlessMoves && !state.Restless)
            {
                state.Restless = true;
                m_Restless.push_back(instanceSlot);
            }
            RefreshCaptured(instanceSlot);
            if (!state.Hidden)
                MarkChanged(state);
        }

        m_RayTracingInstances.Edit(instanceSlot).normalMatrix = transform.normal;
        WriteTlasInstance(instanceSlot);
    }

    void GpuScene::SetRenderOrigin(const glm::dvec3& origin)
    {
        if (origin == m_RenderOrigin)
            return;
        // Positions relative to the old origin are this much farther along relative to the new one. The origins sit on a coarse
        // grid (Renderer::updateRenderOrigin), so the shift is exact in float.
        const glm::vec3 shift = glm::vec3(m_RenderOrigin - origin);
        m_RenderOrigin = origin;
        m_OriginMoved = true;
        for (uint32_t instanceSlot = 0; instanceSlot < m_InstanceStates.size(); ++instanceSlot)
        {
            InstanceState& state = m_InstanceStates[instanceSlot];
            if (state.Material == InvalidSlot)
                continue;
            shaderio::GpuTransform& transform = m_Transforms.Edit(instanceSlot);
            transform.world[3] = glm::vec4(glm::vec3(m_WorldTranslations[instanceSlot] - origin), transform.world[3][3]);
            // Moved this frame: last frame's place, carried over; still: exactly its world (no rounding left as motion).
            if (state.LastMovedFrame == m_Frame)
                transform.previousWorld[3] += glm::vec4(shift, 0.0f);
            else
                transform.previousWorld = transform.world;
            transform.normal = glm::transpose(glm::inverse(transform.world));
            state.WorldSphere += glm::vec4(shift, 0.0f);
            state.PosedSphere += glm::vec4(shift, 0.0f);
            m_RayTracingInstances.Edit(instanceSlot).normalMatrix = transform.normal;
            WriteTlasInstance(instanceSlot);
        }
    }

    void GpuScene::SetBoneMatrixOffset(uint32_t instanceSlot, uint32_t boneMatrixOffset)
    {
        if (m_Instances.Get(instanceSlot).boneMatrixOffset != boneMatrixOffset)
            m_Instances.Edit(instanceSlot).boneMatrixOffset = boneMatrixOffset;
        // Deformed (compute skinning) while it has bones or morph targets.
        if (boneMatrixOffset != NoBoneMatrices || m_InstanceStates[instanceSlot].Morphs)
            m_SkinnedInstances.insert(instanceSlot);
        else if (m_SkinnedInstances.erase(instanceSlot) != 0)
            SetSkinnedVertexOffset(instanceSlot, shaderio::NoSkinnedVertices); // (no longer skinned: drawn from the mesh's vertices)
        if (boneMatrixOffset == NoBoneMatrices && (m_Instances.Get(instanceSlot).flags & shaderio::GpuInstancePosed) != 0)
        {
            m_Instances.Edit(instanceSlot).flags &= ~shaderio::GpuInstancePosed;
            m_InstanceStates[instanceSlot].PosedSphere = glm::vec4(0.0f);
            m_InstanceStates[instanceSlot].PoseHash = 0;
        }
        RefreshCaptured(instanceSlot);
    }

    void GpuScene::RefreshCaptured(uint32_t instanceSlot)
    {
        const InstanceState& state = m_InstanceStates[instanceSlot];
        if (state.Mesh == InvalidSlot || state.Material == InvalidSlot)
            return;
        bool left = m_Instances.Get(instanceSlot).boneMatrixOffset != NoBoneMatrices || state.Morphs || state.Restless;
        const bool moving = left || HasVertexOffset(m_Materials.Get(state.Material));
        if (!left && state.WorldSphere.w < m_CaptureMinimumRadius)
        {
            const shaderio::GpuMaterial& material = m_Materials.Get(state.Material);
            const glm::vec3 emitted = material.emissiveFactor * material.emissiveStrength;
            left = std::max({ emitted.x, emitted.y, emitted.z }) <= 0.0f && material.graphSlot == 0xFFFFFFFFu;
        }
        const uint32_t flags = m_Instances.Get(instanceSlot).flags;
        const uint32_t wanted = (flags & ~(shaderio::GpuInstanceNotCaptured | shaderio::GpuInstanceMoving)) |
                                (left ? shaderio::GpuInstanceNotCaptured : 0u) | (moving ? shaderio::GpuInstanceMoving : 0u);
        if (wanted != flags)
            m_Instances.Edit(instanceSlot).flags = wanted;
        // From one layer of the kept shadow maps to the other: the still one changed.
        if (((wanted ^ flags) & shaderio::GpuInstanceMoving) != 0 && !state.Hidden && !state.Distant)
            m_ChangedUncaptured.push_back(state.PosedSphere.w > 0.0f ? state.PosedSphere : state.WorldSphere);
    }

    void GpuScene::UpdateRestless()
    {
        std::erase_if(m_Restless, [this](uint32_t instanceSlot)
        {
            InstanceState& state = m_InstanceStates[instanceSlot];
            if (!state.Restless) // (removed; the slot may be another instance's by now)
                return true;
            if (m_Frame - state.MovedAt <= RestFrames)
                return false;
            state.Restless = false;
            state.Moves = 0;
            RefreshCaptured(instanceSlot);
            if (state.Mesh != InvalidSlot && !state.Hidden)
                MarkChanged(state);
            return true;
        });
    }

    void GpuScene::SetCaptureMinimumRadius(float radius)
    {
        if (std::exchange(m_CaptureMinimumRadius, radius) == radius)
            return;
        for (uint32_t instanceSlot = 0; instanceSlot < m_InstanceStates.size(); ++instanceSlot)
            RefreshCaptured(instanceSlot);
    }

    void GpuScene::UpdatePosedBounds(std::span<const glm::mat4> bones, std::span<const float> morphWeights)
    {
        if (m_ChangedUncaptured.size() + m_ChangedMoving.size() >= 65536) // (unread for long, as MarkChanged)
        {
            m_ChangedUncaptured.clear();
            m_ChangedMoving.clear();
            m_ChangesLost = true;
        }
        // An entity's submeshes share their joint matrices: hashed once.
        uint32_t hashedOffset = NoBoneMatrices;
        uint64_t bonesHash = 0;
        const auto hash = [](uint64_t seed, const void* data, size_t bytes)
        {
            const auto* words = static_cast<const uint32_t*>(data);
            for (size_t index = 0; index < bytes / sizeof(uint32_t); ++index)
                seed = (seed ^ words[index]) * 0x100000001B3ull;
            return seed;
        };
        for (uint32_t instanceSlot : m_SkinnedInstances)
        {
            InstanceState& state = m_InstanceStates[instanceSlot];
            if (state.Mesh == InvalidSlot || state.Material == InvalidSlot)
                continue;
            const shaderio::GpuInstance& instance = m_Instances.Get(instanceSlot);
            const SkinBounds* bounds = m_MeshSkinBounds[state.Mesh].get();
            SkinBounds::Box box;
            uint64_t pose = 0;
            if (bounds && instance.boneMatrixOffset < bones.size())
            {
                std::span<const float> weights = state.Morphs ? std::span<const float>(state.Morphs->DefaultWeights) : std::span<const float>();
                if (state.Morphs && state.MorphWeightOffset != shaderio::NoMorphWeights && state.MorphWeightOffset + state.Morphs->Names.size() <= morphWeights.size())
                    weights = morphWeights.subspan(state.MorphWeightOffset, state.Morphs->Names.size());
                const std::span<const glm::mat4> own = bones.subspan(instance.boneMatrixOffset);
                box = bounds->Pose(own, weights);
                if (box.IsValid())
                {
                    // (up to the highest bone the mesh uses: what follows in the list is another entity's)
                    if (instance.boneMatrixOffset != hashedOffset)
                    {
                        hashedOffset = instance.boneMatrixOffset;
                        bonesHash = 0xCBF29CE484222325ull;
                    }
                    for (const SkinBounds::Bone& bone : bounds->Bones)
                        bonesHash = hash(bonesHash, &own[bone.Index], sizeof(glm::mat4));
                    pose = hash(bonesHash, weights.data(), weights.size_bytes()) | 1ull;
                }
            }
            const glm::mat4& world = m_Transforms.Get(instanceSlot).world;
            pose = pose != 0 ? hash(pose, &world, sizeof(world)) | 1ull : 0ull;
            if (pose != 0 && pose == state.PoseHash)
                continue; // stands still
            const glm::vec4 before = state.PosedSphere.w > 0.0f ? state.PosedSphere : glm::vec4(glm::vec3(state.WorldSphere), 2.0f * state.WorldSphere.w);
            state.PoseHash = pose;
            state.PosedSphere = glm::vec4(0.0f);
            if (box.IsValid())
            {
                shaderio::GpuMesh posed{};
                posed.boundsMin = box.Min;
                posed.boundsMax = box.Max;
                state.PosedSphere = WorldBoundingSphere(posed, world);
                shaderio::GpuInstance& edited = m_Instances.Edit(instanceSlot);
                edited.flags |= shaderio::GpuInstancePosed;
                edited.posedMin = box.Min;
                edited.posedMax = box.Max;
            }
            else if ((instance.flags & shaderio::GpuInstancePosed) != 0)
                m_Instances.Edit(instanceSlot).flags &= ~shaderio::GpuInstancePosed;
            if (state.Bucket != RenderBucket::Count)
            {
                m_ChangedMoving.push_back(before);
                m_ChangedMoving.push_back(state.PosedSphere.w > 0.0f ? state.PosedSphere : glm::vec4(glm::vec3(state.WorldSphere), 2.0f * state.WorldSphere.w));
            }
        }
    }

    void GpuScene::SetInstanceMorphs(uint32_t instanceSlot, std::shared_ptr<const MorphTargetInfo> morphs)
    {
        if (instanceSlot >= m_InstanceStates.size())
            return;
        m_InstanceStates[instanceSlot].Morphs = std::move(morphs);
        m_InstanceStates[instanceSlot].MorphWeightOffset = shaderio::NoMorphWeights;
        SetBoneMatrixOffset(instanceSlot, m_Instances.Get(instanceSlot).boneMatrixOffset); // in or out of the deformed set
    }

    void GpuScene::SetMorphWeightOffset(uint32_t instanceSlot, uint32_t offset)
    {
        if (instanceSlot < m_InstanceStates.size())
            m_InstanceStates[instanceSlot].MorphWeightOffset = offset;
    }

    void GpuScene::ResetMorphWeightOffsets()
    {
        for (uint32_t instanceSlot : m_SkinnedInstances)
            m_InstanceStates[instanceSlot].MorphWeightOffset = shaderio::NoMorphWeights;
    }

    void GpuScene::SetSkinnedVertexOffset(uint32_t instanceSlot, uint32_t skinnedVertexOffset)
    {
        if (m_Instances.Get(instanceSlot).skinnedVertexOffset != skinnedVertexOffset)
            m_Instances.Edit(instanceSlot).skinnedVertexOffset = skinnedVertexOffset;
    }

    void GpuScene::SetInstanceRayTracingGeometry(uint32_t instanceSlot, uint64_t blasAddressOverride, uint64_t skinnedVertexAddress)
    {
        if (instanceSlot >= m_InstanceStates.size())
            return;
        InstanceState& state = m_InstanceStates[instanceSlot];
        if (state.Mesh == InvalidSlot || state.Material == InvalidSlot)
            return;

        if (state.BlasAddressOverride != blasAddressOverride)
        {
            state.BlasAddressOverride = blasAddressOverride;
            WriteTlasInstance(instanceSlot);
        }
        if (state.SkinnedVertexAddress != skinnedVertexAddress)
        {
            state.SkinnedVertexAddress = skinnedVertexAddress;
            WriteRayTracingInstance(instanceSlot);
        }
    }

    void GpuScene::TakeChangedBounds(std::vector<glm::vec4>& outSpheres, uint32_t& outChangedCount, uint32_t& outStillCount, bool& outMoved, bool& outLost)
    {
        UpdateRestless();
        outSpheres.swap(m_ChangedSpheres);
        m_ChangedSpheres.clear();
        outChangedCount = static_cast<uint32_t>(outSpheres.size());
        outMoved = std::exchange(m_OriginMoved, false);
        outLost = std::exchange(m_ChangesLost, false);
        // Posed anew, or left out by every capture.
        outSpheres.insert(outSpheres.end(), m_ChangedUncaptured.begin(), m_ChangedUncaptured.end());
        m_ChangedUncaptured.clear();
        outStillCount = static_cast<uint32_t>(outSpheres.size());
        outSpheres.insert(outSpheres.end(), m_ChangedMoving.begin(), m_ChangedMoving.end());
        m_ChangedMoving.clear();
        // Moved every frame by a material graph's World Position Offset (it may animate: Time): its bounds grown by the offset's Max
        // Displacement (Unreal's virtual shadow maps invalidate World Position Offset materials every frame too).
        if (m_OffsetMaterials > 0)
        {
            for (const InstanceState& state : m_InstanceStates)
            {
                if (state.Mesh == InvalidSlot || state.Material == InvalidSlot || state.Bucket == RenderBucket::Count || state.Hidden)
                    continue;
                const shaderio::GpuMaterial& material = m_Materials.Get(state.Material);
                if (HasVertexOffset(material))
                    outSpheres.push_back(glm::vec4(glm::vec3(state.WorldSphere), state.WorldSphere.w + material.graphMaxDisplacement));
            }
        }
    }

    void GpuScene::GetVertexOffsetInstances(std::vector<uint32_t>& outSlots) const
    {
        outSlots.clear();
        if (m_OffsetMaterials == 0)
            return;
        for (uint32_t instanceSlot = 0; instanceSlot < m_InstanceStates.size(); ++instanceSlot)
        {
            const InstanceState& state = m_InstanceStates[instanceSlot];
            if (state.Mesh == InvalidSlot || state.Material == InvalidSlot || state.Bucket == RenderBucket::Count || state.Hidden)
                continue;
            if (HasVertexOffset(m_Materials.Get(state.Material)))
                outSlots.push_back(instanceSlot);
        }
    }

    bool GpuScene::UpdateDrawList(const glm::vec3& cameraPosition, std::vector<uint32_t>& drawList, std::array<uint32_t, RenderBucketCount + 1>& outBucketStarts)
    {
        const bool rebuild = std::exchange(m_BucketsChanged, false);
        if (rebuild)
            drawList.clear();

        bool changed = rebuild;
        uint32_t start = 0;
        for (size_t bucketIndex = 0; bucketIndex < RenderBucketCount; ++bucketIndex)
        {
            const std::vector<uint32_t>& bucket = m_Buckets[bucketIndex];
            outBucketStarts[bucketIndex] = start;

            if (IsTransparentBucket(static_cast<RenderBucket>(bucketIndex)))
            {
                // Back to front by instance origin, every frame.
                m_TransparentSort.clear();
                for (uint32_t instanceSlot : bucket)
                {
                    const glm::vec3 position(m_Transforms.Get(instanceSlot).world[3]);
                    m_TransparentSort.emplace_back(glm::length(position - cameraPosition), instanceSlot);
                }
                std::sort(m_TransparentSort.begin(), m_TransparentSort.end(),
                          [](const auto& a, const auto& b) { return a.first > b.first; });

                if (rebuild)
                    drawList.resize(start + bucket.size());
                for (size_t index = 0; index < m_TransparentSort.size(); ++index)
                {
                    uint32_t& entry = drawList[start + index];
                    changed |= entry != m_TransparentSort[index].second;
                    entry = m_TransparentSort[index].second;
                }
            }
            else if (rebuild)
            {
                drawList.insert(drawList.end(), bucket.begin(), bucket.end());
            }

            start += static_cast<uint32_t>(bucket.size());
        }
        outBucketStarts[RenderBucketCount] = start;
        return changed;
    }

    void GpuScene::PrepareUploads(uint32_t frameSlot, std::vector<nri::Buffer>& outReleased)
    {
        // Instances that did not move this frame: their previous transform becomes their world.
        std::erase_if(m_MovedInstances, [this](uint32_t instanceSlot)
        {
            const InstanceState& state = m_InstanceStates[instanceSlot];
            if (state.LastMovedFrame == m_Frame)
                return false;

            if (state.Material != InvalidSlot)
            {
                const shaderio::GpuTransform& transform = m_Transforms.Get(instanceSlot);
                if (transform.previousWorld != transform.world)
                    m_Transforms.Edit(instanceSlot).previousWorld = transform.world;
            }
            m_InstanceStates[instanceSlot].LastMovedFrame = ~0ull;
            return true;
        });
        ++m_Frame;

        m_Instances.PrepareUpload(frameSlot, outReleased);
        m_Transforms.PrepareUpload(frameSlot, outReleased);
        m_Materials.PrepareUpload(frameSlot, outReleased);
        m_Meshes.PrepareUpload(frameSlot, outReleased);
        m_RayTracingInstances.PrepareUpload(frameSlot, outReleased);
    }

    bool GpuScene::HasUploads(uint32_t frameSlot) const
    {
        return m_Instances.HasUpload(frameSlot) || m_Transforms.HasUpload(frameSlot) ||
               m_Materials.HasUpload(frameSlot) || m_Meshes.HasUpload(frameSlot) || m_RayTracingInstances.HasUpload(frameSlot);
    }

    void GpuScene::RecordUploads(nri::CommandBuffer& cmd, uint32_t frameSlot) const
    {
        m_Instances.RecordUpload(cmd, frameSlot);
        m_Transforms.RecordUpload(cmd, frameSlot);
        m_Materials.RecordUpload(cmd, frameSlot);
        m_Meshes.RecordUpload(cmd, frameSlot);
        m_RayTracingInstances.RecordUpload(cmd, frameSlot);
    }

    void GpuScene::InsertIntoBucket(uint32_t instanceSlot)
    {
        InstanceState& state = m_InstanceStates[instanceSlot];
        if (state.EditorProxy)
        {
            if (!state.InEditorProxyList)
            {
                state.InEditorProxyList = true;
                state.EditorProxyIndex = static_cast<uint32_t>(m_EditorProxyInstances.size());
                m_EditorProxyInstances.push_back(instanceSlot);
            }
            return;
        }
        if (state.RayTracedOnly)
        {
            if (!state.InRayList)
            {
                state.InRayList = true;
                state.RayListIndex = static_cast<uint32_t>(m_RayTracedOnly.size());
                m_RayTracedOnly.push_back(instanceSlot);
            }
            return;
        }
        state.Bucket = SelectRenderBucket(m_Materials.Get(state.Material));

        std::vector<uint32_t>& bucket = m_Buckets[static_cast<size_t>(state.Bucket)];
        state.BucketIndex = static_cast<uint32_t>(bucket.size());
        bucket.push_back(instanceSlot);
        m_BucketsChanged = true;
    }

    void GpuScene::RemoveFromBucket(uint32_t instanceSlot)
    {
        InstanceState& state = m_InstanceStates[instanceSlot];
        if (state.InEditorProxyList)
        {
            const uint32_t moved = m_EditorProxyInstances.back();
            m_EditorProxyInstances[state.EditorProxyIndex] = moved;
            m_InstanceStates[moved].EditorProxyIndex = state.EditorProxyIndex;
            m_EditorProxyInstances.pop_back();
            state.InEditorProxyList = false;
            return;
        }
        if (state.InRayList)
        {
            const uint32_t moved = m_RayTracedOnly.back();
            m_RayTracedOnly[state.RayListIndex] = moved;
            m_InstanceStates[moved].RayListIndex = state.RayListIndex;
            m_RayTracedOnly.pop_back();
            state.InRayList = false;
            return;
        }
        if (state.Bucket == RenderBucket::Count)
            return;

        m_BucketsChanged = true;
        std::vector<uint32_t>& bucket = m_Buckets[static_cast<size_t>(state.Bucket)];
        const uint32_t moved = bucket.back();
        bucket[state.BucketIndex] = moved;
        m_InstanceStates[moved].BucketIndex = state.BucketIndex;
        bucket.pop_back();
        state.Bucket = RenderBucket::Count;
    }

    void GpuScene::WriteTlasInstance(uint32_t instanceSlot)
    {
        if (instanceSlot >= m_TlasInstances.size())
            return;

        const InstanceState& state = m_InstanceStates[instanceSlot];
        nri::AccelerationStructureInstance record{};
        const uint64_t blasAddress = state.Mesh != InvalidSlot
                                         ? (state.BlasAddressOverride != 0 ? state.BlasAddressOverride : m_MeshBlasAddresses[state.Mesh])
                                         : 0;
        if (blasAddress != 0 && !state.NoRayTracing && (IsRayTracedBucket(state.Bucket) || state.InRayList))
        {
            // Column-major world matrix -> row-major 3x4.
            const glm::mat4& world = m_Transforms.Get(instanceSlot).world;
            for (int row = 0; row < 3; ++row)
            {
                for (int column = 0; column < 4; ++column)
                    record.transform.matrix[row][column] = world[column][row];
            }

            const shaderio::GpuMaterial& material = m_Materials.Get(state.Material);
            record.instanceCustomIndex = instanceSlot;
            record.mask = 0x01;
            record.instanceShaderBindingTableRecordOffset =
                (material.alphaMode == static_cast<uint32_t>(AlphaMode::Opaque)) ? 0 : 1;
            record.flags = 0;
            // Opaque geometry skips any-hit. Mask and blend geometry both require any-hit; blend uses stochastic
            // coverage rather than a fixed cutoff so it remains unbiased in a path tracer. Transmissive (glass) is non-opaque
            // too, whatever its alpha mode: rays that must see through it (shadows, refraction, AO) decide in their query loop,
            // and every other ray keeps the hardware's own opaque acceptance -- they used to force every triangle non-opaque
            // (RAY_FLAG_FORCE_NON_OPAQUE) to reach the glass, which made a closest-hit query visit the whole scene in the shader.
            // Any transmission keeps the instance non-opaque for rays (the path tracer's shadow rays pass curtains and thin glass,
            // tinted); the hybrid passes' loops decide by shaderio::SeeThroughTransmission themselves.
            if (material.alphaMode == static_cast<uint32_t>(AlphaMode::Opaque) && material.transmissionFactor <= 0.0f)
                record.flags |= 0x04;
            else
                record.flags |= 0x08;
            if (material.doubleSided != 0)
                record.flags |= 0x01; // TRIANGLE_FACING_CULL_DISABLE
            record.accelerationStructureReference = blasAddress;
        }

        nri::AccelerationStructureInstance& current = m_TlasInstances[instanceSlot];
        if (std::memcmp(&current, &record, sizeof(record)) == 0)
            return;

        const int32_t referenceChange = (record.accelerationStructureReference != 0 ? 1 : 0) - (current.accelerationStructureReference != 0 ? 1 : 0);
        m_TlasInstanceCount += referenceChange;
        if (instanceSlot < m_TlasCulled.size() && m_TlasCulled[instanceSlot] != 0)
            m_TlasCulledCount += referenceChange; // (a culled instance whose BLAS came or went)
        if (record.accelerationStructureReference != 0 || current.accelerationStructureReference != 0)
            m_TlasChanged = true;
        current = record;
    }

    void GpuScene::WriteTlasInstances(std::span<nri::AccelerationStructureInstance> outInstances) const
    {
        size_t written = 0;
        for (size_t bucketIndex = 0; bucketIndex <= static_cast<size_t>(RenderBucket::Count); ++bucketIndex)
        {
            // (the buckets, then the ray traced only instances)
            for (uint32_t instanceSlot : bucketIndex < static_cast<size_t>(RenderBucket::Count) ? m_Buckets[bucketIndex] : m_RayTracedOnly)
            {
                const nri::AccelerationStructureInstance& record = m_TlasInstances[instanceSlot];
                if (record.accelerationStructureReference == 0 || (instanceSlot < m_TlasCulled.size() && m_TlasCulled[instanceSlot] != 0))
                    continue;

                // The buffer is sized from the running count; writing past it would run into whatever follows the
                // mapping, so a drift is reported and dropped instead.
                if (written >= outInstances.size())
                {
                    NOX_CORE_ERROR("TLAS instance count {} is below the ray traced instances in the buckets", outInstances.size());
                    return;
                }
                outInstances[written++] = record;
            }
        }
    }

    bool GpuScene::ComputeWorldBounds(glm::vec3& outMin, glm::vec3& outMax) const
    {
        outMin = glm::vec3(std::numeric_limits<float>::max());
        outMax = glm::vec3(-std::numeric_limits<float>::max());
        bool any = false;
        for (const InstanceState& state : m_InstanceStates)
        {
            if (state.Mesh == InvalidSlot || state.Bucket == RenderBucket::Count || state.WorldSphere.w <= 0.0f)
                continue;
            const glm::vec3 center(state.WorldSphere);
            outMin = glm::min(outMin, center - state.WorldSphere.w);
            outMax = glm::max(outMax, center + state.WorldSphere.w);
            any = true;
        }
        return any;
    }

    void GpuScene::UpdateTlasCulling(const TlasCulling& culling)
    {
        ++m_CullingFrame;
        m_TlasCulled.resize(m_TlasInstances.size(), 0);
        m_MeshLastTraced.resize(m_MeshBlasAddresses.size(), 0);
        m_TlasCulledCount = 0;
        const float cullDistance = std::max(culling.Radius, 0.0f);
        // The angle a sphere covers, 2 asin(r / d), is under a limit A where r < d sin(A / 2): no asin per instance.
        const float sinHalfAngle = std::sin(std::min(culling.MinAngle * 0.5f, glm::half_pi<float>()));
        const float sinHalfAngleKept = std::sin(std::min(culling.MinAngle * 1.1f * 0.5f, glm::half_pi<float>())); // (hysteresis)
        for (uint32_t slot = 0; slot < static_cast<uint32_t>(m_InstanceStates.size()) && slot < m_TlasCulled.size(); ++slot)
        {
            const InstanceState& state = m_InstanceStates[slot];
            const bool traced = state.Mesh != InvalidSlot && state.Material != InvalidSlot && !state.NoRayTracing && (IsRayTracedBucket(state.Bucket) || state.InRayList);
            bool culled = false;
            if (traced && culling.Enabled)
            {
                const float radius = state.WorldSphere.w;
                const float centerDistance = glm::length(glm::vec3(state.WorldSphere) - culling.Camera);
                const float distance = std::max(centerDistance - radius, 0.0f);
                const bool wasCulled = m_TlasCulled[slot] != 0;
                culled = wasCulled ? distance > cullDistance * 0.9f && radius < centerDistance * sinHalfAngleKept
                                   : distance > cullDistance && radius < centerDistance * sinHalfAngle;
            }
            if (traced && !culled)
                m_MeshLastTraced[state.Mesh] = m_CullingFrame;

            const bool hasRecord = m_TlasInstances[slot].accelerationStructureReference != 0;
            if ((m_TlasCulled[slot] != 0) != culled && hasRecord)
                m_TlasChanged = true;
            m_TlasCulled[slot] = culled ? 1 : 0;
            if (culled && hasRecord)
                ++m_TlasCulledCount;
        }
    }

    float GpuScene::CollectEmissiveLights(std::vector<shaderio::EmissiveLightInstance>& outLights) const
    {
        outLights.clear();
        float total = 0.0f;
        for (uint32_t slot = 0; slot < static_cast<uint32_t>(m_TlasInstances.size()); ++slot)
        {
            if (m_TlasInstances[slot].accelerationStructureReference == 0)
                continue;
            const InstanceState& state = m_InstanceStates[slot];
            if (state.Mesh == InvalidSlot || state.Material == InvalidSlot)
                continue;
            const shaderio::GpuMaterial& material = m_Materials.Get(state.Material);
            const float luminance = glm::dot(material.emissiveFactor * material.emissiveStrength, glm::vec3(0.2126f, 0.7152f, 0.0722f));
            const shaderio::GpuMesh& mesh = m_Meshes.Get(state.Mesh);
            if (!(luminance > 0.0f) || mesh.triangleCount == 0 || mesh.vertexCount == 0)
                continue;

            // Its area, roughly: the surface of its bounds in the world (the axes' scale applied to the local box).
            const glm::mat4& world = m_Transforms.Get(slot).world;
            const glm::vec3 extent = glm::max(mesh.boundsMax - mesh.boundsMin, glm::vec3(0.0f)) *
                                     glm::vec3(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])));
            const float area = std::max(2.0f * (extent.x * extent.y + extent.y * extent.z + extent.z * extent.x), 1e-8f);
            const float weight = luminance * area;
            if (!std::isfinite(weight))
                continue;
            total += weight;
            // Its world bounds' center and radius, for the light grid's distances (EmissiveLightGrid.slang).
            const glm::vec3 center = glm::vec3(world * glm::vec4(0.5f * (mesh.boundsMin + mesh.boundsMax), 1.0f));
            const uint32_t triangleOffset = outLights.empty() ? 0u : outLights.back().triangleOffset + outLights.back().triangleCount;
            outLights.push_back({ slot, mesh.triangleCount, total, weight, center, 0.5f * glm::length(extent), triangleOffset });
        }
        return total;
    }

    void GpuScene::WriteRayTracingInstance(uint32_t instanceSlot)
    {
        const shaderio::GpuInstance& instance = m_Instances.Get(instanceSlot);
        const shaderio::GpuMaterial& material = m_Materials.Get(instance.materialIndex);
        const shaderio::GpuMesh& mesh = m_Meshes.Get(instance.meshIndex);

        shaderio::GpuRayTracingInstance& record = m_RayTracingInstances.Edit(instanceSlot);
        record.vertexBufferAddress = offsetBufferRef(m_GeometryVertexBase, uint64_t(mesh.verticesOffset) * sizeof(shaderio::PackedVertex));
        // Hit shading treats 0 as "no index buffer" (it then reads the vertices in triangle order).
        record.indexBufferAddress = mesh.indicesOffset == shaderio::NoGeometryRange
                                        ? 0
                                        : offsetBufferRef(m_GeometryIndexBase, uint64_t(mesh.indicesOffset) * sizeof(uint32_t));
        record.skinnedVertexBufferAddress = m_InstanceStates[instanceSlot].SkinnedVertexAddress;
        record.colorBufferAddress = (mesh.flags & shaderio::GpuMeshVertexColors) != 0
                                        ? offsetBufferRef(m_GeometryColorBase, uint64_t(mesh.verticesOffset) * sizeof(uint32_t))
                                        : 0;
        record.normalMatrix = m_Transforms.Get(instanceSlot).normal;
        record.baseColorFactor = material.baseColorFactor;
        record.diffuseFactor = material.diffuseFactor;
        record.specularFactor = material.specularFactor;
        record.emissiveFactor = glm::vec4(material.emissiveFactor, material.emissiveStrength);
        record.emissiveTextureIndex = material.emissiveTextureIndex;
        record.baseColorTextureIndex = material.baseColorTextureIndex;
        record.alphaCutoff = material.alphaMaskCutoff;
        record.alphaMode = material.alphaMode;
        record.doubleSided = material.doubleSided;
        record.metallicFactor = material.metallicFactor;
        record.roughnessFactor = material.roughnessFactor;
        record.metallicRoughnessTextureIndex = material.metallicRoughnessTextureIndex;
        record.normalTextureIndex = material.normalTextureIndex;
        record.transmissionFactor = material.transmissionFactor;
        record.transmissionTextureIndex = material.transmissionTextureIndex;
        record.workflow = material.workflow;
        record.ior = material.ior;
        record.thickness = material.thickness;
        record.attenuationColor = material.attenuationColor;
        record.attenuationDistance = material.attenuationDistance;
        record.diffuseTransmission = material.diffuseTransmission;
        record.pathTracerFlags = material.pathTracerFlags;
        record.materialIndex = instance.materialIndex;
        record.lobes = material.lobes;
        // Hits read their textures through the base color's channel (from UV set 0: the hit shaders interpolate that one).
        const uint32_t channel = glm::min(static_cast<uint32_t>(glm::max(material.baseColorTextureSet, 0)), shaderio::MaterialUVChannels - 1);
        record.uvRow0 = material.uvRow0[channel];
        record.uvRow1 = material.uvRow1[channel];
        record.normalScale = material.normalScale;
        record.instanceSlot = instanceSlot; // (a material graph's Opacity Mask at a ray hit: World Position through the instance's transform)
    }

    void GpuScene::ReleaseMaterial(uint32_t materialSlot)
    {
        // A free instance slot has no material; releasing one would decrement far outside the reference table.
        if (materialSlot == InvalidSlot || materialSlot >= m_MaterialReferences.size())
            return;

        if (--m_MaterialReferences[materialSlot] != 0)
            return;

        m_MaterialByKey.erase(m_MaterialKeys[materialSlot]);
        if (m_Materials.Get(materialSlot).shadingModel == shaderio::ShadingModelCustomLit && m_CustomLitMaterials > 0)
            --m_CustomLitMaterials;
        if (m_Materials.Get(materialSlot).graphSlot != 0xFFFFFFFFu && m_GraphMaterials > 0)
            --m_GraphMaterials;
        if (HasVertexOffset(m_Materials.Get(materialSlot)) && m_OffsetMaterials > 0)
            --m_OffsetMaterials;
        if (HasExtendedShading(m_Materials.Get(materialSlot)) && m_ExtendedShadingMaterials > 0)
            --m_ExtendedShadingMaterials;
        m_Materials.Free(materialSlot);
    }
}

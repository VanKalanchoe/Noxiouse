#pragma once
// The saved edits of a scene's voxel world (docs/plans/Voxel_Plan_2026-11.md §1 Edits, VX5 part 2): what level design changed on top of the
// generated terrain and the stamp -- a log of brushes, compacted into chunk snapshots once the log grows larger than the chunks it
// changed. Saved with the scene (its text: undo history and packaged games carry it too), replayed by the world's build after
// generation and stamping. The generator settings' hash, the seed and the voxel size the edits were made on are stored with them: a
// world built on other terrain applies them anyway and says so (VoxelSceneWorld::Warning) instead of silently moving every dig.
//
// Immutable once made: the editor makes a new one per change (shared by the component, the world built from it and the undo history).

#include "VoxelBrush.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Nox::Voxel
{
    class VoxelWorld;
    class VoxelMaterialTable;

    struct VoxelEdits
    {
        // What the edits were made on.
        uint64_t GeneratorHash = 0; // VoxelGeneratorSettings::Hash() (0: no terrain)
        int32_t Seed = 0;
        float VoxelSize = 0.0f;     // metres
        // First the chunk snapshots (VoxelChunk::Encode: they replace those chunks whole), then the brushes in order.
        struct ChunkSnapshot
        {
            glm::ivec3 Chunk{ 0 };
            std::vector<uint8_t> Encoded;
        };
        std::vector<ChunkSnapshot> Chunks;
        struct Edit
        {
            VoxelBrush Brush;
            std::string MaterialName; // Add / Paint: the material by name (ids follow the table's order, names stay)
        };
        std::vector<Edit> Edits;

        bool Empty() const { return Chunks.empty() && Edits.empty(); }
        // A content hash (what a world built from these edits is told apart by; computed once -- the edits do not change after they
        // are shared).
        uint64_t Hash() const;
        mutable uint64_t CachedHash = 0;
        mutable bool HashCached = false;

        // Binary, zstd-compressed (a header with a version; Decode refuses anything malformed and says why).
        std::vector<uint8_t> Encode() const;
        static bool Decode(const std::vector<uint8_t>& data, VoxelEdits& out, std::string& error);
        // The same as base64 text (the scene file's "VoxelWorldEdits" key).
        std::string EncodeText() const;
        static bool DecodeText(const std::string& text, VoxelEdits& out, std::string& error);

        // A new log: these edits with one more brush.
        std::shared_ptr<const VoxelEdits> With(const VoxelBrush& brush, const std::string& materialName) const;
        // Compacted against the world they were applied to: every chunk the snapshots and brushes touched, encoded as it is now (no
        // brushes left). `touched` lists the chunks (the world's edit bookkeeping).
        // `stored`: an encoded chunk for one not in `world` (an endless world's edited chunks kept encoded while streamed out:
        // VoxelSceneWorld::RetainedEncoding) -- without it such a chunk would be snapshot empty, so endless worlds were never compacted.
        std::shared_ptr<const VoxelEdits> Compacted(const VoxelWorld& world, const std::vector<glm::ivec3>& touched,
                                                    const std::function<const std::vector<uint8_t>*(const glm::ivec3&)>& stored = {}) const;
        // Bytes the brushes take (encoded, before compression) against the snapshots': when the brushes outgrow them, compact.
        size_t BrushBytes() const;

        // Applies them to a world just generated and stamped: snapshots inserted, brushes applied (`mayLoad` as ApplyBrush's). Returns the
        // chunks touched; `missingMaterials` counts brushes whose material the table does not have (skipped).
        std::vector<glm::ivec3> ApplyTo(VoxelWorld& world, const VoxelMaterialTable& table, const std::function<bool(const glm::ivec3&)>& mayLoad,
                                        uint32_t& missingMaterials) const;
    };
}

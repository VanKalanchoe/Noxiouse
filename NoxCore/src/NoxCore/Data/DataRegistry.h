#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

#include "NoxCore/Data/GameplayTag.h"

namespace Nox
{
    enum class DataOverrideMode : uint8_t
    {
        Add = 0,     // New asset (or replace if ID already exists).
        Replace = 1, // Completely replaces any lower-priority asset with the same ID.
        Patch = 2    // Merges specified fields & tags onto the lower-priority asset with the same ID.
    };

    using DataFieldValue = std::variant<std::monostate, bool, int64_t, double, std::string>;

    // Generic data-driven asset record (.ndata) indexed by DataRegistry (GS2).
    struct DataAssetRecord
    {
        std::string Id;
        std::string TypeName;
        std::string SourceLayer;
        GameplayTagContainer Tags;
        std::unordered_map<std::string, DataFieldValue> Fields;

        bool HasField(std::string_view key) const { return Fields.find(std::string(key)) != Fields.end(); }
        std::string GetString(std::string_view key, std::string_view fallback = {}) const;
        int64_t GetInt(std::string_view key, int64_t fallback = 0) const;
        double GetDouble(std::string_view key, double fallback = 0.0) const;
        bool GetBool(std::string_view key, bool fallback = false) const;
    };

    // Priority-ordered mount layer for Layered VFS data loading (Base = 0, DLC = 100+, Mods = 200+).
    struct DataMountLayer
    {
        std::string Name;
        int32_t Priority = 0;
        std::filesystem::path RootDirectory;
    };

    // Genre-agnostic DataAsset registry with Base -> DLC -> Mods layered overlay resolution,
    // GameplayTag indexing, and compact binary serialization for .npak cooking (GS2).
    class DataRegistry
    {
    public:
        explicit DataRegistry(GameplayTagTable& tagTable = GameplayTagTable::Global())
            : m_TagTable(&tagTable) {}

        // Mounts a directory layer (scanned recursively for *.ndata YAML files on Rebuild).
        void MountLayer(std::string name, int32_t priority, std::filesystem::path rootDirectory);
        bool UnmountLayer(std::string_view name);
        void ClearLayers();
        const std::vector<DataMountLayer>& GetLayers() const { return m_Layers; }

        // Programmatically registers or patches a record (useful for tests or procedural content).
        void RegisterRecord(DataAssetRecord record, DataOverrideMode mode = DataOverrideMode::Replace,
                            const GameplayTagContainer* removeTags = nullptr);

        // Scans all mounted layers in ascending priority order and resolves final merged records.
        // Returns number of resolved records.
        size_t Rebuild();

        const DataAssetRecord* FindById(std::string_view id) const;
        std::vector<const DataAssetRecord*> FindByType(std::string_view typeName) const;
        std::vector<const DataAssetRecord*> FindByTag(GameplayTag tag, bool hierarchical = true) const;

        size_t GetRecordCount() const { return m_Records.size(); }
        void ClearRecords() { m_Records.clear(); }

        // Compact binary cooking format for packaged .npak builds.
        bool SaveBinary(const std::filesystem::path& filePath) const;
        bool LoadBinary(const std::filesystem::path& filePath);

        static DataRegistry& Global();

    private:
        void LoadFileFromLayer(const std::filesystem::path& filePath, const std::string& layerName);

        GameplayTagTable* m_TagTable = nullptr;
        std::vector<DataMountLayer> m_Layers;
        std::unordered_map<std::string, DataAssetRecord> m_Records;
    };
}

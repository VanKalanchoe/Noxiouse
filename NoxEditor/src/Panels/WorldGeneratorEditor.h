#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "NoxCore/Voxel/VoxelWorldGen.h"
#include "Panels/Asset2DEditor.h"

namespace NoxUI
{
    class UIPropertyRows;
}

namespace Nox
{
    // The window of a World Generator asset (.nvoxgen): a live map of the land it makes -- a border between two biomes can be dragged
    // on it, which gives one more of the world and the other less -- the world's settings with a slider for each biome's share, and
    // the picked biome's land, ground and plants. Worlds that use the asset follow a moment after a change.
    class WorldGeneratorEditor final : public Asset2DEditor
    {
    public:
        // The open scene's Voxel World made by this asset: its seed and voxel size; false: there is none.
        using SceneWorld = std::function<bool(int32_t& seed, float& voxelSize)>;
        WorldGeneratorEditor(AssetHandle handle, SceneWorld sceneWorld);
        ~WorldGeneratorEditor() override;

        const char* GetKind() const override { return "world generator"; }
        std::string GetWindowTitle() const override { return "World Generator: " + m_Name; }
        NoxUI::UIVec2 GetDefaultSize() const override { return { 1400.0f, 860.0f }; }
        void Save() override;
        bool RevertToDisk() override;

    protected:
        std::string Serialized() const override { return m_Data.Serialize(); }
        bool Deserialize(const std::string& text, std::string* error) override;
        void ApplyToAsset() override;
        bool WriteFile(const std::filesystem::path& path) const override;
        void BuildPanels(NoxUI::UIStackBox& toolbar) override;
        void RebuildDetails() override;
        void UpdateEditor() override;
        void DataReplaced() override;

    private:
        class MapMaker;
        class MapCanvas;
        class ColorChip;
        friend class MapCanvas;

        Voxel::VoxelBiome* Biome() { return m_Biome < m_Data.Biomes.size() ? &m_Data.Biomes[m_Biome] : nullptr; }
        Voxel::VoxelScatterLayer* Layer() { return Biome() && m_Layer < Biome()->Scatter.size() ? &Biome()->Scatter[m_Layer] : nullptr; }
        Voxel::VoxelGenMaterial* Material() { return m_Material < m_Data.Materials.size() ? &m_Data.Materials[m_Material] : nullptr; }
        Voxel::VoxelLandmark* Landmark() { return m_Landmark < m_Data.Landmarks.size() ? &m_Data.Landmarks[m_Landmark] : nullptr; }
        Voxel::VoxelGenOre* Ore() { return m_Ore < m_Data.Ores.size() ? &m_Data.Ores[m_Ore] : nullptr; }

        void PublishToWorlds();
        float Percent(size_t biome) const;
        void SetPercent(size_t biome, float percent); // the others keep their proportions
        void SelectBiome(size_t biome);
        void AddBiome();
        void RemoveBiome();
        std::vector<std::string> MaterialNames() const;

        Ref<NoxUI::UIElement> BuildMapPanel();
        void BuildBiomeList();
        void BuildWorld();
        void BuildBiome();
        // A drop-down of the list's names with Add and Delete beside it.
        void PickRow(NoxUI::UIPropertyRows& rows, const std::string& label, std::vector<std::string> names, size_t* picked, std::function<void()> add,
                     std::function<void()> remove, const std::string& tooltip);
        void NameRow(NoxUI::UIPropertyRows& rows, std::string value, std::function<void(const std::string&)> set, const std::string& tooltip);
        // One drop-down of the generator's colours for each entry.
        void ColorList(NoxUI::UIPropertyRows& rows, const std::string& label, std::function<std::vector<std::string>*()> list, const std::string& tooltip);
        void ModelList(NoxUI::UIPropertyRows& rows, std::function<std::vector<std::string>*()> list);

        Voxel::VoxelWorldGen m_Data;
        SceneWorld m_SceneWorld;
        size_t m_Biome = 0, m_Layer = 0, m_Material = 0, m_Landmark = 0, m_Ore = 0;
        int32_t m_Seed = 1337;
        float m_VoxelSize = 0.1f;
        bool m_HeightLook = false;
        bool m_PublishPending = false;
        std::chrono::steady_clock::time_point m_PublishAt{};

        std::unique_ptr<MapMaker> m_Maker;
        Ref<MapCanvas> m_Map;
        Ref<NoxUI::UIStackBox> m_World, m_Details, m_BiomeList;
        std::shared_ptr<int> m_Alive = std::make_shared<int>(0); // (a file dialog may answer after the window closed)
    };
}

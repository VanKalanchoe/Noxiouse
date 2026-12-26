#include "DataRegistry.h"

#include <algorithm>
#include <fstream>
#include <yaml-cpp/yaml.h>

#include "NoxCore/Core/Log.h"

namespace Nox
{
    namespace
    {
        constexpr uint32_t kBinaryMagic = 0x4E444154u; // "NDAT"
        constexpr uint32_t kBinaryVersion = 1u;

        void WriteU32(std::ofstream& out, uint32_t v) { out.write(reinterpret_cast<const char*>(&v), sizeof(v)); }
        void WriteU8(std::ofstream& out, uint8_t v) { out.write(reinterpret_cast<const char*>(&v), sizeof(v)); }
        void WriteI64(std::ofstream& out, int64_t v) { out.write(reinterpret_cast<const char*>(&v), sizeof(v)); }
        void WriteF64(std::ofstream& out, double v) { out.write(reinterpret_cast<const char*>(&v), sizeof(v)); }
        void WriteStr(std::ofstream& out, const std::string& s)
        {
            WriteU32(out, static_cast<uint32_t>(s.size()));
            if (!s.empty())
                out.write(s.data(), static_cast<std::streamsize>(s.size()));
        }

        bool ReadU32(std::ifstream& in, uint32_t& v) { return static_cast<bool>(in.read(reinterpret_cast<char*>(&v), sizeof(v))); }
        bool ReadU8(std::ifstream& in, uint8_t& v) { return static_cast<bool>(in.read(reinterpret_cast<char*>(&v), sizeof(v))); }
        bool ReadI64(std::ifstream& in, int64_t& v) { return static_cast<bool>(in.read(reinterpret_cast<char*>(&v), sizeof(v))); }
        bool ReadF64(std::ifstream& in, double& v) { return static_cast<bool>(in.read(reinterpret_cast<char*>(&v), sizeof(v))); }
        bool ReadStr(std::ifstream& in, std::string& s)
        {
            uint32_t len = 0;
            if (!ReadU32(in, len) || len > (64u * 1024u * 1024u))
                return false;
            s.resize(len);
            if (len > 0 && !in.read(s.data(), static_cast<std::streamsize>(len)))
                return false;
            return true;
        }

        DataFieldValue ParseScalar(const YAML::Node& node)
        {
            if (!node || node.IsNull() || !node.IsScalar())
                return std::monostate{};

            const std::string raw = node.Scalar();
            if (node.Tag() == "!") // explicitly quoted string
                return raw;

            if (raw == "true" || raw == "True" || raw == "TRUE")
                return true;
            if (raw == "false" || raw == "False" || raw == "FALSE")
                return false;

            try
            {
                size_t idx = 0;
                const int64_t iv = std::stoll(raw, &idx, 10);
                if (idx == raw.size())
                    return iv;
            }
            catch (...) {}

            try
            {
                size_t idx = 0;
                const double dv = std::stod(raw, &idx);
                if (idx == raw.size())
                    return dv;
            }
            catch (...) {}

            return raw;
        }
    }

    std::string DataAssetRecord::GetString(std::string_view key, std::string_view fallback) const
    {
        auto it = Fields.find(std::string(key));
        if (it == Fields.end())
            return std::string(fallback);
        if (const auto* s = std::get_if<std::string>(&it->second))
            return *s;
        if (const auto* i = std::get_if<int64_t>(&it->second))
            return std::to_string(*i);
        if (const auto* d = std::get_if<double>(&it->second))
            return std::to_string(*d);
        if (const auto* b = std::get_if<bool>(&it->second))
            return *b ? "true" : "false";
        return std::string(fallback);
    }

    int64_t DataAssetRecord::GetInt(std::string_view key, int64_t fallback) const
    {
        auto it = Fields.find(std::string(key));
        if (it == Fields.end())
            return fallback;
        if (const auto* i = std::get_if<int64_t>(&it->second))
            return *i;
        if (const auto* d = std::get_if<double>(&it->second))
            return static_cast<int64_t>(*d);
        if (const auto* b = std::get_if<bool>(&it->second))
            return *b ? 1 : 0;
        return fallback;
    }

    double DataAssetRecord::GetDouble(std::string_view key, double fallback) const
    {
        auto it = Fields.find(std::string(key));
        if (it == Fields.end())
            return fallback;
        if (const auto* d = std::get_if<double>(&it->second))
            return *d;
        if (const auto* i = std::get_if<int64_t>(&it->second))
            return static_cast<double>(*i);
        return fallback;
    }

    bool DataAssetRecord::GetBool(std::string_view key, bool fallback) const
    {
        auto it = Fields.find(std::string(key));
        if (it == Fields.end())
            return fallback;
        if (const auto* b = std::get_if<bool>(&it->second))
            return *b;
        if (const auto* i = std::get_if<int64_t>(&it->second))
            return *i != 0;
        return fallback;
    }

    DataRegistry& DataRegistry::Global()
    {
        static DataRegistry s_Global(GameplayTagTable::Global());
        return s_Global;
    }

    void DataRegistry::MountLayer(std::string name, int32_t priority, std::filesystem::path rootDirectory)
    {
        UnmountLayer(name);
        m_Layers.push_back(DataMountLayer{ std::move(name), priority, std::move(rootDirectory) });
        std::stable_sort(m_Layers.begin(), m_Layers.end(),
                         [](const DataMountLayer& a, const DataMountLayer& b) { return a.Priority < b.Priority; });
    }

    bool DataRegistry::UnmountLayer(std::string_view name)
    {
        const size_t before = m_Layers.size();
        std::erase_if(m_Layers, [name](const DataMountLayer& l) { return l.Name == name; });
        return m_Layers.size() != before;
    }

    void DataRegistry::ClearLayers()
    {
        m_Layers.clear();
    }

    void DataRegistry::RegisterRecord(DataAssetRecord record, DataOverrideMode mode, const GameplayTagContainer* removeTags)
    {
        if (record.Id.empty())
            return;

        if (mode == DataOverrideMode::Patch)
        {
            auto it = m_Records.find(record.Id);
            if (it != m_Records.end())
            {
                DataAssetRecord& base = it->second;
                if (!record.TypeName.empty())
                    base.TypeName = record.TypeName;
                if (!record.SourceLayer.empty())
                    base.SourceLayer = record.SourceLayer;
                base.Tags.Merge(record.Tags);
                if (removeTags)
                {
                    for (GameplayTag t : removeTags->GetTags())
                        base.Tags.Remove(t);
                }
                for (auto& [k, v] : record.Fields)
                    base.Fields[k] = std::move(v);
                return;
            }
        }

        m_Records[record.Id] = std::move(record);
    }

    void DataRegistry::LoadFileFromLayer(const std::filesystem::path& filePath, const std::string& layerName)
    {
        YAML::Node root;
        try
        {
            root = YAML::LoadFile(filePath.string());
        }
        catch (const YAML::Exception& e)
        {
            NOX_CORE_WARN("DataRegistry: failed to parse '{}': {}", filePath.generic_string(), e.what());
            return;
        }

        auto parseEntry = [&](const YAML::Node& node)
        {
            if (!node || !node.IsMap() || !node["Id"])
                return;

            DataAssetRecord rec;
            rec.Id = node["Id"].as<std::string>();
            if (node["Type"])
                rec.TypeName = node["Type"].as<std::string>();
            rec.SourceLayer = layerName;

            DataOverrideMode mode = DataOverrideMode::Add;
            if (node["OverrideMode"])
            {
                const std::string m = node["OverrideMode"].as<std::string>();
                if (m == "Patch" || m == "patch")
                    mode = DataOverrideMode::Patch;
                else if (m == "Replace" || m == "replace")
                    mode = DataOverrideMode::Replace;
            }

            if (const YAML::Node tags = node["Tags"]; tags && tags.IsSequence())
            {
                for (const YAML::Node& t : tags)
                    rec.Tags.Add(m_TagTable->RegisterTag(t.as<std::string>()));
            }

            GameplayTagContainer removeTags;
            if (const YAML::Node rtags = node["RemoveTags"]; rtags && rtags.IsSequence())
            {
                for (const YAML::Node& t : rtags)
                    removeTags.Add(m_TagTable->RegisterTag(t.as<std::string>()));
            }

            if (const YAML::Node fields = node["Fields"]; fields && fields.IsMap())
            {
                for (auto it = fields.begin(); it != fields.end(); ++it)
                    rec.Fields[it->first.as<std::string>()] = ParseScalar(it->second);
            }

            RegisterRecord(std::move(rec), mode, removeTags.IsEmpty() ? nullptr : &removeTags);
        };

        if (root.IsSequence())
        {
            for (const YAML::Node& entry : root)
                parseEntry(entry);
        }
        else if (root["Assets"] && root["Assets"].IsSequence())
        {
            for (const YAML::Node& entry : root["Assets"])
                parseEntry(entry);
        }
        else
        {
            parseEntry(root);
        }
    }

    size_t DataRegistry::Rebuild()
    {
        m_Records.clear();
        std::error_code ec;
        for (const DataMountLayer& layer : m_Layers)
        {
            if (layer.RootDirectory.empty() || !std::filesystem::is_directory(layer.RootDirectory, ec))
                continue;

            std::vector<std::filesystem::path> files;
            for (auto it = std::filesystem::recursive_directory_iterator(layer.RootDirectory, ec);
                 !ec && it != std::filesystem::recursive_directory_iterator();
                 it.increment(ec))
            {
                if (it->is_regular_file(ec) && it->path().extension() == ".ndata")
                    files.push_back(it->path());
            }
            std::sort(files.begin(), files.end());
            for (const auto& f : files)
                LoadFileFromLayer(f, layer.Name);
        }
        return m_Records.size();
    }

    const DataAssetRecord* DataRegistry::FindById(std::string_view id) const
    {
        auto it = m_Records.find(std::string(id));
        return it != m_Records.end() ? &it->second : nullptr;
    }

    std::vector<const DataAssetRecord*> DataRegistry::FindByType(std::string_view typeName) const
    {
        std::vector<const DataAssetRecord*> out;
        for (const auto& [_, rec] : m_Records)
        {
            if (rec.TypeName == typeName)
                out.push_back(&rec);
        }
        std::sort(out.begin(), out.end(), [](const DataAssetRecord* a, const DataAssetRecord* b) { return a->Id < b->Id; });
        return out;
    }

    std::vector<const DataAssetRecord*> DataRegistry::FindByTag(GameplayTag tag, bool hierarchical) const
    {
        std::vector<const DataAssetRecord*> out;
        if (!tag.IsValid())
            return out;
        for (const auto& [_, rec] : m_Records)
        {
            const bool match = hierarchical ? rec.Tags.HasTag(tag, *m_TagTable) : rec.Tags.HasTagExact(tag);
            if (match)
                out.push_back(&rec);
        }
        std::sort(out.begin(), out.end(), [](const DataAssetRecord* a, const DataAssetRecord* b) { return a->Id < b->Id; });
        return out;
    }

    bool DataRegistry::SaveBinary(const std::filesystem::path& filePath) const
    {
        std::error_code ec;
        std::filesystem::create_directories(filePath.parent_path(), ec);
        std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;

        WriteU32(out, kBinaryMagic);
        WriteU32(out, kBinaryVersion);
        WriteU32(out, static_cast<uint32_t>(m_Records.size()));
        for (const auto& [_, rec] : m_Records)
        {
            WriteStr(out, rec.Id);
            WriteStr(out, rec.TypeName);
            WriteStr(out, rec.SourceLayer);
            const auto& tags = rec.Tags.GetTags();
            WriteU32(out, static_cast<uint32_t>(tags.size()));
            for (GameplayTag t : tags)
                WriteStr(out, std::string(m_TagTable->GetTagName(t)));

            WriteU32(out, static_cast<uint32_t>(rec.Fields.size()));
            for (const auto& [k, v] : rec.Fields)
            {
                WriteStr(out, k);
                if (const auto* b = std::get_if<bool>(&v))
                {
                    WriteU8(out, 1);
                    WriteU8(out, *b ? 1 : 0);
                }
                else if (const auto* i = std::get_if<int64_t>(&v))
                {
                    WriteU8(out, 2);
                    WriteI64(out, *i);
                }
                else if (const auto* d = std::get_if<double>(&v))
                {
                    WriteU8(out, 3);
                    WriteF64(out, *d);
                }
                else if (const auto* s = std::get_if<std::string>(&v))
                {
                    WriteU8(out, 4);
                    WriteStr(out, *s);
                }
                else
                {
                    WriteU8(out, 0);
                }
            }
        }
        return static_cast<bool>(out);
    }

    bool DataRegistry::LoadBinary(const std::filesystem::path& filePath)
    {
        std::ifstream in(filePath, std::ios::binary);
        if (!in)
            return false;

        uint32_t magic = 0, version = 0, count = 0;
        if (!ReadU32(in, magic) || magic != kBinaryMagic || !ReadU32(in, version) || version != kBinaryVersion || !ReadU32(in, count))
            return false;

        m_Records.clear();
        for (uint32_t i = 0; i < count; ++i)
        {
            DataAssetRecord rec;
            if (!ReadStr(in, rec.Id) || !ReadStr(in, rec.TypeName) || !ReadStr(in, rec.SourceLayer))
                return false;

            uint32_t tagCount = 0;
            if (!ReadU32(in, tagCount))
                return false;
            for (uint32_t t = 0; t < tagCount; ++t)
            {
                std::string tname;
                if (!ReadStr(in, tname))
                    return false;
                rec.Tags.Add(m_TagTable->RegisterTag(tname));
            }

            uint32_t fieldCount = 0;
            if (!ReadU32(in, fieldCount))
                return false;
            for (uint32_t f = 0; f < fieldCount; ++f)
            {
                std::string key;
                uint8_t kind = 0;
                if (!ReadStr(in, key) || !ReadU8(in, kind))
                    return false;
                if (kind == 1)
                {
                    uint8_t b = 0;
                    if (!ReadU8(in, b)) return false;
                    rec.Fields[key] = (b != 0);
                }
                else if (kind == 2)
                {
                    int64_t iv = 0;
                    if (!ReadI64(in, iv)) return false;
                    rec.Fields[key] = iv;
                }
                else if (kind == 3)
                {
                    double dv = 0.0;
                    if (!ReadF64(in, dv)) return false;
                    rec.Fields[key] = dv;
                }
                else if (kind == 4)
                {
                    std::string sv;
                    if (!ReadStr(in, sv)) return false;
                    rec.Fields[key] = std::move(sv);
                }
                else
                {
                    rec.Fields[key] = std::monostate{};
                }
            }

            m_Records[rec.Id] = std::move(rec);
        }
        return true;
    }
}

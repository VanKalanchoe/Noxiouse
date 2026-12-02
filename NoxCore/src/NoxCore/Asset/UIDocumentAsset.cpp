#include "UIDocumentAsset.h"

#include <atomic>
#include <regex>
#include <unordered_set>

#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/VirtualFileSystem.h"

namespace Nox
{
    namespace
    {
        std::atomic<uint64_t> s_NextUIDocumentVersion{ 1 };

        bool ReadVfsBinary(const std::filesystem::path& path, std::vector<uint8_t>& out)
        {
            std::vector<char> raw;
            if (!VFS::ReadBytes(path, raw) || raw.empty())
                return false;
            out.resize(raw.size());
            std::memcpy(out.data(), raw.data(), raw.size());
            return true;
        }
    }

    bool UIDocumentAsset::Load(const std::filesystem::path& path)
    {
        m_SourcePath = path;
        m_IsBinary = false;
        m_BinaryBytes.clear();
        m_Xml.clear();
        m_AnimJson.clear();
        m_Css.clear();
        m_DataJson.clear();

        const bool explicitNuib = (path.extension() == ".nuib");
        std::filesystem::path nuibPath = path;
        nuibPath.replace_extension(".nuib");

        // In packaged/runtime builds (or when only .nuib exists, or .nuib was explicitly referenced),
        // load the single self-contained cooked binary bundle directly from VFS (zero XML/JSON parsing).
        const bool preferCooked = explicitNuib || VFS::HasMounts() || !VFS::Exists(path);
        if (preferCooked && VFS::Exists(explicitNuib ? path : nuibPath))
        {
            if (ReadVfsBinary(explicitNuib ? path : nuibPath, m_BinaryBytes))
            {
                // Validate by instantiating once so broken files fail fast on import.
                NoxUI::UIDocument probe;
                std::string err;
                if (!probe.LoadFromBytes(m_BinaryBytes.data(), m_BinaryBytes.size(), &err))
                {
                    NOX_CORE_ERROR("UIDocumentAsset: failed to load cooked '{}': {}", (explicitNuib ? path : nuibPath).generic_string(), err);
                    m_BinaryBytes.clear();
                    return false;
                }
                m_IsBinary = true;
                m_Version = s_NextUIDocumentVersion.fetch_add(1, std::memory_order_relaxed);
                return true;
            }
        }

        // Dev / Editor authoring path: read .nui XML + optional sidecars via VFS.
        std::filesystem::path xmlPath = path;
        if (xmlPath.extension() != ".nui" && !VFS::Exists(xmlPath))
            xmlPath.replace_extension(".nui");

        if (!VFS::ReadText(xmlPath, m_Xml) || m_Xml.empty())
        {
            NOX_CORE_ERROR("UIDocumentAsset: could not read '{}'", xmlPath.generic_string());
            return false;
        }

        VFS::ReadText(NoxUI::UIDocument::AnimPath(xmlPath), m_AnimJson);
        VFS::ReadText(NoxUI::UIDocument::CssPath(xmlPath), m_Css);
        VFS::ReadText(NoxUI::UIDocument::DataPath(xmlPath), m_DataJson);

        NoxUI::UIDocument probe;
        std::string err;
        if (!probe.LoadFromXmlAndSidecars(m_Xml, m_AnimJson, m_Css, m_DataJson, &err))
        {
            NOX_CORE_ERROR("UIDocumentAsset: parse error in '{}': {}", xmlPath.generic_string(), err);
            return false;
        }

        m_Version = s_NextUIDocumentVersion.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    bool UIDocumentAsset::Instantiate(NoxUI::UIDocument& outDocument, std::string* outError) const
    {
        if (m_IsBinary)
            return outDocument.LoadFromBytes(m_BinaryBytes.data(), m_BinaryBytes.size(), outError);
        if (m_Xml.empty())
        {
            if (outError) *outError = "UIDocumentAsset is empty";
            return false;
        }
        return outDocument.LoadFromXmlAndSidecars(m_Xml, m_AnimJson, m_Css, m_DataJson, outError);
    }

    std::vector<std::string> UIDocumentAsset::CollectReferencedMediaPaths() const
    {
        std::vector<std::string> result;
        if (m_Xml.empty())
            return result;

        std::unordered_set<std::string> seen;
        static const std::regex attrPattern(R"NOX((?:Src|Poster|Icon|Font)\s*=\s*"([^"]+)")NOX");
        for (auto it = std::sregex_iterator(m_Xml.begin(), m_Xml.end(), attrPattern); it != std::sregex_iterator(); ++it)
        {
            const std::string val = (*it)[1].str();
            if (val.empty() || val.find("{Binding") != std::string::npos || val.rfind("http", 0) == 0)
                continue;
            if (seen.insert(val).second)
                result.push_back(val);
        }
        return result;
    }
}

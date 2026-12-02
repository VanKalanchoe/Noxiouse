#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <NoxUI/Core/UIDocument.h>

#include "NoxCore/Asset/Asset.h"

namespace Nox
{
    // First-class Noxiouse UI Document asset (.nui authoring XML + sidecars, or .nuib v2 cooked binary bundle).
    // Holds immutable source/cooked bytes in memory so multiple entities or Play runs can instantiate
    // independent live NoxUI::UIDocument instances cleanly and support live hot-reload.
    class UIDocumentAsset : public Asset
    {
    public:
        static AssetType GetStaticType() { return AssetType::UIDocument; }
        AssetType GetType() const override { return AssetType::UIDocument; }

        // Loads from VFS (Content.npak or loose disk file): prefers cooked .nuib v2 bundle in packaged builds
        // or when .nui is absent; reads .nui + optional .anim.json / .nstyle / .data.json sidecars in editor mode.
        bool Load(const std::filesystem::path& path);

        // Instantiates an independent live NoxUI::UIDocument from this asset's payload.
        bool Instantiate(NoxUI::UIDocument& outDocument, std::string* outError = nullptr) const;

        // Returns relative media paths referenced by Src="..." / Poster="..." attributes inside the document
        // (images, SVGs, Lottie JSONs, videos) so GamePackager automatically packs UI media dependencies.
        std::vector<std::string> CollectReferencedMediaPaths() const;

        bool IsCookedBinary() const { return m_IsBinary; }
        const std::filesystem::path& GetSourcePath() const { return m_SourcePath; }
        uint64_t GetVersion() const { return m_Version; }

    private:
        std::filesystem::path m_SourcePath;
        bool m_IsBinary = false;
        std::vector<uint8_t> m_BinaryBytes;
        std::string m_Xml;
        std::string m_AnimJson;
        std::string m_Css;
        std::string m_DataJson;
        uint64_t m_Version = 0;
    };
}

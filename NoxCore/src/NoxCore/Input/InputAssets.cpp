#include "InputAssets.h"

#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/VirtualFileSystem.h"
#include "NoxCore/Input/InputActionSerializer.h"
#include "NoxCore/Project/Project.h"

#include <fstream>

namespace Nox
{
    namespace
    {
        bool WriteText(const std::filesystem::path& path, const std::string& text)
        {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            if (!out)
                return false;
            out << text;
            return static_cast<bool>(out);
        }

        void LogWarnings(const std::filesystem::path& path, const std::vector<std::string>& warnings)
        {
            for (const std::string& warning : warnings)
                NOX_CORE_WARN("{}: {}", path.generic_string(), warning);
        }
    }

    namespace InputAssetIO
    {
        Ref<InputActionAsset> ImportAction(AssetHandle handle, const AssetMetadata& metadata)
        {
            const std::filesystem::path path = Project::GetActiveAssetDirectory() / metadata.FilePath;
            std::string text;
            if (!VFS::ReadText(path, text))
            {
                NOX_CORE_ERROR("Input action {} could not be read", metadata.FilePath.generic_string());
                return {};
            }
            Ref<InputActionAsset> action = CreateRef<InputActionAsset>();
            std::string error;
            std::vector<std::string> warnings;
            if (!DeserializeInputAction(text, action->Data, &error, &warnings))
            {
                NOX_CORE_ERROR("Input action {}: {}", metadata.FilePath.generic_string(), error);
                return {};
            }
            LogWarnings(metadata.FilePath, warnings);
            action->Handle = handle;
            return action;
        }

        Ref<InputMappingContextAsset> ImportContext(AssetHandle handle, const AssetMetadata& metadata)
        {
            const std::filesystem::path path = Project::GetActiveAssetDirectory() / metadata.FilePath;
            std::string text;
            if (!VFS::ReadText(path, text))
            {
                NOX_CORE_ERROR("Input mapping context {} could not be read", metadata.FilePath.generic_string());
                return {};
            }
            Ref<InputMappingContextAsset> context = CreateRef<InputMappingContextAsset>();
            std::string error;
            std::vector<std::string> warnings;
            if (!DeserializeInputMappingContext(text, context->Data, &error, &warnings))
            {
                NOX_CORE_ERROR("Input mapping context {}: {}", metadata.FilePath.generic_string(), error);
                return {};
            }
            LogWarnings(metadata.FilePath, warnings);
            context->Handle = handle;
            return context;
        }

        bool SaveAction(const std::filesystem::path& path, const InputActionData& data)
        {
            return WriteText(path, SerializeInputAction(data));
        }

        bool SaveContext(const std::filesystem::path& path, const InputMappingContextData& data)
        {
            return WriteText(path, SerializeInputMappingContext(data));
        }
    }
}

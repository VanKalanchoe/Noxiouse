#pragma once
#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Asset/AssetMetadata.h"
#include "NoxCore/Core/Ref.h"
#include "NoxCore/Input/InputAction.h"

#include <filesystem>

namespace Nox
{
    // An input action (.ninputaction): Jump, Move, Look. Its name is the file's name (InputSystem finds "Jump" by it).
    class InputActionAsset : public Asset
    {
    public:
        InputActionData Data;

        static AssetType GetStaticType() { return AssetType::InputAction; }
        AssetType GetType() const override { return GetStaticType(); }
    };

    // An input mapping context (.ninputcontext): keys bound to actions, activated with a priority.
    class InputMappingContextAsset : public Asset
    {
    public:
        InputMappingContextData Data;

        static AssetType GetStaticType() { return AssetType::InputMappingContext; }
        AssetType GetType() const override { return GetStaticType(); }
    };

    // Reading (through the virtual file system: a packaged game's pack files too) and writing the two (InputActionSerializer.h).
    namespace InputAssetIO
    {
        Ref<InputActionAsset> ImportAction(AssetHandle handle, const AssetMetadata& metadata);
        Ref<InputMappingContextAsset> ImportContext(AssetHandle handle, const AssetMetadata& metadata);
        bool SaveAction(const std::filesystem::path& path, const InputActionData& data);
        bool SaveContext(const std::filesystem::path& path, const InputMappingContextData& data);
    }
}

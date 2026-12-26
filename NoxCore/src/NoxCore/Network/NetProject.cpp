#include "NetProject.h"

#include <filesystem>

#include "NoxCore/Core/Hash.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Scripting/ScriptEngine.h"

namespace Nox::Net
{
    NetCompatibility MakeProjectCompatibility()
    {
        NetCompatibility compatibility;
        compatibility.Protocol = ProtocolVersion;
        if (!Project::GetActive())
            return compatibility;
        compatibility.ProjectName = Project::GetActive()->GetConfig().Name;

        uint64_t checksum = Hash::compute(compatibility.ProjectName);
        // The engine's own message layers on top of NoxNet's (the voxel edits, Voxel/VoxelNetSync): raised when one of their layouts
        // changes, so two builds that would misread each other are refused at the handshake (ContentMismatch).
        constexpr uint32_t EngineMessageLayers = 1; // 1: voxel edits (VX5 part 3)
        checksum = Hash::compute(&EngineMessageLayers, sizeof(EngineMessageLayers), checksum);
        std::filesystem::path coreAssembly, gameAssembly;
        if (ScriptEngine::FindAssemblies(coreAssembly, gameAssembly))
        {
            checksum = Hash::computeFile(coreAssembly.string(), checksum);
            checksum = Hash::computeFile(gameAssembly.string(), checksum);
        }
        else
            NOX_CORE_WARN("Net: the project's script assemblies were not found: the content checksum covers the project name only");
        compatibility.ContentChecksum = checksum;
        return compatibility;
    }
}

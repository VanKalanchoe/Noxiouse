#pragma once

#include "Project.h"

namespace Nox
{
    class ProjectSerializer
    {
    public:
        ProjectSerializer(Ref<Project> project);

        bool Serialize(const std::filesystem::path& filePath);
        // The .nproj's text (Package Game reads it on the main thread and writes it from its worker).
        std::string SerializeToString() const;
        bool Deserialize(const std::filesystem::path& filePath);
    private:
        Ref<Project> m_Project;
    };
}

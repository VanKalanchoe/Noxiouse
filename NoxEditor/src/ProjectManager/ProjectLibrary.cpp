#include "ProjectLibrary.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <optional>
#include <regex>
#include <sstream>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>
#include <yaml-cpp/yaml.h>

#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/Version.h"

namespace Nox::ProjectLibrary
{
    namespace
    {
        std::filesystem::path s_SettingsFolderOverride;

        std::filesystem::path SettingsFolder()
        {
            if (!s_SettingsFolderOverride.empty())
                return s_SettingsFolderOverride;
            char* prefPath = SDL_GetPrefPath("Nox", "NoxEditor");
            if (!prefPath)
                return {};
            std::filesystem::path folder(prefPath);
            SDL_free(prefPath);
            return folder;
        }

        std::filesystem::path SettingsFile(const char* name)
        {
            const std::filesystem::path folder = SettingsFolder();
            return folder.empty() ? std::filesystem::path() : folder / name;
        }

        void SaveRecent(const std::vector<std::filesystem::path>& projects)
        {
            const std::filesystem::path file = SettingsFile("RecentProjects.txt");
            if (file.empty())
                return;
            std::ofstream out(file, std::ios::trunc);
            for (const std::filesystem::path& recent : projects)
                out << recent.generic_string() << "\n";
        }

        std::filesystem::path Normalized(const std::filesystem::path& path)
        {
            std::error_code error;
            return std::filesystem::absolute(path, error).lexically_normal();
        }

        // Project Manager settings: "key=value" lines.
        std::string ReadSetting(const std::string& key, const std::string& fallback)
        {
            std::ifstream file(SettingsFile("ProjectManager.txt"));
            std::string line;
            while (std::getline(file, line))
                if (line.size() > key.size() && line.compare(0, key.size(), key) == 0 && line[key.size()] == '=')
                    return line.substr(key.size() + 1);
            return fallback;
        }

        void WriteSetting(const std::string& key, const std::string& value)
        {
            const std::filesystem::path path = SettingsFile("ProjectManager.txt");
            if (path.empty())
                return;
            std::vector<std::string> lines;
            {
                std::ifstream file(path);
                std::string line;
                while (std::getline(file, line))
                    if (!(line.size() > key.size() && line.compare(0, key.size(), key) == 0 && line[key.size()] == '='))
                        lines.push_back(line);
            }
            lines.push_back(key + "=" + value);
            std::ofstream out(path, std::ios::trunc);
            for (const std::string& line : lines)
                out << line << "\n";
        }

        bool WriteText(const std::filesystem::path& path, const std::string& text, std::string& error)
        {
            std::ofstream out(path, std::ios::trunc | std::ios::binary);
            out << text;
            if (!out)
            {
                error = "cannot write " + path.generic_string();
                return false;
            }
            return true;
        }

        bool ReadText(const std::filesystem::path& path, std::string& text)
        {
            std::ifstream in(path, std::ios::binary);
            if (!in)
                return false;
            std::ostringstream buffer;
            buffer << in.rdbuf();
            text = buffer.str();
            return true;
        }

        std::filesystem::path TemplateThumbnailPath(const std::filesystem::path& projectDirectory)
        {
            return projectDirectory / "Saved" / "TemplateThumbnail.png";
        }

        std::filesystem::path PendingTemplatePath(const std::filesystem::path& projectDirectory)
        {
            return projectDirectory / "Saved" / "NewProject.txt";
        }

        // The Nox.ScriptCore the scripts project builds against: the dll the editor's build copies next to it (as Unity's generated
        // projects reference its UnityEngine.dll), else the repository's Nox.ScriptCore.csproj (a repository build without that copy).
        // Exactly one of the two is set; both empty: not found.
        void FindScriptCore(std::filesystem::path& dll, std::filesystem::path& csproj)
        {
            dll.clear();
            csproj.clear();
            const char* base = SDL_GetBasePath();
            const std::filesystem::path executable = base ? std::filesystem::path(base) : std::filesystem::path();
            std::error_code error;
            if (!executable.empty() && std::filesystem::exists(executable / "Scripts/Core/Nox.ScriptCore.dll", error))
            {
                dll = Normalized(executable / "Scripts/Core/Nox.ScriptCore.dll");
                return;
            }
            for (std::filesystem::path folder = executable; !folder.empty(); folder = folder.parent_path())
            {
                if (std::filesystem::exists(folder / "NoxScriptCore/Nox.ScriptCore.csproj", error))
                {
                    csproj = Normalized(folder / "NoxScriptCore/Nox.ScriptCore.csproj");
                    return;
                }
                if (folder == folder.parent_path())
                    break;
            }
        }

        std::string XmlEscaped(const std::string& text)
        {
            std::string out;
            for (char c : text)
            {
                switch (c)
                {
                case '&': out += "&amp;"; break;
                case '<': out += "&lt;"; break;
                case '>': out += "&gt;"; break;
                case '"': out += "&quot;"; break;
                default: out += c; break;
                }
            }
            return out;
        }

        // A folder's files for a template copy: what the editor makes again on any computer (and what belongs to this computer) is left
        // out -- Unreal's template copy skips Binaries/ Intermediate/ Saved/ DerivedDataCache/ the same way.
        bool SkippedInTemplate(const std::filesystem::path& relative)
        {
            static const std::array<const char*, 7> kTopLevel = { "Intermediate", "Saved", "Build", ".nox", ".git", ".vs", ".idea" };
            auto it = relative.begin();
            if (it == relative.end())
                return false;
            const std::string first = it->string();
            if (std::find(kTopLevel.begin(), kTopLevel.end(), first) != kTopLevel.end())
                return true;
            for (const std::filesystem::path& part : relative)
            {
                const std::string name = part.string();
                if (name == "bin" || name == "obj" || name == "Binaries")
                    return true;
            }
            const std::string extension = relative.extension().string();
            return extension == ".user";
        }

        // Copies `from` into `to` (made), leaving out what SkippedInTemplate leaves out.
        bool CopyProjectFiles(const std::filesystem::path& from, const std::filesystem::path& to, std::string& error)
        {
            std::error_code fileError;
            std::filesystem::create_directories(to, fileError);
            if (fileError)
            {
                error = "cannot create " + to.generic_string() + ": " + fileError.message();
                return false;
            }
            for (auto it = std::filesystem::recursive_directory_iterator(from, fileError); !fileError && it != std::filesystem::recursive_directory_iterator();
                 it.increment(fileError))
            {
                const std::filesystem::path relative = std::filesystem::relative(it->path(), from, fileError);
                if (fileError)
                    break;
                if (SkippedInTemplate(relative))
                {
                    if (it->is_directory())
                        it.disable_recursion_pending();
                    continue;
                }
                const std::filesystem::path target = to / relative;
                if (it->is_directory())
                    std::filesystem::create_directories(target, fileError);
                else if (it->is_regular_file())
                    std::filesystem::copy_file(it->path(), target, std::filesystem::copy_options::overwrite_existing, fileError);
                if (fileError)
                {
                    error = "cannot copy " + relative.generic_string() + ": " + fileError.message();
                    return false;
                }
            }
            if (fileError)
            {
                error = "cannot read " + from.generic_string() + ": " + fileError.message();
                return false;
            }
            return true;
        }

        // The example behaviours every scripts project starts with.
        std::string RotatorSource(const std::string& name)
        {
            return "using Nox;\n"
                   "\n"
                   "namespace " + name + ";\n"
                   "\n"
                   "// An example behaviour: put it on an entity (Inspector > Add Component > Script, Class \"" + name + ".Rotator\")\n"
                   "// and press Play -- the entity turns around its up axis.\n"
                   "public sealed class Rotator : EntityBehaviour\n"
                   "{\n"
                   "    [Expose] public float DegreesPerSecond = 90.0f;\n"
                   "\n"
                   "    protected override void OnUpdate(float deltaTime)\n"
                   "    {\n"
                   "        TransformComponent transform = GetComponent<TransformComponent>();\n"
                   "        Vector3 rotation = transform.LocalRotation; // radians\n"
                   "        rotation.Y += DegreesPerSecond * (System.MathF.PI / 180.0f) * deltaTime;\n"
                   "        transform.LocalRotation = rotation;\n"
                   "    }\n"
                   "}\n";
        }

        // The sample project's FlyCamera (Facerun/Scripts/Source/FlyCamera.cs), word for word but the namespace: the editor
        // camera's fly mode in Play (right mouse button looks, WASD / E / Q, Shift, the wheel changes the speed), the same feel as the
        // viewport. Keep the two the same.
        std::string FlyCameraSource(const std::string& name)
        {
            return std::string(R"CS(using System;
using Nox;

)CS") + "namespace " + name + ";\n" + R"CS(
/// <summary>
/// The editor camera's fly mode, in Play: put it on the camera entity. Hold the right mouse button to look around (the cursor is
/// locked meanwhile, as in the editor), WASD to move, E / Q up and down, Shift for 3x; the wheel, while looking, changes the speed.
/// The same feel as the viewport: 5 m/s, the editor's look sensitivity, no roll.
/// </summary>
public sealed class FlyCamera : EntityBehaviour
{
    [Expose] public float SpeedMetersPerSecond = 5.0f;
    [Expose] public float FastMultiplier = 3.0f;
    // Radians per pixel of mouse motion: the editor camera's 0.003 x 0.8.
    [Expose] public float LookSensitivity = 0.0024f;
    // Off: the mouse always looks (locked for the whole of Play, like a first person game).
    [Expose] public bool LookWithRightMouseButton = true;

    const float MaxPitch = 1.553f; // 89 degrees: straight up or down has no yaw left
    const float MinSpeed = 0.1f, MaxSpeed = 1000.0f; // m/s, the editor's range

    float m_Pitch;
    float m_Yaw;

    protected override void OnCreate()
    {
        // Where the camera looks now, as pitch and yaw: from its forward direction, whatever Euler angles it was given (the gizmo
        // can store the same rotation as X 180 / Z 180).
        Vector3 forward = Rotate(GetComponent<TransformComponent>().WorldRotation, new Vector3(0.0f, 0.0f, -1.0f));
        m_Pitch = MathF.Asin(Math.Clamp(forward.Y, -1.0f, 1.0f));
        m_Yaw = MathF.Atan2(-forward.X, -forward.Z);
    }

    protected override void OnDestroy()
    {
        if (Input.CursorLocked)
            Input.CursorLocked = false;
    }

    protected override void OnUpdate(float deltaTime)
    {
        bool looking = !LookWithRightMouseButton || Input.IsMouseButtonDown(MouseButton.Right);
        if (looking != Input.CursorLocked)
            Input.CursorLocked = looking;

        TransformComponent transform = GetComponent<TransformComponent>();
        Transform world = transform.World;
        bool changed = false;

        if (looking)
        {
            // Mouse right turns right, mouse down looks down (the editor's signs).
            Vector2 delta = Input.MouseDelta;
            if (delta.X != 0.0f || delta.Y != 0.0f)
            {
                m_Yaw -= delta.X * LookSensitivity;
                m_Pitch = Math.Clamp(m_Pitch - delta.Y * LookSensitivity, -MaxPitch, MaxPitch);
                world.Rotation = new Vector3(m_Pitch, m_Yaw, 0.0f);
                changed = true;
            }
            float scroll = Input.ScrollDelta;
            if (scroll != 0.0f)
                SpeedMetersPerSecond = Math.Clamp(SpeedMetersPerSecond * MathF.Exp(scroll * 0.2f), MinSpeed, MaxSpeed);
        }

        // Forward, right and up of the view (yaw about world up, then pitch about the camera's right).
        float cosPitch = MathF.Cos(m_Pitch), sinPitch = MathF.Sin(m_Pitch);
        float cosYaw = MathF.Cos(m_Yaw), sinYaw = MathF.Sin(m_Yaw);
        Vector3 forwardDirection = new(-cosPitch * sinYaw, sinPitch, -cosPitch * cosYaw);
        Vector3 rightDirection = new(cosYaw, 0.0f, -sinYaw);
        Vector3 upDirection = new(sinPitch * sinYaw, cosPitch, sinPitch * cosYaw);

        Vector3 move = new();
        if (Input.IsKeyDown(KeyCode.W)) move += forwardDirection;
        if (Input.IsKeyDown(KeyCode.S)) move -= forwardDirection;
        if (Input.IsKeyDown(KeyCode.D)) move += rightDirection;
        if (Input.IsKeyDown(KeyCode.A)) move -= rightDirection;
        if (Input.IsKeyDown(KeyCode.E)) move += upDirection;
        if (Input.IsKeyDown(KeyCode.Q)) move -= upDirection;

        float length = MathF.Sqrt(move.X * move.X + move.Y * move.Y + move.Z * move.Z);
        if (length > 1e-3f)
        {
            float speed = WorldUnits.FromMeters(SpeedMetersPerSecond) * (Input.IsKeyDown(KeyCode.LeftShift) ? FastMultiplier : 1.0f);
            world.Position += move * (speed * deltaTime / length);
            changed = true;
        }

        if (changed)
            transform.World = world;
    }

    // A direction turned by Euler angles in radians, the engine's order (glm::quat(euler): X, then Y, then Z).
    static Vector3 Rotate(Vector3 euler, Vector3 v)
    {
        float cx = MathF.Cos(euler.X * 0.5f), sx = MathF.Sin(euler.X * 0.5f);
        float cy = MathF.Cos(euler.Y * 0.5f), sy = MathF.Sin(euler.Y * 0.5f);
        float cz = MathF.Cos(euler.Z * 0.5f), sz = MathF.Sin(euler.Z * 0.5f);
        float w = cx * cy * cz + sx * sy * sz;
        float x = sx * cy * cz - cx * sy * sz;
        float y = cx * sy * cz + sx * cy * sz;
        float z = cx * cy * sz - sx * sy * cz;

        // v + 2w (q x v) + 2 q x (q x v)
        Vector3 q = new(x, y, z);
        Vector3 t = Cross(q, v) * 2.0f;
        return v + t * w + Cross(q, t);
    }

    static Vector3 Cross(Vector3 a, Vector3 b) => new(a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X);
}
)CS";
        }

        // Line-based: a .nproj's Name and ScriptModulePath for a copy of a project under another name.
        std::string RenamedProjectFile(const std::string& text, const std::string& from, const std::string& to)
        {
            std::istringstream in(text);
            std::string line, out;
            while (std::getline(in, line))
            {
                std::string body = line;
                if (!body.empty() && body.back() == '\r')
                    body.pop_back();
                const size_t indent = body.find_first_not_of(' ');
                if (indent != std::string::npos && body.compare(indent, 6, "Name: ") == 0)
                    body = body.substr(0, indent) + "Name: " + to;
                else if (indent != std::string::npos && body.compare(indent, 18, "ScriptModulePath: ") == 0)
                {
                    const std::string oldDll = from + ".dll";
                    if (const size_t at = body.rfind(oldDll); at != std::string::npos)
                        body.replace(at, oldDll.size(), to + ".dll");
                }
                out += body + "\n";
            }
            return out;
        }

        // C# sources: the namespace and qualified uses of the old project name (whole words: "MyGame.Rotator", "namespace MyGame",
        // "using MyGame;"), as Unreal's template copy replaces its module name in the sources.
        std::string RenamedCSharp(const std::string& text, const std::string& from, const std::string& to)
        {
            const std::regex word("(^|[^A-Za-z0-9_.])" + from + "(?=[.;\\s{]|$)");
            return std::regex_replace(text, word, "$1" + to);
        }

        // Scenes and prefabs name script classes by their full name in their Classes lists ("- MyGame.Rotator").
        std::string RenamedScriptClasses(const std::string& text, const std::string& from, const std::string& to)
        {
            const std::regex entry("^([ \\t]*-[ \\t]+)" + from + "\\.");
            std::string out;
            size_t start = 0;
            while (start < text.size())
            {
                size_t end = text.find('\n', start);
                end = end == std::string::npos ? text.size() : end + 1;
                out += std::regex_replace(text.substr(start, end - start), entry, "$1" + to + ".", std::regex_constants::format_first_only);
                start = end;
            }
            return out;
        }

        std::string ScriptsProjectText(const std::string& name, const std::string& engineReference)
        {
            return "<Project Sdk=\"Microsoft.NET.Sdk\">\n"
                   "  <PropertyGroup>\n"
                   "    <OutputType>Library</OutputType>\n"
                   "    <AssemblyName>" + name + "</AssemblyName>\n"
                   "    <RootNamespace>" + name + "</RootNamespace>\n"
                   "    <TargetFramework>net10.0</TargetFramework>\n"
                   "    <ImplicitUsings>enable</ImplicitUsings>\n"
                   "    <Nullable>enable</Nullable>\n"
                   "    <AllowUnsafeBlocks>true</AllowUnsafeBlocks>\n"
                   "    <AppendTargetFrameworkToOutputPath>false</AppendTargetFrameworkToOutputPath>\n"
                   "    <CopyLocalLockFileAssemblies>true</CopyLocalLockFileAssemblies>\n"
                   "    <EnableDynamicLoading>true</EnableDynamicLoading>\n"
                   "  </PropertyGroup>\n"
                   "  <ItemGroup>\n"
                   "    <Compile Remove=\"Editor/**\" />\n"
                   "  </ItemGroup>\n"
                   "\n" + engineReference +
                   "</Project>\n";
        }

        // The csproj's own folder to the project folder, as MSBuild reads it ($(NoxProjectDir), ending in a slash).
        std::string NoxProjectDirValue(const std::filesystem::path& projectDirectory, const std::filesystem::path& scriptsDirectory)
        {
            std::error_code error;
            std::string relative = std::filesystem::relative(projectDirectory, scriptsDirectory, error).generic_string();
            if (error || relative.empty())
                relative = ".";
            return "$([MSBuild]::NormalizeDirectory('$(MSBuildThisFileDirectory)', '" + relative + "'))";
        }

        // Paths written relative to a .csproj ("../../Intermediate/Nox.Engine.props", "../../../NoxScriptCore/Nox.ScriptCore.csproj")
        // made right again after the .csproj moved from `from` to `to`.
        std::string RelocatedRelativePaths(const std::string& text, const std::filesystem::path& from, const std::filesystem::path& to)
        {
            static const std::regex kRelative(R"(((?:\.\.[/\\])+)([^"'<>;\s)]*))");
            std::string out;
            auto last = text.cbegin();
            for (auto it = std::sregex_iterator(text.begin(), text.end(), kRelative); it != std::sregex_iterator(); ++it)
            {
                const std::smatch& match = *it;
                std::string written = match.str(0);
                std::replace(written.begin(), written.end(), '\\', '/');
                const std::filesystem::path target = (from / written).lexically_normal();
                std::string moved = target.lexically_relative(to).generic_string();
                if (moved.empty())
                    moved = ".";
                if (written.back() == '/' && moved.back() != '/')
                    moved += '/';
                out.append(last, match[0].first);
                out += moved;
                last = match[0].second;
            }
            out.append(last, text.cend());
            return out;
        }
    }

    std::optional<std::string> RedirectedScriptsProject(const std::string& text, const std::filesystem::path& projectDirectory,
                                                        const std::filesystem::path& scriptsDirectory)
    {
        const std::string projectDir = NoxProjectDirValue(projectDirectory, scriptsDirectory);
        static const std::regex kProjectDir("<NoxProjectDir>[^<]*</NoxProjectDir>");
        if (std::regex_search(text, kProjectDir)) // (already redirected: only where the project folder is changes)
            return std::regex_replace(text, kProjectDir, "<NoxProjectDir>" + projectDir + "</NoxProjectDir>", std::regex_constants::format_first_only);
        static const std::regex kSdkProject(R"(<Project\s+Sdk\s*=\s*"Microsoft\.NET\.Sdk"\s*>)");
        std::smatch header;
        const size_t close = text.rfind("</Project>");
        if (!std::regex_search(text, header, kSdkProject) || close == std::string::npos || close < static_cast<size_t>(header.position(0)))
            return std::nullopt; // (not the plain SDK form: left as it is)
        const std::string top =
            "<Project>\n"
            "  <!-- NoxEditor: the build output stays out of the scripts folder (Unreal's Binaries and Intermediate): obj goes to the\n"
            "       project's Intermediate/Scripts/, the dll to Binaries/Scripts/. NoxProjectDir is the project folder, relative to this file. -->\n"
            "  <PropertyGroup>\n"
            "    <NoxProjectDir>" + projectDir + "</NoxProjectDir>\n"
            "    <BaseIntermediateOutputPath>$(NoxProjectDir)Intermediate/Scripts/$(MSBuildProjectName)/</BaseIntermediateOutputPath>\n"
            "  </PropertyGroup>\n"
            "  <Import Project=\"Sdk.props\" Sdk=\"Microsoft.NET.Sdk\" />\n"
            "  <PropertyGroup>\n"
            "    <OutputPath>$(NoxProjectDir)Binaries/Scripts/</OutputPath>\n"
            "  </PropertyGroup>\n"
            "  <ItemGroup>\n"
            "    <!-- (build output an older layout left here) -->\n"
            "    <Compile Remove=\"bin/**;obj/**\" />\n"
            "  </ItemGroup>";
        const size_t start = static_cast<size_t>(header.position(0));
        const size_t headerEnd = start + static_cast<size_t>(header.length(0));
        return text.substr(0, start) + top + text.substr(headerEnd, close - headerEnd) + "  <Import Project=\"Sdk.targets\" Sdk=\"Microsoft.NET.Sdk\" />\n" +
               text.substr(close);
    }

    namespace
    {

        bool IsCSharpKeyword(const std::string& name)
        {
            static const std::array<const char*, 77> kKeywords = {
                "abstract", "as", "base", "bool", "break", "byte", "case", "catch", "char", "checked", "class", "const", "continue",
                "decimal", "default", "delegate", "do", "double", "else", "enum", "event", "explicit", "extern", "false", "finally",
                "fixed", "float", "for", "foreach", "goto", "if", "implicit", "in", "int", "interface", "internal", "is", "lock", "long",
                "namespace", "new", "null", "object", "operator", "out", "override", "params", "private", "protected", "public",
                "readonly", "ref", "return", "sbyte", "sealed", "short", "sizeof", "stackalloc", "static", "string", "struct", "switch",
                "this", "throw", "true", "try", "typeof", "uint", "ulong", "unchecked", "unsafe", "ushort", "using", "virtual", "void",
                "volatile", "while" };
            return std::find(kKeywords.begin(), kKeywords.end(), name) != kKeywords.end();
        }

        bool IsWindowsDeviceName(const std::string& name)
        {
            std::string upper = name;
            std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            if (upper == "CON" || upper == "PRN" || upper == "AUX" || upper == "NUL")
                return true;
            return upper.size() == 4 && (upper.compare(0, 3, "COM") == 0 || upper.compare(0, 3, "LPT") == 0) && upper[3] >= '1' && upper[3] <= '9';
        }

        TemplateInfo ReadUserTemplate(const std::filesystem::path& folder)
        {
            TemplateInfo info;
            info.Kind = ProjectTemplate::User;
            info.Folder = folder;
            info.Name = folder.filename().string();
            try
            {
                const YAML::Node data = YAML::LoadFile((folder / "Template.yaml").string());
                const YAML::Node node = data["Template"];
                if (node["Name"]) info.Name = node["Name"].as<std::string>();
                if (node["Description"]) info.Description = node["Description"].as<std::string>();
                if (node["SourceName"]) info.SourceName = node["SourceName"].as<std::string>();
                if (node["WorldUnitsPerMeter"]) info.WorldUnitsPerMeter = node["WorldUnitsPerMeter"].as<float>();
                if (node["EngineVersion"]) info.EngineVersion = node["EngineVersion"].as<std::string>();
            }
            catch (const std::exception&)
            {
                info.SourceName.clear(); // (not a template: left out of the list)
            }
            info.Summary = info.Description.empty() ? std::string("Your template") : info.Description.substr(0, info.Description.find('\n'));
            std::error_code error;
            if (std::filesystem::is_regular_file(folder / "Template.png", error))
                info.Picture = folder / "Template.png";
            return info;
        }

        // A project made from a user template: its files copied, the old name replaced.
        bool CopyUserTemplate(const NewProjectSettings& settings, const std::filesystem::path& directory, std::string& error)
        {
            const TemplateInfo& source = settings.Template;
            const std::filesystem::path from = source.Folder / "Project";
            if (!CopyProjectFiles(from, directory, error))
                return false;
            const std::string& oldName = source.SourceName;
            const std::string& newName = settings.Name;

            std::error_code fileError;
            // The .nproj.
            const std::filesystem::path oldProject = directory / (oldName + ".nproj");
            const std::filesystem::path newProject = directory / (newName + ".nproj");
            std::string text;
            if (!ReadText(oldProject, text))
            {
                error = "the template has no " + oldName + ".nproj";
                return false;
            }
            std::filesystem::remove(oldProject, fileError);
            if (!WriteText(newProject, RenamedProjectFile(text, oldName, newName), error))
                return false;

            // The asset and scripts folders, as the .nproj says (no ScriptsDirectory: a template made before 2026-12-18, Assets/Scripts).
            std::filesystem::path assetDirectory = directory / "Assets";
            std::filesystem::path scripts;
            try
            {
                const YAML::Node data = YAML::LoadFile(newProject.string());
                if (data["Project"]["AssetDirectory"])
                    assetDirectory = directory / data["Project"]["AssetDirectory"].as<std::string>();
                if (data["Project"]["ScriptsDirectory"])
                    scripts = directory / data["Project"]["ScriptsDirectory"].as<std::string>();
            }
            catch (const std::exception&)
            {
            }
            if (scripts.empty())
                scripts = assetDirectory / "Scripts";

            // The scripts project and the sources, scenes and prefabs that name its classes.
            if (std::filesystem::exists(scripts / (oldName + ".csproj"), fileError))
            {
                std::string csproj;
                ReadText(scripts / (oldName + ".csproj"), csproj);
                csproj = std::regex_replace(csproj, std::regex("<AssemblyName>" + oldName + "</AssemblyName>"), "<AssemblyName>" + newName + "</AssemblyName>");
                csproj = std::regex_replace(csproj, std::regex("<RootNamespace>" + oldName + "</RootNamespace>"), "<RootNamespace>" + newName + "</RootNamespace>");
                std::filesystem::remove(scripts / (oldName + ".csproj"), fileError);
                if (!WriteText(scripts / (newName + ".csproj"), csproj, error))
                    return false;
            }
            for (auto it = std::filesystem::recursive_directory_iterator(directory, fileError); !fileError && it != std::filesystem::recursive_directory_iterator();
                 it.increment(fileError))
            {
                if (!it->is_regular_file())
                    continue;
                const std::string extension = it->path().extension().string();
                const bool csharp = extension == ".cs";
                const bool sceneLike = extension == ".nox" || extension == ".nprefab";
                if (!csharp && !sceneLike)
                    continue;
                std::string content;
                if (!ReadText(it->path(), content))
                    continue;
                const std::string renamed = csharp ? RenamedCSharp(content, oldName, newName) : RenamedScriptClasses(content, oldName, newName);
                if (renamed != content && !WriteText(it->path(), renamed, error))
                    return false;
            }

            // Its picture until the editor takes a screenshot.
            if (!source.Picture.empty())
            {
                std::filesystem::create_directories(directory / "Saved", fileError);
                std::filesystem::copy_file(source.Picture, TemplateThumbnailPath(directory), std::filesystem::copy_options::overwrite_existing, fileError);
            }
            return true;
        }
    }

    void SetSettingsFolderOverride(const std::filesystem::path& folder) { s_SettingsFolderOverride = folder; }

    std::vector<std::filesystem::path> LoadRecentProjects()
    {
        std::vector<std::filesystem::path> projects;
        std::ifstream file(SettingsFile("RecentProjects.txt"));
        std::string line;
        while (std::getline(file, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (!line.empty())
                projects.emplace_back(line);
        }
        return projects;
    }

    void RememberRecentProject(const std::filesystem::path& projectFile)
    {
        const std::filesystem::path absolute = Normalized(projectFile);
        std::vector<std::filesystem::path> projects = LoadRecentProjects();
        std::erase_if(projects, [&](const std::filesystem::path& recent) { return recent == absolute; });
        projects.insert(projects.begin(), absolute);
        if (projects.size() > 10)
            projects.resize(10);
        SaveRecent(projects);
    }

    void ForgetRecentProject(const std::filesystem::path& projectFile)
    {
        const std::filesystem::path absolute = Normalized(projectFile);
        std::vector<std::filesystem::path> projects = LoadRecentProjects();
        std::erase_if(projects, [&](const std::filesystem::path& recent) { return recent == absolute; });
        SaveRecent(projects);
    }

    bool GetOpenLastProjectAtStartup() { return ReadSetting("OpenLastProject", "0") == "1"; }
    void SetOpenLastProjectAtStartup(bool open) { WriteSetting("OpenLastProject", open ? "1" : "0"); }

    std::filesystem::path GetDefaultProjectLocation()
    {
        const std::string saved = ReadSetting("ProjectLocation", "");
        if (!saved.empty())
            return saved;
        const char* documents = SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS);
        if (documents)
            return std::filesystem::path(documents) / "Nox Projects";
        const char* home = SDL_GetUserFolder(SDL_FOLDER_HOME);
        return home ? std::filesystem::path(home) / "Nox Projects" : std::filesystem::path("Nox Projects");
    }

    void SetDefaultProjectLocation(const std::filesystem::path& location) { WriteSetting("ProjectLocation", location.generic_string()); }

    std::string ReadProjectName(const std::filesystem::path& projectFile)
    {
        try
        {
            const YAML::Node data = YAML::LoadFile(projectFile.string());
            if (const YAML::Node name = data["Project"]["Name"]; name && name.IsScalar())
                return name.as<std::string>();
        }
        catch (const std::exception&)
        {
        }
        return projectFile.stem().string();
    }

    std::string CheckProjectCompatibility(const std::filesystem::path& projectFile)
    {
        YAML::Node project;
        try
        {
            project = YAML::LoadFile(projectFile.string())["Project"];
        }
        catch (const std::exception& error)
        {
            return projectFile.filename().string() + " cannot be read: " + error.what();
        }
        if (!project || !project.IsMap() || !project["Name"])
            return projectFile.filename().string() + " is not a Nox project (no Project: Name).";
        const int format = project["FormatVersion"] ? project["FormatVersion"].as<int>(0) : 0;
        if (format > kProjectFormatVersion)
        {
            const std::string savedBy = project["EngineVersion"] ? project["EngineVersion"].as<std::string>() : std::string("a newer version");
            return "This project was saved by Nox " + savedBy + " (project format " + std::to_string(format) + "); this editor is Nox " +
                   kEngineVersion + " and reads format " + std::to_string(kProjectFormatVersion) + " at most. Open it with that version or newer.";
        }
        return {};
    }

    std::filesystem::path ThumbnailPath(const std::filesystem::path& projectDirectory)
    {
        return projectDirectory / "Saved" / "Thumbnail.png";
    }

    std::filesystem::path FindProjectPicture(const std::filesystem::path& projectFile)
    {
        const std::filesystem::path directory = projectFile.parent_path();
        for (const std::filesystem::path& candidate : { directory / (projectFile.stem().string() + ".png"), ThumbnailPath(directory),
                                                        TemplateThumbnailPath(directory) })
        {
            std::error_code error;
            if (std::filesystem::is_regular_file(candidate, error))
                return candidate;
        }
        return {};
    }

    std::filesystem::path FindSampleProject()
    {
        const char* base = SDL_GetBasePath();
        std::filesystem::path candidate = base ? std::filesystem::path(base) : std::filesystem::path();
        for (int depth = 0; depth < 8 && !candidate.empty(); ++depth)
        {
            std::error_code error;
            if (std::filesystem::exists(candidate / "Facerun/Facerun.nproj", error))
                return Normalized(candidate / "Facerun/Facerun.nproj");
            if (candidate == candidate.parent_path())
                break;
            candidate = candidate.parent_path();
        }
        return {};
    }

    // ---------------------------------------------------------------------------------------------------------------------- templates
    std::filesystem::path UserTemplatesDirectory()
    {
        const std::filesystem::path folder = SettingsFolder();
        return folder.empty() ? std::filesystem::path() : folder / "Templates";
    }

    std::filesystem::path TemplatePicturePath(ProjectTemplate projectTemplate)
    {
        // Relative to the editor's working folder, as its other assets (NoxEditor/).
        return projectTemplate == ProjectTemplate::Blank ? "assets/Templates/Blank.png" : "assets/Templates/Basic.png";
    }

    std::vector<TemplateInfo> ListTemplates()
    {
        std::vector<TemplateInfo> templates;
        {
            TemplateInfo basic;
            basic.Kind = ProjectTemplate::Basic;
            basic.Name = "Basic";
            basic.Summary = "Sky, sun, grid floor, flying camera";
            basic.Description = "Starts on a scene like Unreal's default level: a procedural sky (clouds, sun, moon at night) and a sun light in a "
                                "Lighting folder, a 50 m floor with collision and a world grid (1 m squares, 10 cm lines, true at any scale), and "
                                "a perspective camera that flies in Play (FlyCamera, the editor camera's fly mode: hold the right mouse button to look, W A S D, E / Q, Shift). "
                                "Saved as Scenes/Main, the project's Start Scene. Input actions in Input/ (IA_Move, IA_MouseLook ...) "
                                "bound in Input/IMC_Default, the project's default mapping context.";
            basic.Picture = TemplatePicturePath(ProjectTemplate::Basic);
            templates.push_back(basic);
        }
        {
            TemplateInfo blank;
            blank.Kind = ProjectTemplate::Blank;
            blank.Name = "Blank";
            blank.Summary = "Empty scene";
            blank.Description = "Starts on an empty scene: nothing in it, so the view is black until you add a sky or lights. The scripts project "
                                "is made all the same (Rotator and FlyCamera examples).";
            blank.Picture = TemplatePicturePath(ProjectTemplate::Blank);
            templates.push_back(blank);
        }
        {
            TemplateInfo flat;
            flat.Kind = ProjectTemplate::TwoD;
            flat.Name = "2D";
            flat.Summary = "Camera, floor, falling box";
            flat.Description = "Starts on a 2D scene in the 2D view: an orthographic camera 320 x 180 pixels large, a floor and a box that falls on it in "
                               "Play (2D physics). One unit is one pixel, 16 of them a meter, and pictures are drawn with hard pixels "
                               "(Project Settings > Rendering > 2D Texture Filter). Saved as Scenes/Main, the project's Start Scene.";
            flat.Picture = TemplatePicturePath(ProjectTemplate::TwoD);
            flat.WorldUnitsPerMeter = 16.0f;
            templates.push_back(flat);
        }
        const std::filesystem::path folder = UserTemplatesDirectory();
        std::error_code error;
        std::vector<TemplateInfo> user;
        if (!folder.empty() && std::filesystem::is_directory(folder, error))
            for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(folder, error))
            {
                if (!entry.is_directory() || !std::filesystem::is_regular_file(entry.path() / "Template.yaml", error))
                    continue;
                TemplateInfo info = ReadUserTemplate(entry.path());
                if (!info.SourceName.empty())
                    user.push_back(std::move(info));
            }
        std::sort(user.begin(), user.end(), [](const TemplateInfo& a, const TemplateInfo& b) { return a.Name < b.Name; });
        templates.insert(templates.end(), user.begin(), user.end());
        return templates;
    }

    std::filesystem::path SaveProjectAsTemplate(const std::filesystem::path& projectFile, const std::string& templateName,
                                                const std::string& description, std::string& error)
    {
        if (templateName.empty() || templateName.find_first_of("\\/:*?\"<>|") != std::string::npos || templateName.front() == '.' ||
            templateName.back() == '.' || templateName.back() == ' ' || IsWindowsDeviceName(templateName))
        {
            error = "the template's name must be a folder name (not empty, no \\ / : * ? \" < > |, not ending in a dot or space)";
            return {};
        }
        const std::filesystem::path root = UserTemplatesDirectory();
        if (root.empty())
        {
            error = "the user's settings folder is not available";
            return {};
        }
        std::string projectName;
        float units = 100.0f;
        try
        {
            const YAML::Node project = YAML::LoadFile(projectFile.string())["Project"];
            projectName = project["Name"].as<std::string>();
            if (project["WorldUnitsPerMeter"])
                units = project["WorldUnitsPerMeter"].as<float>();
        }
        catch (const std::exception& readError)
        {
            error = "cannot read " + projectFile.generic_string() + ": " + readError.what();
            return {};
        }
        if (projectFile.stem().string() != projectName)
        {
            error = "the .nproj's file name (" + projectFile.stem().string() + ") is not the project's Name (" + projectName + ")";
            return {};
        }

        const std::filesystem::path folder = root / templateName;
        const std::filesystem::path staging = root / (templateName + ".saving");
        std::error_code fileError;
        std::filesystem::remove_all(staging, fileError);
        if (!CopyProjectFiles(projectFile.parent_path(), staging / "Project", error))
        {
            std::filesystem::remove_all(staging, fileError);
            return {};
        }
        if (const std::filesystem::path picture = FindProjectPicture(projectFile); !picture.empty())
            std::filesystem::copy_file(picture, staging / "Template.png", std::filesystem::copy_options::overwrite_existing, fileError);

        YAML::Emitter out;
        out << YAML::BeginMap << YAML::Key << "Template" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "Name" << YAML::Value << templateName;
        out << YAML::Key << "Description" << YAML::Value << description;
        out << YAML::Key << "SourceName" << YAML::Value << projectName;
        out << YAML::Key << "WorldUnitsPerMeter" << YAML::Value << units;
        out << YAML::Key << "EngineVersion" << YAML::Value << kEngineVersion;
        out << YAML::EndMap << YAML::EndMap;
        if (!WriteText(staging / "Template.yaml", std::string(out.c_str()) + "\n", error))
        {
            std::filesystem::remove_all(staging, fileError);
            return {};
        }
        // Replaces the template of that name only once the new copy is complete.
        std::filesystem::remove_all(folder, fileError);
        std::filesystem::rename(staging, folder, fileError);
        if (fileError)
        {
            error = "cannot move the template into " + folder.generic_string() + ": " + fileError.message();
            std::filesystem::remove_all(staging, fileError);
            return {};
        }
        return folder;
    }

    bool DeleteUserTemplate(const std::filesystem::path& folder, std::string& error)
    {
        const std::filesystem::path root = Normalized(UserTemplatesDirectory());
        const std::filesystem::path target = Normalized(folder);
        if (root.empty() || target.parent_path() != root)
        {
            error = folder.generic_string() + " is not a user template";
            return false;
        }
        std::error_code fileError;
        std::filesystem::remove_all(target, fileError);
        if (fileError)
        {
            error = "cannot delete " + target.generic_string() + ": " + fileError.message();
            return false;
        }
        return true;
    }

    // -------------------------------------------------------------------------------------------------------------------- new project
    std::string GitIgnoreText()
    {
        return "# Made again by the editor on any computer: caches, builds, this computer's settings.\n"
               "# (Intermediate/ also holds the scripts' obj, Binaries/ their dll.)\n"
               "Intermediate/\n"
               "Binaries/\n"
               "Saved/\n"
               "Build/\n"
               "# The editor's MCP token (a secret) and screenshots.\n"
               ".nox/\n"
               "# IDEs.\n"
               ".vs/\n"
               ".idea/\n"
               "*.user\n"
               "*.DotSettings.user\n";
    }

    std::string GitAttributesText(bool lfs)
    {
        // Pictures, models, sounds, fonts, video and the engine's cooked (binary) assets.
        static const std::array<const char*, 33> kBinary = {
            "png", "jpg", "jpeg", "tga", "bmp", "psd", "tif", "tiff", "hdr", "exr", "dds", "ktx2",
            "glb", "fbx", "blend", "bin", "vox", "vdb",
            "wav", "ogg", "mp3", "flac",
            "ttf", "otf", "mp4", "webm",
            "ntex", "nmat", "nsmesh", "nmesh", "nskmesh", "nskel", "nanim" };
        std::string text = "# Text files: stored with LF line endings, checked out as the platform likes.\n"
                           "* text=auto\n";
        text += lfs ? "# Binary files: stored with Git LFS (run `git lfs install` once on every computer that clones this).\n"
                    : "# Binary files: never diffed or merged as text.\n";
        for (const char* extension : kBinary)
        {
            text += "*.";
            text += extension;
            text += lfs ? " filter=lfs diff=lfs merge=lfs -text\n" : " binary\n";
        }
        for (const char* extension : { "nacoustics", "nvdb", "nuib" })
        {
            text += "*.";
            text += extension;
            text += lfs ? " filter=lfs diff=lfs merge=lfs -text\n" : " binary\n";
        }
        return text;
    }

    std::string ValidateProjectName(const std::string& name)
    {
        if (name.empty())
            return "Type a name for the project.";
        if (name.size() > 64)
            return "The name is too long (64 characters at most).";
        if (std::isdigit(static_cast<unsigned char>(name.front())))
            return "The name cannot start with a digit (it is also the C# namespace of the scripts).";
        if (!std::all_of(name.begin(), name.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }))
            return "Use only letters A-Z, digits and _ (the name is also the folder, the C# namespace and the scripts' assembly).";
        if (IsCSharpKeyword(name))
            return "\"" + name + "\" is a C# keyword and cannot be the scripts' namespace.";
        if (name == "Nox" || name == "System" || name == "Microsoft")
            return "\"" + name + "\" is a namespace the scripts already use (the engine's or .NET's): choose another name.";
        if (IsWindowsDeviceName(name))
            return "\"" + name + "\" is a name Windows reserves for devices and cannot be a folder.";
        return {};
    }

    std::string ValidateNewProject(const NewProjectSettings& settings)
    {
        if (std::string error = ValidateProjectName(settings.Name); !error.empty())
            return error;
        if (settings.Location.empty())
            return "Choose a location.";
        if (settings.Template.Kind == ProjectTemplate::User)
        {
            std::error_code error;
            if (!std::filesystem::is_directory(settings.Template.Folder / "Project", error) || !ValidateProjectName(settings.Template.SourceName).empty())
                return "The template " + settings.Template.Name + " is missing or damaged (" + settings.Template.Folder.generic_string() + ").";
        }
        const std::filesystem::path folder = settings.Location / settings.Name;
        std::error_code error;
        if (std::filesystem::exists(folder, error) && !std::filesystem::is_empty(folder, error))
            return "The folder " + folder.generic_string() + " already exists and is not empty.";
        return {};
    }

    bool HasPendingBasicScene(const std::filesystem::path& projectDirectory)
    {
        std::string text;
        return ReadText(PendingTemplatePath(projectDirectory), text) && text.rfind("Basic", 0) == 0;
    }

    bool HasPending2DScene(const std::filesystem::path& projectDirectory)
    {
        std::string text;
        return ReadText(PendingTemplatePath(projectDirectory), text) && text.rfind("2D", 0) == 0;
    }

    void ClearPendingBasicScene(const std::filesystem::path& projectDirectory)
    {
        std::error_code error;
        std::filesystem::remove(PendingTemplatePath(projectDirectory), error);
    }

    std::filesystem::path CreateProject(const NewProjectSettings& settings, std::string& error)
    {
        error = ValidateNewProject(settings);
        if (!error.empty())
            return {};
        const std::filesystem::path directory = Normalized(settings.Location / settings.Name);
        std::error_code fileError;
        const bool existed = std::filesystem::exists(directory, fileError);
        // Nothing is left behind when a step fails: the folder this call made goes again (an empty one that was there is emptied).
        auto fail = [&](const std::string& message) -> std::filesystem::path
        {
            error = message;
            std::error_code cleanup;
            if (existed)
            {
                for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(directory, cleanup))
                    std::filesystem::remove_all(entry.path(), cleanup);
            }
            else
                std::filesystem::remove_all(directory, cleanup);
            return {};
        };

        const std::string& name = settings.Name;
        const std::filesystem::path projectFile = directory / (name + ".nproj");
        const std::filesystem::path assets = directory / "Assets";

        if (settings.Template.Kind == ProjectTemplate::User)
        {
            if (!CopyUserTemplate(settings, directory, error))
                return fail(error);
        }
        else
        {
            std::filesystem::create_directories(assets / "Scenes", fileError);
            if (fileError)
                return fail("cannot create the folders in " + directory.generic_string() + ": " + fileError.message());
            if (!WriteText(assets / "AssetRegistry.nxr", "AssetRegistry: []\n", error))
                return fail(error);

            char units[32];
            SDL_snprintf(units, sizeof(units), "%g", settings.WorldUnitsPerMeter);
            // The Start Scene is set once a scene is saved (Basic's when the editor builds it; Blank opens an empty scene until then).
            const std::string project =
                "Project:\n"
                "  Name: " + name + "\n"
                "  FormatVersion: " + std::to_string(kProjectFormatVersion) + "\n"
                "  EngineVersion: " + kEngineVersion + "\n"
                "  StartScene: 0\n"
                "  AssetDirectory: \"Assets\"\n"
                "  AssetRegistryPath: \"AssetRegistry.nxr\"\n"
                "  ScriptsDirectory: \"Scripts\"\n"
                "  ScriptModulePath: \"Binaries/Scripts/" + name + ".dll\"\n"
                "  WorldUnitsPerMeter: " + units + "\n"
                "  RenderQuality: Auto\n" +
                (settings.Template.Kind == ProjectTemplate::TwoD ? "  SpriteFilter: Nearest\n" : "");
            if (!WriteText(projectFile, project, error))
                return fail(error);
            if (!CreateScriptsProject(directory, directory / "Scripts", name, error))
                return fail(error);

            // The template's picture stands for the project in the Project Manager until the editor takes its screenshot (a missing
            // picture is no reason to fail: the list then shows its initial).
            std::filesystem::create_directories(directory / "Saved", fileError);
            {
                std::error_code pictureError;
                std::filesystem::copy_file(TemplatePicturePath(settings.Template.Kind), TemplateThumbnailPath(directory),
                                           std::filesystem::copy_options::overwrite_existing, pictureError);
            }
            if (settings.Template.Kind != ProjectTemplate::Blank &&
                !WriteText(PendingTemplatePath(directory), settings.Template.Kind == ProjectTemplate::TwoD ? "2D\n" : "Basic\n", error))
                return fail(error);
        }

        // Version control (a user template's own files are kept when it has them).
        if (settings.Versioning != VersionControl::None)
        {
            if (!std::filesystem::exists(directory / ".gitignore", fileError) && !WriteText(directory / ".gitignore", GitIgnoreText(), error))
                return fail(error);
            if (!std::filesystem::exists(directory / ".gitattributes", fileError) &&
                !WriteText(directory / ".gitattributes", GitAttributesText(settings.Versioning == VersionControl::GitLfs), error))
                return fail(error);
        }

        if (!WriteEngineProps(directory, error))
            return fail(error);

        SetDefaultProjectLocation(settings.Location);
        return projectFile;
    }

    // ------------------------------------------------------------------------------------------------------------------------ scripts
    std::string EngineReferenceText(const std::filesystem::path& projectDirectory, const std::filesystem::path& scriptsDirectory)
    {
        // The props file's path relative to the .csproj ($(MSBuildThisFileDirectory) is the .csproj's folder), so the project can move.
        std::error_code error;
        std::string props = std::filesystem::relative(projectDirectory / "Intermediate" / "Nox.Engine.props", scriptsDirectory, error).generic_string();
        if (error || props.empty())
            props = "../../Intermediate/Nox.Engine.props";
        return "  <!-- Where this computer's engine is: NoxEditor writes Intermediate/Nox.Engine.props whenever the project opens (not in version\n"
               "       control), so this file holds no absolute path. Open the project in NoxEditor once before building it in an IDE. -->\n"
               "  <Import Project=\"$(MSBuildThisFileDirectory)" + props + "\" Condition=\"Exists('$(MSBuildThisFileDirectory)" + props + "')\" />\n"
               "  <ItemGroup Condition=\"'$(NoxScriptCoreDll)' != ''\">\n"
               "    <Reference Include=\"Nox.ScriptCore\">\n"
               "      <HintPath>$(NoxScriptCoreDll)</HintPath>\n"
               "      <Private>false</Private>\n"
               "    </Reference>\n"
               "  </ItemGroup>\n"
               "  <ItemGroup Condition=\"'$(NoxScriptCoreProject)' != ''\">\n"
               "    <ProjectReference Include=\"$(NoxScriptCoreProject)\" Private=\"false\" />\n"
               "  </ItemGroup>\n";
    }

    bool WriteEngineProps(const std::filesystem::path& projectDirectory, std::string& error)
    {
        std::filesystem::path dll, csproj;
        FindScriptCore(dll, csproj);
        if (dll.empty() && csproj.empty())
            NOX_CORE_WARN("Scripts: Nox.ScriptCore was not found next to the editor nor in a repository above it; the scripts project cannot build");
        const std::string text =
            "<!-- Written by NoxEditor " + std::string(kEngineVersion) + " when the project opens: where this computer's engine is. Not in version\n"
            "     control (Intermediate/ is ignored); every computer writes its own. -->\n"
            "<Project>\n"
            "  <PropertyGroup>\n"
            "    <NoxEngineVersion>" + std::string(kEngineVersion) + "</NoxEngineVersion>\n"
            "    <NoxScriptCoreDll>" + XmlEscaped(dll.generic_string()) + "</NoxScriptCoreDll>\n"
            "    <NoxScriptCoreProject>" + XmlEscaped(csproj.generic_string()) + "</NoxScriptCoreProject>\n"
            "  </PropertyGroup>\n"
            "  <!-- Timer is Nox's in the scripts (with ImplicitUsings, System.Threading has one too). -->\n"
            "  <ItemGroup>\n"
            "    <Using Include=\"Nox.Timer\" Alias=\"Timer\" />\n"
            "  </ItemGroup>\n"
            "</Project>\n";
        const std::filesystem::path file = projectDirectory / "Intermediate" / "Nox.Engine.props";
        std::string existing;
        if (ReadText(file, existing) && existing == text)
            return true; // (unchanged: the IDE need not reload the project)
        std::error_code fileError;
        std::filesystem::create_directories(file.parent_path(), fileError);
        if (fileError)
        {
            error = "cannot create " + file.parent_path().generic_string() + ": " + fileError.message();
            return false;
        }
        return WriteText(file, text, error);
    }

    bool UpgradeScriptsProject(const std::filesystem::path& csproj, const std::filesystem::path& projectDirectory)
    {
        std::string text;
        if (!ReadText(csproj, text) || text.find("Nox.Engine.props") != std::string::npos)
            return false;
        // The two references the editor wrote before (an absolute dll path, or the repository's csproj by an absolute path).
        static const std::regex kOldReference(
            "  <ItemGroup>\\r?\\n"
            "(    <Reference Include=\"Nox\\.ScriptCore\">\\r?\\n      <HintPath>[^<]*Nox\\.ScriptCore\\.dll</HintPath>\\r?\\n      <Private>false</Private>\\r?\\n    </Reference>\\r?\\n"
            "|    <ProjectReference Include=\"[^\"]*Nox\\.ScriptCore\\.csproj\" Private=\"false\" />\\r?\\n)"
            "  </ItemGroup>\\r?\\n");
        std::smatch match;
        if (!std::regex_search(text, match, kOldReference))
            return false;
        // (only an absolute path: a relative one, as the sample project's, already moves with the repository)
        const std::string reference = match[1].str();
        const std::regex absolute("(<HintPath>|Include=\")([A-Za-z]:[/\\\\]|/)");
        if (!std::regex_search(reference, absolute))
            return false;
        const std::string upgraded = match.prefix().str() + EngineReferenceText(projectDirectory, csproj.parent_path()) + match.suffix().str();
        std::string error;
        if (!WriteText(csproj, upgraded, error))
        {
            NOX_CORE_WARN("Scripts: {}", error);
            return false;
        }
        NOX_CORE_INFO("Scripts: {} now finds the engine through Intermediate/Nox.Engine.props (it named an absolute path)", csproj.filename().string());
        return true;
    }

    bool CreateScriptsProject(const std::filesystem::path& projectDirectory, const std::filesystem::path& scriptsDirectory, const std::string& name,
                              std::string& error)
    {
        std::error_code fileError;
        std::filesystem::create_directories(scriptsDirectory, fileError);
        if (fileError)
        {
            error = "cannot create " + scriptsDirectory.generic_string() + ": " + fileError.message();
            return false;
        }
        // The same settings as the sample project's: a library the engine loads at run time; obj in Intermediate/Scripts/ and the dll in
        // Binaries/Scripts/ (RedirectedScriptsProject), where the editor's script build and loader look. The scripts are the folder's
        // own .cs files (any subfolders), no Source/ folder.
        const std::optional<std::string> csproj =
            RedirectedScriptsProject(ScriptsProjectText(name, EngineReferenceText(projectDirectory, scriptsDirectory)), projectDirectory, scriptsDirectory);
        if (!csproj || !WriteText(scriptsDirectory / (name + ".csproj"), *csproj, error))
            return false;
        if (!std::filesystem::exists(scriptsDirectory / "Rotator.cs", fileError) && !WriteText(scriptsDirectory / "Rotator.cs", RotatorSource(name), error))
            return false;
        if (!std::filesystem::exists(scriptsDirectory / "FlyCamera.cs", fileError) &&
            !WriteText(scriptsDirectory / "FlyCamera.cs", FlyCameraSource(name), error))
            return false;
        return WriteEngineProps(projectDirectory, error);
    }

    std::string ValidateScriptsFolder(const std::filesystem::path& projectDirectory, const std::filesystem::path& assetDirectory,
                                      const std::filesystem::path& relative)
    {
        const std::filesystem::path normal = relative.lexically_normal();
        if (relative.empty() || normal.empty() || normal == ".")
            return "Type a folder name, e.g. Scripts.";
        if (relative.is_absolute() || relative.has_root_name() || relative.has_root_directory())
            return "The scripts folder is a folder inside the project, written relative to it (e.g. Scripts or Code/Game).";
        for (const std::filesystem::path& part : normal)
            if (part == "..")
                return "The scripts folder must be inside the project folder.";
        static const std::array<const char*, 5> kReserved = { "Intermediate", "Binaries", "Saved", ".nox", "Build" };
        const std::string first = normal.begin()->string();
        for (const char* reserved : kReserved)
            if (first == reserved)
                return first + "/ is the editor's own folder (made again on every computer); pick another one.";
        const std::filesystem::path inProject = (projectDirectory / normal).lexically_normal();
        const std::filesystem::path assets = assetDirectory.lexically_normal();
        if (inProject == assets)
            return "That is the asset folder itself.";
        return {};
    }

    namespace
    {
        // Build output of the layout before 2026-12-18 (bin/, obj/ beside a .csproj, the old Binaries/): made again by any build.
        bool IsOldBuildOutputFolder(const std::string& name) { return name == "bin" || name == "obj" || name == "Binaries"; }

        void RemoveOldBuildOutput(const std::filesystem::path& scripts)
        {
            std::error_code error;
            std::vector<std::filesystem::path> folders;
            for (auto it = std::filesystem::recursive_directory_iterator(scripts, error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
            {
                if (it->is_directory() && IsOldBuildOutputFolder(it->path().filename().string()))
                {
                    folders.push_back(it->path());
                    it.disable_recursion_pending();
                }
            }
            for (const std::filesystem::path& folder : folders)
            {
                std::error_code removeError;
                std::filesystem::remove_all(folder, removeError);
                if (removeError)
                    NOX_CORE_WARN("Scripts: could not remove the old build output {}: {}", folder.generic_string(), removeError.message());
                else
                    NOX_CORE_INFO("Scripts: removed the old build output {}", folder.generic_string());
            }
        }

        // True when the folder holds nothing but old build output (an Assets/Scripts that git left behind after the scripts moved).
        bool OnlyOldBuildOutput(const std::filesystem::path& folder)
        {
            std::error_code error;
            for (auto it = std::filesystem::recursive_directory_iterator(folder, error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
            {
                if (it->is_directory())
                {
                    if (IsOldBuildOutputFolder(it->path().filename().string()))
                        it.disable_recursion_pending();
                    continue;
                }
                return false;
            }
            return !error;
        }

        // A project's .gitignore keeps the 2026-12-18 build folders out (only a file the project already has; nothing else in it changes).
        void IgnoreBuildFolders(const std::filesystem::path& projectDirectory)
        {
            const std::filesystem::path file = projectDirectory / ".gitignore";
            std::string text;
            if (!ReadText(file, text))
                return;
            std::string added;
            for (const char* line : { "Intermediate/", "Binaries/" })
            {
                const std::regex present("(^|\\n)/?" + std::string(line) + "\\r?(\\n|$)");
                if (!std::regex_search(text, present))
                    added += std::string(line) + "\n";
            }
            if (added.empty())
                return;
            if (!text.empty() && text.back() != '\n')
                text += '\n';
            text += "# The scripts' build output (obj and the dll, NoxEditor 2026-12-18).\n" + added;
            std::string error;
            if (!WriteText(file, text, error))
                NOX_CORE_WARN("Scripts: {}", error);
        }

        // Moves a folder: a rename, or (another drive) a copy and then the old one removed.
        bool MoveFolder(const std::filesystem::path& from, const std::filesystem::path& to, std::string& error)
        {
            std::error_code fileError;
            std::filesystem::create_directories(to.parent_path(), fileError);
            if (std::filesystem::exists(to, fileError) && std::filesystem::is_empty(to, fileError))
                std::filesystem::remove(to, fileError);
            fileError.clear();
            std::filesystem::rename(from, to, fileError);
            if (!fileError)
                return true;
            std::error_code copyError;
            std::filesystem::copy(from, to, std::filesystem::copy_options::recursive, copyError);
            if (copyError)
            {
                std::error_code ignored;
                std::filesystem::remove_all(to, ignored);
                error = "cannot move " + from.generic_string() + " to " + to.generic_string() + ": " + copyError.message();
                return false;
            }
            std::filesystem::remove_all(from, fileError);
            if (fileError)
            {
                // Everything is in the new place; only the old copy could not go (a code editor holding a file open, say).
                error = "The scripts were copied to " + to.generic_string() + ", but the old folder could not be removed fully (" + fileError.message() +
                        "; a code editor may hold it open): delete " + from.generic_string() + " yourself.";
                NOX_CORE_WARN("Scripts: {}", error);
            }
            return true;
        }

        void AddWarning(std::string& warnings, const std::string& warning)
        {
            warnings += (warnings.empty() ? "" : " ") + warning;
        }
    }

    bool MoveScriptsFolder(const std::filesystem::path& projectDirectory, const std::filesystem::path& assetDirectory, ProjectConfig& config,
                           const std::filesystem::path& newRelative, std::string& error)
    {
        if (const std::string invalid = ValidateScriptsFolder(projectDirectory, assetDirectory, newRelative); !invalid.empty())
        {
            error = invalid;
            return false;
        }
        const bool oldLayout = config.ScriptsDirectory.empty();
        const std::filesystem::path from = (oldLayout ? assetDirectory / "Scripts" : projectDirectory / config.ScriptsDirectory).lexically_normal();
        const std::filesystem::path relative = newRelative.lexically_normal();
        const std::filesystem::path to = (projectDirectory / relative).lexically_normal();
        std::error_code fileError;
        if (from == to)
        {
            config.ScriptsDirectory = relative;
            return true;
        }
        const std::string toText = to.lexically_relative(projectDirectory).generic_string();
        if (std::filesystem::exists(to, fileError) && !std::filesystem::is_empty(to, fileError))
        {
            error = toText + "/ already exists and is not empty; the scripts were not moved (pick another folder, or empty that one first).";
            return false;
        }
        if (!to.lexically_relative(from).empty() && *to.lexically_relative(from).begin() != "..")
        {
            error = "The new scripts folder cannot be inside the old one.";
            return false;
        }

        if (std::filesystem::is_directory(from, fileError))
        {
            RemoveOldBuildOutput(from); // (made again by the next build, now in Intermediate/ and Binaries/)
            if (!MoveFolder(from, to, error))
                return false;
            // Every .csproj in it: its relative paths made right for the new place, its output sent to Intermediate/ and Binaries/.
            std::vector<std::filesystem::path> projects;
            for (auto it = std::filesystem::recursive_directory_iterator(to, fileError); !fileError && it != std::filesystem::recursive_directory_iterator(); it.increment(fileError))
                if (it->is_regular_file() && it->path().extension() == ".csproj")
                    projects.push_back(it->path());
            for (const std::filesystem::path& csproj : projects)
            {
                std::string text;
                if (!ReadText(csproj, text))
                    continue;
                const std::filesystem::path oldFolder = from / csproj.parent_path().lexically_relative(to);
                const std::string relocated = RelocatedRelativePaths(text, oldFolder, csproj.parent_path());
                const std::optional<std::string> redirected = RedirectedScriptsProject(relocated, projectDirectory, csproj.parent_path());
                if (!redirected)
                {
                    const std::string warning = csproj.filename().string() + " is not a plain SDK project (<Project Sdk=\"Microsoft.NET.Sdk\">): its build "
                                                "output stays beside it.";
                    NOX_CORE_WARN("Scripts: {}", warning);
                    AddWarning(error, warning);
                }
                const std::string& updated = redirected ? *redirected : relocated;
                std::string writeError;
                if (updated != text && !WriteText(csproj, updated, writeError))
                {
                    NOX_CORE_WARN("Scripts: {}", writeError);
                    AddWarning(error, writeError);
                }
            }
        }
        else
        {
            std::filesystem::create_directories(to, fileError);
        }

        config.ScriptsDirectory = relative;
        if (oldLayout)
        {
            // The module paths were relative to the asset folder; now to the project folder (the editor's build puts them in Binaries/Scripts/).
            const std::string assembly = config.ScriptModulePath.empty() ? config.Name : config.ScriptModulePath.stem().string();
            config.ScriptModulePath = std::filesystem::path("Binaries") / "Scripts" / (assembly + ".dll");
            config.EditorScriptModulePath.clear(); // (found in Binaries/Scripts/ by its name)
            IgnoreBuildFolders(projectDirectory);
        }
        NOX_CORE_INFO("Scripts: moved {} to {}", from.generic_string(), to.generic_string());
        return true;
    }

    std::string MigrateScriptsLayout(const std::filesystem::path& projectDirectory, const std::filesystem::path& assetDirectory, ProjectConfig& config,
                                     bool& changed)
    {
        changed = false;
        std::error_code error;
        const std::filesystem::path old = assetDirectory / "Scripts";
        if (!config.ScriptsDirectory.empty())
        {
            // The scripts moved already (another computer, or git moved them): an Assets/Scripts left with only build output goes.
            if (std::filesystem::is_directory(old, error) && (projectDirectory / config.ScriptsDirectory).lexically_normal() != old.lexically_normal() &&
                OnlyOldBuildOutput(old))
            {
                std::filesystem::remove_all(old, error);
                if (!error)
                    NOX_CORE_INFO("Scripts: removed {} (only old build output was left in it)", old.generic_string());
                return {};
            }
            // C# files still in Assets/Scripts (say, ones git did not move because they were never committed) are not built any more:
            // say so instead of leaving them silently out of the build. Nothing is moved or deleted here.
            if (std::filesystem::is_directory(old, error) && (projectDirectory / config.ScriptsDirectory).lexically_normal() != old.lexically_normal())
            {
                for (auto it = std::filesystem::recursive_directory_iterator(old, error);
                     !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
                {
                    if (it->is_directory() && IsOldBuildOutputFolder(it->path().filename().string()))
                    {
                        it.disable_recursion_pending();
                        continue;
                    }
                    if (it->path().extension() == ".cs" || it->path().extension() == ".csproj")
                        return "Assets/Scripts still holds " + it->path().lexically_relative(old).generic_string() +
                               ", which is not built any more: the scripts are built from " + config.ScriptsDirectory.generic_string() +
                               "/. Move the file there.";
                }
            }
            return {};
        }
        if (!std::filesystem::is_directory(old, error))
            return {};
        bool hasProject = false;
        for (auto it = std::filesystem::recursive_directory_iterator(old, error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
        {
            if (it->is_directory() && IsOldBuildOutputFolder(it->path().filename().string()))
            {
                it.disable_recursion_pending();
                continue;
            }
            if (it->path().extension() == ".csproj")
            {
                hasProject = true;
                break;
            }
        }
        if (!hasProject)
            return {};
        std::string moveError;
        if (!MoveScriptsFolder(projectDirectory, assetDirectory, config, "Scripts", moveError))
            return "The C# scripts stay in Assets/Scripts: " + moveError;
        changed = true;
        return moveError; // (warnings of a move that happened)
    }
}

#include "ProjectLibrary.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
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

        std::string FreeCameraSource(const std::string& name)
        {
            return "using Nox;\n"
                   "\n"
                   "namespace " + name + ";\n"
                   "\n"
                   "// Flies the camera it is on in Play, like Unreal's default spectator: hold the right mouse button and move the mouse to look,\n"
                   "// W A S D to move, E / Q up and down, Shift faster, the mouse wheel changes the speed. A gamepad: the left stick moves, the right\n"
                   "// stick looks, the triggers fly up and down, the left shoulder is faster.\n"
                   "// It reads the Basic template's input actions (Input/IA_*.ninputaction, bound in Input/IMC_Default.ninputcontext -- double-click them\n"
                   "// in the Content Browser to change the keys); without them (another template) it reads the keys directly.\n"
                   "public sealed class FreeCamera : EntityBehaviour\n"
                   "{\n"
                   "    [Expose] public float MetersPerSecond = 6.0f;\n"
                   "    [Expose] public float FastMultiplier = 4.0f;\n"
                   "    [Expose] public float DegreesPerPixel = 0.15f;\n"
                   "\n"
                   "    InputAction m_Move, m_MouseLook, m_GamepadLook, m_Fly, m_Fast, m_LookHold;\n"
                   "\n"
                   "    protected override void OnCreate()\n"
                   "    {\n"
                   "        m_Move = Input.Action(\"IA_Move\");\n"
                   "        m_MouseLook = Input.Action(\"IA_MouseLook\");\n"
                   "        m_GamepadLook = Input.Action(\"IA_GamepadLook\");\n"
                   "        m_Fly = Input.Action(\"IA_Fly\");\n"
                   "        m_Fast = Input.Action(\"IA_Fast\");\n"
                   "        m_LookHold = Input.Action(\"IA_LookHold\");\n"
                   "    }\n"
                   "\n"
                   "    protected override void OnUpdate(float deltaTime)\n"
                   "    {\n"
                   "        bool actions = m_Move.IsValid;\n"
                   "        TransformComponent transform = GetComponent<TransformComponent>();\n"
                   "        Vector3 rotation = transform.LocalRotation; // radians: X pitch (up positive), Y yaw\n"
                   "\n"
                   "        bool mouseLook = actions ? m_LookHold.IsActuated : Input.IsMouseButtonDown(MouseButton.Right);\n"
                   "        Input.CursorLocked = mouseLook;\n"
                   "        // Pixels this frame, X right and Y up (IA_GamepadLook scales the right stick to the same).\n"
                   "        Vector2 look = new(0.0f, 0.0f);\n"
                   "        if (mouseLook)\n"
                   "            look = actions ? m_MouseLook.Vector2 : new Vector2(Input.MouseDelta.X, -Input.MouseDelta.Y);\n"
                   "        if (actions)\n"
                   "            look = look + m_GamepadLook.Vector2;\n"
                   "        if (look.X != 0.0f || look.Y != 0.0f)\n"
                   "        {\n"
                   "            float radiansPerPixel = DegreesPerPixel * (System.MathF.PI / 180.0f);\n"
                   "            rotation.Y -= look.X * radiansPerPixel;\n"
                   "            rotation.X = System.Math.Clamp(rotation.X + look.Y * radiansPerPixel, -1.55f, 1.55f);\n"
                   "            transform.LocalRotation = rotation;\n"
                   "        }\n"
                   "\n"
                   "        if (Input.ScrollDelta != 0.0f)\n"
                   "            MetersPerSecond = System.Math.Clamp(MetersPerSecond * System.MathF.Pow(1.2f, Input.ScrollDelta), 0.5f, 200.0f);\n"
                   "\n"
                   "        // The view direction from the angles (the camera looks down its -Z), and its right and up.\n"
                   "        float cosPitch = System.MathF.Cos(rotation.X);\n"
                   "        Vector3 forward = new(-System.MathF.Sin(rotation.Y) * cosPitch, System.MathF.Sin(rotation.X), -System.MathF.Cos(rotation.Y) * cosPitch);\n"
                   "        Vector3 right = new(System.MathF.Cos(rotation.Y), 0.0f, -System.MathF.Sin(rotation.Y));\n"
                   "        Vector3 up = new(0.0f, 1.0f, 0.0f);\n"
                   "\n"
                   "        Vector2 walk;\n"
                   "        float vertical;\n"
                   "        bool fast;\n"
                   "        if (actions)\n"
                   "        {\n"
                   "            walk = m_Move.Vector2;\n"
                   "            vertical = m_Fly.Value;\n"
                   "            fast = m_Fast.IsActuated;\n"
                   "        }\n"
                   "        else\n"
                   "        {\n"
                   "            walk = new Vector2((Input.IsKeyDown(KeyCode.D) ? 1.0f : 0.0f) - (Input.IsKeyDown(KeyCode.A) ? 1.0f : 0.0f),\n"
                   "                               (Input.IsKeyDown(KeyCode.W) ? 1.0f : 0.0f) - (Input.IsKeyDown(KeyCode.S) ? 1.0f : 0.0f));\n"
                   "            vertical = (Input.IsKeyDown(KeyCode.E) ? 1.0f : 0.0f) - (Input.IsKeyDown(KeyCode.Q) ? 1.0f : 0.0f);\n"
                   "            fast = Input.IsKeyDown(KeyCode.LeftShift);\n"
                   "        }\n"
                   "        Vector3 move = forward * walk.Y + right * walk.X + up * vertical;\n"
                   "        float length = System.MathF.Sqrt(move.X * move.X + move.Y * move.Y + move.Z * move.Z);\n"
                   "        if (length < 0.0001f)\n"
                   "            return;\n"
                   "        // A stick pushed half way moves at half speed; keys together (W + D) are not faster than one.\n"
                   "        float amount = System.MathF.Min(length, 1.0f);\n"
                   "        float speed = WorldUnits.FromMeters(MetersPerSecond) * (fast ? FastMultiplier : 1.0f);\n"
                   "        transform.LocalPosition = transform.LocalPosition + move * (speed * amount * deltaTime / length);\n"
                   "    }\n"
                   "}\n";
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
                   "\n" + engineReference +
                   "</Project>\n";
        }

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

            // The asset folder, as the .nproj says.
            std::filesystem::path assetDirectory = directory / "Assets";
            try
            {
                const YAML::Node data = YAML::LoadFile(newProject.string());
                if (data["Project"]["AssetDirectory"])
                    assetDirectory = directory / data["Project"]["AssetDirectory"].as<std::string>();
            }
            catch (const std::exception&)
            {
            }

            // The scripts project and the sources, scenes and prefabs that name its classes.
            const std::filesystem::path scripts = assetDirectory / "Scripts";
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
                                "a perspective camera that flies in Play (FreeCamera: hold the right mouse button to look, W A S D, E / Q, or a gamepad). "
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
                                "is made all the same (Rotator and FreeCamera examples).";
            blank.Picture = TemplatePicturePath(ProjectTemplate::Blank);
            templates.push_back(blank);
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
               "Intermediate/\n"
               "Saved/\n"
               "Build/\n"
               "# The editor's MCP token (a secret) and screenshots.\n"
               ".nox/\n"
               "# The scripts' build output.\n"
               "Assets/Scripts/bin/\n"
               "Assets/Scripts/obj/\n"
               "Assets/Scripts/Binaries/\n"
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
            if (!fileError)
                std::filesystem::create_directories(assets / "Scripts", fileError);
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
                "  ScriptModulePath: \"Scripts/Binaries/" + name + ".dll\"\n"
                "  WorldUnitsPerMeter: " + units + "\n"
                "  RenderQuality: Auto\n";
            if (!WriteText(projectFile, project, error))
                return fail(error);
            if (!CreateScriptsProject(directory, assets, name, error))
                return fail(error);

            // The template's picture stands for the project in the Project Manager until the editor takes its screenshot (a missing
            // picture is no reason to fail: the list then shows its initial).
            std::filesystem::create_directories(directory / "Saved", fileError);
            {
                std::error_code pictureError;
                std::filesystem::copy_file(TemplatePicturePath(settings.Template.Kind), TemplateThumbnailPath(directory),
                                           std::filesystem::copy_options::overwrite_existing, pictureError);
            }
            if (settings.Template.Kind == ProjectTemplate::Basic && !WriteText(PendingTemplatePath(directory), "Basic\n", error))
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

    bool CreateScriptsProject(const std::filesystem::path& projectDirectory, const std::filesystem::path& assetDirectory, const std::string& name,
                              std::string& error)
    {
        const std::filesystem::path scripts = assetDirectory / "Scripts";
        std::error_code fileError;
        std::filesystem::create_directories(scripts / "Source", fileError);
        if (fileError)
        {
            error = "cannot create " + (scripts / "Source").generic_string() + ": " + fileError.message();
            return false;
        }
        // The same settings as the sample project's: a library the engine loads at run time, its output in bin/<Configuration>/
        // (where the editor's script build and loader look).
        if (!WriteText(scripts / (name + ".csproj"), ScriptsProjectText(name, EngineReferenceText(projectDirectory, scripts)), error))
            return false;
        if (!std::filesystem::exists(scripts / "Source/Rotator.cs", fileError) && !WriteText(scripts / "Source/Rotator.cs", RotatorSource(name), error))
            return false;
        if (!std::filesystem::exists(scripts / "Source/FreeCamera.cs", fileError) &&
            !WriteText(scripts / "Source/FreeCamera.cs", FreeCameraSource(name), error))
            return false;
        return WriteEngineProps(projectDirectory, error);
    }
}

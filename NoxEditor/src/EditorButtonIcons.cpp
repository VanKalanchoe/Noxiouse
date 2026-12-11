#include "EditorButtonIcons.h"

#include <NoxUI/Widgets/UIButton.h>

#include <cctype>
#include <unordered_map>

namespace Nox
{
    namespace
    {
        std::string Normalize(std::string_view text)
        {
            // "+ Add Parameter" and "Open" read as "add parameter" and "open"; a count in brackets ("Revert All (3)") is
            // not part of the name.
            while (!text.empty() && (text.front() == '+' || text.front() == ' '))
                text.remove_prefix(1);
            if (const size_t bracket = text.find(" ("); bracket != std::string_view::npos)
                text = text.substr(0, bracket);
            while (!text.empty() && (text.back() == '.' || text.back() == ' '))
                text.remove_suffix(1);
            std::string out;
            out.reserve(text.size());
            for (const char c : text)
                out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            return out;
        }

        const std::unordered_map<std::string, const char*>& ExactIcons()
        {
            static const std::unordered_map<std::string, const char*> table = {
                { "ok", "check" },
                { "done", "check" },
                { "apply", "check" },
                { "confirm", "check" },
                { "cancel", "x" },
                { "close", "x" },
                { "don't save", "x" },
                { "save", "save" },
                { "save and play", "play" },
                { "open", "folder-open" },
                { "browse", "folder-open" },
                { "show in folder", "folder-open" },
                { "new folder", "folder-plus" },
                { "play / pause", "play" },
                { "go to", "arrow-right" },
                { "edit keys", "keyboard" },
                { "choose icon", "image" },
                { "clear icon", "image-off" },
                { "dock in layout", "panels-top-left" },
                { "unfreeze culling", "snowflake" },
                { "show all", "eye" },
                { "entity slots", "list" },
                { "scanning", "loader-circle" },
                { "material", "palette" },
                { "material shader", "file-code" },
                { "material graph", "workflow" },
                { "project settings", "settings" },
                { "convert to world partition", "grid-3x3" },
                { "select instance root", "mouse-pointer-click" },
                { "change from code", "code" },
                { "split into separate entities", "split" },
                { "save stats report", "file-text" },
            };
            return table;
        }

        const std::unordered_map<std::string, const char*>& FirstWordIcons()
        {
            static const std::unordered_map<std::string, const char*> table = {
                { "add", "plus" },
                { "new", "plus" },
                { "create", "plus" },
                { "remove", "circle-minus" },
                { "delete", "trash-2" },
                { "reset", "rotate-ccw" },
                { "restart", "rotate-ccw" },
                { "revert", "undo-2" },
                { "restore", "undo-2" },
                { "open", "external-link" },
                { "save", "save" },
                { "duplicate", "copy" },
                { "copy", "copy" },
                { "paste", "clipboard-paste" },
                { "rename", "pencil" },
                { "edit", "pencil" },
                { "change", "pencil" },
                { "replace", "replace" },
                { "clear", "eraser" },
                { "export", "file-output" },
                { "dump", "file-output" },
                { "import", "file-input" },
                { "apply", "check" },
                { "build", "hammer" },
                { "compile", "hammer" },
                { "convert", "repeat" },
                { "show", "eye" },
                { "hide", "eye-off" },
                { "select", "mouse-pointer-click" },
                { "choose", "mouse-pointer-click" },
                { "refresh", "refresh-cw" },
                { "rescan", "refresh-cw" },
                { "reload", "refresh-cw" },
                { "recapture", "camera" },
                { "capture", "camera" },
                { "play", "play" },
                { "start", "play" },
                { "run", "play" },
                { "stop", "square" },
                { "pause", "pause" },
                { "step", "step-forward" },
                { "record", "circle-dot" },
                { "bake", "flame" },
                { "generate", "sparkles" },
                { "test", "flask-conical" },
                { "measure", "ruler" },
                { "fit", "scan" },
                { "split", "split" },
                { "unpack", "package-open" },
                { "package", "package" },
                { "bind", "link" },
                { "press", "keyboard" },
                { "dock", "panels-top-left" },
                { "move", "move" },
                { "go", "arrow-right" },
                { "next", "arrow-right" },
                { "back", "arrow-left" },
                { "previous", "arrow-left" },
                { "install", "download" },
                { "download", "download" },
                { "upload", "upload" },
                { "connect", "plug" },
                { "disconnect", "unplug" },
                { "launch", "rocket" },
                { "help", "circle-help" },
                { "settings", "settings" },
            };
            return table;
        }
    }

    std::string EditorButtonIconFor(std::string_view text)
    {
        // Symbol buttons (their icon replaces the symbol: UIButton::IconReplacesText).
        if (text == "x" || text == "X")
            return "lucide:x";
        if (text == "+")
            return "lucide:plus";
        if (text == "-")
            return "lucide:minus";
        if (text == "<")
            return "lucide:chevron-left";
        if (text == ">")
            return "lucide:chevron-right";
        if (text == "v")
            return "lucide:chevron-down";
        if (text == "..." || text == "\xE2\x80\xA6")
            return "lucide:ellipsis";

        const std::string name = Normalize(text);
        if (name.empty())
            return {};
        if (const auto it = ExactIcons().find(name); it != ExactIcons().end())
            return std::string("lucide:") + it->second;
        const std::string firstWord = name.substr(0, name.find(' '));
        if (const auto it = FirstWordIcons().find(firstWord); it != FirstWordIcons().end())
            return std::string("lucide:") + it->second;
        return {};
    }

    void RegisterEditorButtonIcons()
    {
        NoxUI::UIButton::SetDefaultIconResolver([](std::string_view text) { return EditorButtonIconFor(text); });
    }
}

#include "ScriptBindings.h"

#include <Coral/Assembly.hpp>
#include <Coral/String.hpp>

#include <cstring>
#include <string>
#include <vector>

#include "NoxCore/Core/GameControl.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/UI/GameUIManager.h"

namespace Nox::ScriptBindings
{
    namespace
    {
        Coral::Bool32 UISetProperty(uint64_t entityID, Coral::String element, Coral::String property, Coral::String value)
        {
            if (!OnMainThread("UIDocumentComponent.SetProperty") || !GetScene())
                return false;
            return GetScene()->GetGameUI().SetElementProperty(UUID(entityID), std::string(element), std::string(property), std::string(value));
        }

        // Rows separated by \x1e; a row is key \x1f value \x1f key \x1f value ...
        void UISetItems(uint64_t entityID, Coral::String key, Coral::String encoded)
        {
            if (!OnMainThread("UIDocumentComponent.SetItems") || !GetScene())
                return;
            const std::string text = encoded;
            std::vector<NoxUI::UIDataContext::DataRow> rows;
            size_t start = 0;
            while (start < text.size())
            {
                size_t end = text.find('\x1e', start);
                if (end == std::string::npos)
                    end = text.size();
                NoxUI::UIDataContext::DataRow row;
                size_t at = start;
                while (at < end)
                {
                    const size_t keyEnd = std::min(text.find('\x1f', at), end);
                    const size_t valueEnd = keyEnd < end ? std::min(text.find('\x1f', keyEnd + 1), end) : end;
                    row[text.substr(at, keyEnd - at)] = keyEnd < end ? text.substr(keyEnd + 1, valueEnd - keyEnd - 1) : std::string();
                    at = valueEnd + 1;
                }
                rows.push_back(std::move(row));
                start = end + 1;
            }
            GetScene()->GetGameUI().SetItems(UUID(entityID), std::string(key), std::move(rows));
        }

        // The name's length in bytes; at most `capacity` of them are written.
        int UIGetElementAt(uint64_t entityID, float x, float y, char* buffer, int capacity)
        {
            if (!OnMainThread("UIDocumentComponent.GetElementAt") || !GetScene())
                return 0;
            const std::string name = GetScene()->GetGameUI().GetElementAt(UUID(entityID), x, y);
            if (buffer && capacity > 0)
                std::memcpy(buffer, name.data(), std::min(name.size(), static_cast<size_t>(capacity)));
            return static_cast<int>(name.size());
        }

        Coral::Bool32 UIGetElementRect(uint64_t entityID, Coral::String element, float* minMax)
        {
            if (!OnMainThread("UIDocumentComponent.GetElementRect") || !GetScene())
                return false;
            glm::vec4 rect{ 0.0f };
            if (!GetScene()->GetGameUI().GetElementRect(UUID(entityID), std::string(element), rect))
                return false;
            std::memcpy(minMax, &rect, sizeof(rect));
            return true;
        }

        float UIGetScale(uint64_t entityID)
        {
            return OnMainThread("UIDocumentComponent.Scale") && GetScene() ? GetScene()->GetGameUI().GetScale(UUID(entityID)) : 1.0f;
        }

        void GameQuit()
        {
            if (OnMainThread("Game.Quit"))
                GameControl::RequestQuit();
        }

        Coral::Bool32 GameGetQuitOnEscape() { return GameControl::QuitsOnEscape(); }

        void GameSetQuitOnEscape(Coral::Bool32 quit)
        {
            if (OnMainThread("Game.QuitOnEscape"))
                GameControl::SetQuitOnEscape(static_cast<bool>(quit));
        }
    }

    void RegisterUIExtras(Coral::ManagedAssembly& assembly)
    {
        constexpr const char* type = "Nox.InternalCallsUI";
        assembly.AddInternalCall(type, "UI_SetProperty", reinterpret_cast<void*>(&UISetProperty));
        assembly.AddInternalCall(type, "UI_SetItems", reinterpret_cast<void*>(&UISetItems));
        assembly.AddInternalCall(type, "UI_GetElementAt", reinterpret_cast<void*>(&UIGetElementAt));
        assembly.AddInternalCall(type, "UI_GetElementRect", reinterpret_cast<void*>(&UIGetElementRect));
        assembly.AddInternalCall(type, "UI_GetScale", reinterpret_cast<void*>(&UIGetScale));
        assembly.AddInternalCall(type, "Game_Quit", reinterpret_cast<void*>(&GameQuit));
        assembly.AddInternalCall(type, "Game_GetQuitOnEscape", reinterpret_cast<void*>(&GameGetQuitOnEscape));
        assembly.AddInternalCall(type, "Game_SetQuitOnEscape", reinterpret_cast<void*>(&GameSetQuitOnEscape));
    }
}

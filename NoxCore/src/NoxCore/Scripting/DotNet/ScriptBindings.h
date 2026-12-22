#pragma once
// Internal calls kept out of DotNetBackend.cpp, by area. Each Register* adds its own class's calls (Nox.InternalCalls2D, ...) to the
// script core assembly; DotNetBackend::RegisterInternalCalls runs them before the calls are uploaded.

#include <cstdint>
#include <string>

#include "NoxCore/Asset/Asset.h"

namespace Coral { class ManagedAssembly; }

namespace Nox
{
    class Scene;

    namespace ScriptBindings
    {
        Scene* GetScene();                     // the running one, or null
        bool OnMainThread(const char* call);   // logs an error and returns false on a job's thread
        // An asset by its path under the project's asset folder; 0 (and an error in the log) when there is none, 0 for "".
        AssetHandle FindAssetByPath(const std::string& path, AssetType type, const char* call);
        AssetHandle FindSound(const std::string& path, const char* call);                 // a clip or an audio graph; 0 is logged
        bool FindAudioBus(const std::string& name, uint64_t& outBus, const char* call);  // a mixer bus by name; none is logged

        void RegisterSprites2D(Coral::ManagedAssembly& assembly);  // ScriptBindings2D.cpp      <-> InternalCalls2D.cs
        void RegisterTilemaps(Coral::ManagedAssembly& assembly);   // ScriptBindingsTilemap.cpp <-> InternalCallsTilemap.cs
        void RegisterPhysics2D(Coral::ManagedAssembly& assembly);  // ScriptBindingsPhysics2D.cpp <-> InternalCallsPhysics2D.cs
        void RegisterAudioExtras(Coral::ManagedAssembly& assembly); // ScriptBindingsAudio.cpp  <-> InternalCallsAudio.cs
        void RegisterEntityExtras(Coral::ManagedAssembly& assembly); // ScriptBindingsEntity.cpp <-> InternalCallsEntity.cs
        void RegisterGame(Coral::ManagedAssembly& assembly);         // ScriptBindingsGame.cpp  <-> InternalCallsGame.cs
        void RegisterUIExtras(Coral::ManagedAssembly& assembly);     // ScriptBindingsUI.cpp    <-> InternalCallsUI.cs
    }
}

#pragma once
// Internal calls kept out of DotNetBackend.cpp, by area. Each Register* adds its own class's calls (Nox.InternalCalls2D, ...) to the
// script core assembly; DotNetBackend::RegisterInternalCalls runs them before the calls are uploaded.

namespace Coral { class ManagedAssembly; }

namespace Nox
{
    class Scene;

    namespace ScriptBindings
    {
        Scene* GetScene();                     // the running one, or null
        bool OnMainThread(const char* call);   // logs an error and returns false on a job's thread

        void RegisterSprites2D(Coral::ManagedAssembly& assembly);  // ScriptBindings2D.cpp      <-> InternalCalls2D.cs
        void RegisterTilemaps(Coral::ManagedAssembly& assembly);   // ScriptBindingsTilemap.cpp <-> InternalCallsTilemap.cs
        void RegisterPhysics2D(Coral::ManagedAssembly& assembly);  // ScriptBindingsPhysics2D.cpp <-> InternalCallsPhysics2D.cs
        void RegisterAudioExtras(Coral::ManagedAssembly& assembly); // ScriptBindingsAudio.cpp  <-> InternalCallsAudio.cs
        void RegisterEntityExtras(Coral::ManagedAssembly& assembly); // ScriptBindingsEntity.cpp <-> InternalCallsEntity.cs
    }
}

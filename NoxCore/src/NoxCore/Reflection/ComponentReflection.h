#pragma once

#include "NoxCore/Reflection/TypeMeta.h"
#include "NoxCore/Scene/Entity.h"

namespace Nox
{
    // Registers an ECS component T in TypeRegistry and automatically wires its entt::registry
    // lifecycle ops (Has, Get, Add, Remove, Reset, Copy).
    template <typename T>
    TypeBuilder<T> ReflectComponent(std::string canonicalName, std::string displayName, std::string category)
    {
        auto builder = ReflectType<T>(std::move(canonicalName), std::move(displayName), std::move(category));
        TypeDesc& desc = builder.Desc();
        desc.Flags |= TypeFlags::Component;
        desc.EntityOps.Has = [](Entity e) -> bool { return e && e.HasComponent<T>(); };
        desc.EntityOps.Get = [](Entity e) -> void* { return (e && e.HasComponent<T>()) ? static_cast<void*>(&e.GetComponent<T>()) : nullptr; };
        desc.EntityOps.GetConst = [](Entity e) -> const void* { return (e && e.HasComponent<T>()) ? static_cast<const void*>(&e.GetComponent<T>()) : nullptr; };
        desc.EntityOps.Add = [](Entity e) -> void* { return e ? static_cast<void*>(&e.AddComponent<T>()) : nullptr; };
        desc.EntityOps.Remove = [](Entity e) { if (e && e.HasComponent<T>()) e.RemoveComponent<T>(); };
        desc.EntityOps.Reset = [](Entity e) { if (e && e.HasComponent<T>()) e.GetComponent<T>() = T{}; };
        desc.EntityOps.Copy = [](Entity src, Entity dst)
        {
            if (!src || !dst || !src.HasComponent<T>())
                return;
            if (dst.HasComponent<T>())
                dst.GetComponent<T>() = src.GetComponent<T>();
            else
                dst.AddComponent<T>(src.GetComponent<T>());
        };
        return builder;
    }

    // Idempotent (std::call_once): guarantees all core reflected ECS components are registered in TypeRegistry.
    void EnsureCoreComponentReflectionRegistered();
}

#pragma once

namespace Nox
{
    // Called once by EnsureCoreComponentReflectionRegistered (ComponentReflection.cpp).
    void RegisterSprite2DEnums(); // before the components that use them (SpriteRendererComponent)
    void RegisterComponents2D();
}

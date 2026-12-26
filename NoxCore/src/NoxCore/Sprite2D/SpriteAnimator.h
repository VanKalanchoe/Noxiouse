#pragma once
// Plays a sprite animation: which frame an AnimatedSpriteComponent shows and which events it fired. No scene and no assets here, so the tests
// run it on its own (Tests/Sprite2DTests.inl); Scene::UpdateSprites2D calls it.

#include "NoxCore/Scene/Components2D.h"

namespace Nox
{
    struct SpriteAnimation;
    struct SpriteFramesData;

    // One update. Fills FiredEvents with this update's events only: a frame's event once each time the frame comes up, and
    // "finished:<animation>" once when an animation that does not loop has ended (its last frame stays). Returns the animation shown, null
    // when the sprite frames have none of that name or it has no frames.
    const SpriteAnimation* AdvanceAnimatedSprite(AnimatedSpriteComponent& sprite, const SpriteFramesData& frames, float deltaTime);
}

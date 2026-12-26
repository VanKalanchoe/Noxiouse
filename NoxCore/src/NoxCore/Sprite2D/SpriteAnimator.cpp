#include "SpriteAnimator.h"

#include "SpriteFramesAsset.h"

#include <algorithm>
#include <cmath>

namespace Nox
{
    namespace
    {
        // The next frame in playing order. False: the animation has ended.
        bool StepFrame(AnimatedSpriteComponent& sprite, const SpriteAnimation& animation, int32_t playDirection)
        {
            const int32_t count = static_cast<int32_t>(animation.Frames.size());
            const int32_t next = sprite.Frame + playDirection * sprite.Direction;
            if (next >= 0 && next < count)
            {
                sprite.Frame = next;
                return true;
            }
            switch (animation.Loop)
            {
            case SpriteLoop::None: return false;
            case SpriteLoop::Loop: sprite.Frame = next < 0 ? count - 1 : 0; return true;
            case SpriteLoop::PingPong: // 0 1 2 1 0 1: the ends once
                sprite.Direction = -sprite.Direction;
                sprite.Frame = std::clamp(sprite.Frame + playDirection * sprite.Direction, 0, count - 1);
                return true;
            }
            return false;
        }
    }

    const SpriteAnimation* AdvanceAnimatedSprite(AnimatedSpriteComponent& sprite, const SpriteFramesData& frames, float deltaTime)
    {
        sprite.FiredEvents.clear();
        if (!sprite.Started)
        {
            sprite.Started = true;
            sprite.Playing = sprite.PlayOnStart;
        }

        const SpriteAnimation* animation = frames.Find(sprite.Animation);
        const bool begins = sprite.AppliedAnimation != sprite.Animation;
        if (begins)
        {
            // Another name was set (by a script's Play, which cleared the old one and may have chosen a frame since; or the field itself).
            if (!sprite.AppliedAnimation.empty())
                sprite.Frame = 0;
            sprite.AppliedAnimation = sprite.Animation;
            sprite.FrameTime = 0.0f;
            sprite.Direction = 1;
            sprite.Finished = false;
            sprite.FrameEntered = true;
            if (sprite.Frame == 0 && sprite.SpeedScale < 0.0f && animation)
                sprite.Frame = static_cast<int32_t>(animation->Frames.size()) - 1;
        }
        if (!animation || animation->Frames.empty())
            return nullptr;
        // (other Sprite Frames with fewer pictures, or the asset was edited)
        sprite.Frame = std::clamp(sprite.Frame, 0, static_cast<int32_t>(animation->Frames.size()) - 1);

        if (!sprite.Playing)
        {
            sprite.FrameEntered = false;
            return animation;
        }
        const auto fireFrameEvent = [&]()
        {
            if (const std::string& name = animation->Frames[sprite.Frame].Event; !name.empty())
                sprite.FiredEvents.push_back(name);
        };
        if (sprite.FrameEntered)
        {
            sprite.FrameEntered = false;
            fireFrameEvent();
            if (begins)
                return animation; // its first frame stays its whole time, however long the update that brought it took
        }

        float duration = 0.0f;
        for (const SpriteFrame& frame : animation->Frames)
            duration += std::max(frame.Duration, 0.0f);
        float left = deltaTime * animation->FramesPerSecond * std::abs(sprite.SpeedScale); // in frames, as FrameTime
        if (!(left > 0.0f) || !(duration > 0.0f))
            return animation;
        const int32_t playDirection = sprite.SpeedScale < 0.0f ? -1 : 1;
        // A long hitch catches up through at most a few rounds of a looping animation.
        if (animation->Loop != SpriteLoop::None && left > duration * 4.0f)
            left = std::fmod(left, duration) + duration * 3.0f;
        while (true)
        {
            const float frameLeft = std::max(animation->Frames[sprite.Frame].Duration, 0.0f) - sprite.FrameTime;
            if (left < frameLeft)
            {
                sprite.FrameTime += left;
                break;
            }
            left -= std::max(frameLeft, 0.0f);
            sprite.FrameTime = 0.0f;
            if (!StepFrame(sprite, *animation, playDirection))
            {
                sprite.Playing = false;
                sprite.Finished = true;
                sprite.FiredEvents.push_back("finished:" + animation->Name);
                break;
            }
            fireFrameEvent();
        }
        return animation;
    }
}

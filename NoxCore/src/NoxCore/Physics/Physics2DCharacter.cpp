// CharacterBody2D's movement: swept against the world with a small gap kept to every surface ("skin"), sliding, floors with slopes and
// snapping, platforms that carry, dynamic bodies pushed. The world's shapes are gathered once per move; everything else is math on them.
#include "Physics2DInternal.h"

#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Profiling/Profiler.h"

#include <algorithm>
#include <cfloat>

namespace Nox
{
    using namespace Physics2DDetail;

    namespace
    {
        glm::vec2 Slide(const glm::vec2& motion, const glm::vec2& normal) { return motion - normal * glm::dot(motion, normal); }

        enum class Surface { Floor, Wall, Ceiling };
        Surface Classify(const glm::vec2& normal, float floorCosine)
        {
            return normal.y >= floorCosine ? Surface::Floor : normal.y <= -floorCosine ? Surface::Ceiling : Surface::Wall;
        }
    }

    // A chain's segment is solid from one side: a character whose middle is behind it is let through.
    bool Physics2DWorld::Mover::IsBehind(const Candidate& candidate) const
    {
        return candidate.Shape.OneSided && glm::dot(candidate.Shape.Front, Center + Offset - candidate.Shape.Points[0]) < 0.0f;
    }

    // Where the motion ends. Surfaces are met at half the skin and the character stops a whole skin away: moving along a floor it is
    // always further from it than what counts as a hit, so the seams between tiles are never felt.
    Physics2DWorld::Mover::Hit Physics2DWorld::Mover::Cast(const glm::vec2& motion, const Body* exclude) const
    {
        Hit best;
        const float length = glm::length(motion);
        if (length < Skin * 1e-3f)
            return best;
        const float touch = Skin * 0.5f;
        for (const Candidate& candidate : Candidates)
        {
            if (candidate.Owner == exclude || IsBehind(candidate))
                continue;
            const bool oneWay = candidate.Shape.Info->OneWay;
            if (oneWay && glm::dot(motion, candidate.Up) >= 0.0f)
                continue;
            for (const PlacedShape& shape : Shapes)
            {
                float t = 0.0f;
                for (int iteration = 0; iteration < 32; ++iteration)
                {
                    const SeparationResult gap = Separation(candidate.Shape, shape, Offset + motion * t);
                    if (iteration == 0 && oneWay && gap.Distance < -candidate.OneWayTolerance)
                        break; // jumping up through it
                    const float closing = -glm::dot(motion, gap.Normal);
                    if (closing <= length * 1e-4f || gap.Distance - closing * (1.0f - t) >= touch)
                        break; // the plane between the two is never crossed
                    if (gap.Distance > touch * 1.05f && iteration < 31)
                    {
                        t += (gap.Distance - touch) / closing;
                        if (t > 1.0f)
                            break;
                        continue;
                    }
                    if (oneWay && glm::dot(gap.Normal, candidate.Up) < 0.7f)
                        break; // its side
                    const float fraction = std::max(t - std::max(Skin - gap.Distance, 0.0f) / closing, 0.0f);
                    const bool nearer = fraction < best.Fraction - 1e-5f || !best;
                    if (nearer || (fraction <= best.Fraction + 1e-5f && closing > best.Closing))
                        best = { &candidate, fraction, closing, gap.Normal, gap.Point };
                    break;
                }
            }
        }
        return best;
    }

    // Out of what it is in (or closer than the skin to), all surfaces at once: a corner is left along both.
    void Physics2DWorld::Mover::Recover()
    {
        struct Plane
        {
            glm::vec2 Normal;
            float Distance, Wanted, Push;
        };
        std::array<Plane, 32> planes;
        for (int pass = 0; pass < 4; ++pass)
        {
            size_t count = 0;
            bool closer = false;
            for (const Candidate& candidate : Candidates)
            {
                // (dynamic bodies are pushed out of the character by the world's step, not it out of them)
                if (candidate.Owner->Motion == b2_dynamicBody || IsBehind(candidate))
                    continue;
                for (const PlacedShape& shape : Shapes)
                {
                    const SeparationResult gap = Separation(candidate.Shape, shape, Offset);
                    if (gap.Distance > Skin * 4.0f || count == planes.size())
                        continue;
                    if (candidate.Shape.Info->OneWay && (gap.Distance < -candidate.OneWayTolerance || glm::dot(gap.Normal, candidate.Up) < 0.7f))
                        continue;
                    const bool tooClose = gap.Distance < Skin * 0.75f;
                    closer |= tooClose;
                    planes[count++] = { gap.Normal, gap.Distance, tooClose ? Skin : std::min(gap.Distance, Skin), 0.0f };
                }
            }
            if (!closer)
                return;
            glm::vec2 delta(0.0f);
            for (int iteration = 0; iteration < 24; ++iteration)
            {
                float change = 0.0f;
                for (size_t i = 0; i < count; ++i)
                {
                    Plane& plane = planes[i];
                    const float push = std::max(plane.Push + plane.Wanted - (plane.Distance + glm::dot(delta, plane.Normal)), 0.0f);
                    delta += plane.Normal * (push - plane.Push);
                    change += std::abs(push - plane.Push);
                    plane.Push = push;
                }
                if (change < Skin * 0.01f)
                    break;
            }
            Offset += delta;
            if (glm::length(delta) < Skin * 0.01f)
                return;
        }
    }

    bool Physics2DWorld::MoveAndSlide(entt::entity entity, float deltaTime)
    {
        NOX_PROFILE_SCOPE("Character 2D MoveAndSlide");
        Body* found = Find(entity);
        if (!found || found->Type != Body::Kind::Character || !(deltaTime > 0.0f))
            return false;
        Body& body = *found;
        PullTransform(body);
        auto& character = m_Registry.get<CharacterBody2DComponent>(entity);

        const float upm = m_UnitsPerMeter;
        const float dt = deltaTime;
        const float skin = 0.005f * upm;
        const bool grounded = character.Mode == CharacterBody2DComponent::Motion::Grounded;
        const float floorCosine = std::cos(glm::radians(std::clamp(character.MaxSlopeDegrees, 0.0f, 89.0f) + 0.5f));
        const int maxSlides = std::clamp(character.MaxSlides, 1, 32);
        const float snap = std::max(character.SnapDistance, 0.0f);
        glm::vec2 velocity = character.Velocity;
        if (!std::isfinite(velocity.x) || !std::isfinite(velocity.y))
            velocity = glm::vec2(0.0f);
        const glm::vec2 asked = velocity;
        const bool wasOnFloor = grounded && character.OnFloor;
        const bool goingUp = velocity.y > 1e-4f * upm;
        const glm::vec2 oldFloorNormal = character.FloorNormal;

        Mover& mover = *m_Mover;
        const glm::dvec2 start = body.Current.Position;
        const glm::vec2 base(start);
        mover.Skin = skin;
        mover.Offset = glm::vec2(0.0f);
        mover.Shapes.clear();
        glm::vec2 low(FLT_MAX), high(-FLT_MAX);
        const b2WorldTransform placed{ { static_cast<float>(start.x), static_cast<float>(start.y) }, b2MakeRot(static_cast<float>(body.Current.Angle)) };
        for (b2ShapeId shape : body.Shapes)
        {
            if (!b2Shape_IsValid(shape))
                continue;
            PlacedShape own = PlaceShape(shape, placed, base);
            if (!own.Info || own.Info->Trigger || own.OneSided)
                continue;
            for (int i = 0; i < own.Count; ++i)
            {
                low = glm::min(low, own.Points[i] - own.Radius);
                high = glm::max(high, own.Points[i] + own.Radius);
            }
            mover.Shapes.push_back(own);
        }
        mover.Center = mover.Shapes.empty() ? glm::vec2(0.0f) : (low + high) * 0.5f;

        // ---- the platform it stands on: how far that has moved since the last move and will in the coming step ----
        glm::vec2 carried(0.0f), platformVelocity(0.0f);
        Body* platform = nullptr;
        Affine2 platformAhead;
        if (wasOnFloor && body.Platform != entt::null)
        {
            const auto it = m_ByEntity.find(body.Platform);
            if (it != m_ByEntity.end())
                PullTransform(*it->second); // (a script may have moved it a moment ago, in this tick)
            if (it != m_ByEntity.end() && it->second->IsMoving())
            {
                platform = it->second;
                // What it does by itself: its own velocity, or (not moved by hand yet this tick) the hand's of the last tick.
                const bool movedAlready = platform->StepStart.Position != platform->Current.Position || platform->StepStart.Angle != platform->Current.Angle;
                glm::vec2 linear = ToGlm(b2Body_GetLinearVelocity(platform->Handle));
                float angular = b2Body_GetAngularVelocity(platform->Handle);
                if (platform->Motion == b2_dynamicBody)
                {
                    // (its centre of mass's: at its origin)
                    const glm::vec2 arm = -ToGlm(b2Body_GetWorldVector(platform->Handle, b2Body_GetLocalCenter(platform->Handle)));
                    linear += glm::vec2(-arm.y, arm.x) * angular;
                    if (glm::length(linear) < 0.01f * upm && std::abs(angular) < 0.01f)
                        linear = glm::vec2(0.0f), angular = 0.0f;
                }
                if (!movedAlready)
                {
                    linear += platform->HandVelocity;
                    angular += platform->HandAngular;
                }
                const float ahead = m_InFixedUpdate ? m_FixedDelta : 0.0f; // (moved once a frame it goes where the platform is)
                platformAhead = Affine2::Rotation(platform->Current.Angle + angular * ahead);
                platformAhead.T = platform->Current.Position + glm::dvec2(linear * ahead);
                carried = glm::vec2(platformAhead.Point(body.PlatformAnchor) - body.PlatformPlace);
                const glm::vec2 arm(start - platform->Current.Position);
                platformVelocity = linear + (movedAlready ? platform->HandVelocity : glm::vec2(0.0f)) +
                                   glm::vec2(-arm.y, arm.x) * (angular + (movedAlready ? platform->HandAngular : 0.0f));
                if (glm::length(carried) > 2.0f * upm) // (the platform was put somewhere else)
                {
                    carried = glm::vec2(0.0f);
                    platformAhead = Affine2::Rotation(platform->Current.Angle);
                    platformAhead.T = platform->Current.Position;
                }
            }
        }

        const float reach = glm::length(velocity) * dt + glm::length(carried) + (grounded ? snap : 0.0f) + skin * 8.0f;
        GatherCandidates(body, base, { ToB2(low - reach), ToB2(high + reach) }, mover.Candidates);
        for (Candidate& candidate : mover.Candidates)
        {
            // A one-way platform coming up may have passed the feet by its last step.
            const glm::vec2 speed = ToGlm(b2Body_GetLinearVelocity(candidate.Owner->Handle)) + candidate.Owner->HandVelocity;
            candidate.OneWayTolerance = skin * 1.5f + std::max(glm::dot(speed, candidate.Up), 0.0f) * m_FixedDelta * 1.5f;
        }
        if (platform)
        {
            // The character goes along to where its platform will be after the coming step: its floor is there too, however fast it is.
            Affine2 now = Affine2::Rotation(platform->Current.Angle);
            now.T = platform->Current.Position;
            for (Candidate& candidate : mover.Candidates)
            {
                if (candidate.Owner != platform)
                    continue;
                for (int i = 0; i < candidate.Shape.Count; ++i)
                    candidate.Shape.Points[i] = glm::vec2(platformAhead.Point(now.InversePoint(glm::dvec2(candidate.Shape.Points[i] + base))) - glm::dvec2(base));
                candidate.Shape.Front = glm::vec2(platformAhead.Vector(glm::dvec2(now.InversePoint(glm::dvec2(candidate.Shape.Front) + now.T))));
                candidate.Up = glm::vec2(platformAhead.Vector(glm::dvec2(now.InversePoint(glm::dvec2(candidate.Up) + now.T))));
            }
        }

        body.Slides.clear();
        body.Slid = true;
        character.OnFloor = character.OnWall = character.OnCeiling = false;
        character.FloorNormal = glm::vec2(0.0f, 1.0f);
        character.WallNormal = glm::vec2(0.0f);
        const Candidate* floor = nullptr;
        glm::vec2 floorNormal(0.0f, 1.0f);

        auto record = [&](const Mover::Hit& hit, const glm::vec2& speed)
        {
            const float closing = std::max(-glm::dot(speed - ToGlm(b2Body_GetLinearVelocity(hit.Other->Owner->Handle)), hit.Normal), 0.0f);
            body.Slides.push_back({ hit.Other->Owner->ID, hit.Point + base, hit.Normal, closing });
            const ShapeInfo* info = hit.Other->Shape.Info;
            body.NewTouches.push_back({ { info->Owner->Entity, info->Owner->ID }, body.Slides.back() });
        };
        auto step = [&](const glm::vec2& motion, const Body* exclude)
        {
            const Mover::Hit hit = mover.Cast(motion, exclude);
            mover.Offset += motion * hit.Fraction;
            return hit;
        };
        // Newtons for the time of the move, never faster than the character comes. Returns the speed the body has now away from it.
        auto push = [&](const Mover::Hit& hit, const glm::vec2& speed) -> float
        {
            const Body* other = hit.Other->Owner;
            if (other->Motion != b2_dynamicBody || !character.PushBodies)
                return 0.0f;
            const glm::vec2 away = -hit.Normal;
            const float mine = glm::dot(speed, away);
            const float its = glm::dot(ToGlm(b2Body_GetLinearVelocity(other->Handle)), away);
            const float mass = b2Body_GetMass(other->Handle);
            const float impulse = std::min(character.PushForce * upm * dt, mass * (mine - its));
            if (impulse > 0.0f)
                b2Body_ApplyLinearImpulseToCenter(other->Handle, ToB2(away * impulse), true);
            return std::clamp(glm::dot(ToGlm(b2Body_GetLinearVelocity(other->Handle)), away), 0.0f, std::max(mine, 0.0f));
        };

        // Carried first: the platform has come up under it already or will, which is no wall to be pushed out of.
        if (glm::length(carried) > 0.0f)
        {
            glm::vec2 motion = carried;
            for (int i = 0; i < 2; ++i)
            {
                const Mover::Hit hit = step(motion, platform);
                if (!hit)
                    break;
                record(hit, platformVelocity);
                motion = Slide(motion * (1.0f - hit.Fraction), hit.Normal);
            }
        }

        mover.Recover();

        std::array<glm::vec2, 33> normals; // the surfaces of this move so far
        int normalCount = 0;
        auto intoCorner = [&](const glm::vec2& motion)
        {
            for (int i = 0; i < normalCount - 1; ++i)
                if (glm::dot(motion, normals[i]) < -1e-3f * glm::length(motion))
                    return true;
            return false;
        };

        if (grounded)
        {
            auto landOn = [&](const Mover::Hit& hit)
            {
                floor = hit.Other;
                floorNormal = hit.Normal;
                character.OnFloor = true;
            };
            // Through the air (or up a jump).
            auto fly = [&](glm::vec2 motion)
            {
                const glm::vec2 wanted = motion;
                normalCount = 0;
                for (int i = 0; i < maxSlides; ++i)
                {
                    const Mover::Hit hit = step(motion, nullptr);
                    if (!hit)
                        break;
                    record(hit, velocity);
                    normals[normalCount++] = hit.Normal;
                    glm::vec2 left = motion * (1.0f - hit.Fraction);
                    switch (Classify(hit.Normal, floorCosine))
                    {
                        case Surface::Floor:
                            if (goingUp)
                            {
                                left = Slide(left, hit.Normal);
                                velocity = Slide(velocity, hit.Normal);
                            }
                            else
                            {
                                // Landed: what goes on is the sideways part; falling straight down onto a slope stays where it lands.
                                landOn(hit);
                                left = glm::vec2(hit.Normal.y, -hit.Normal.x) * left.x;
                            }
                            break;
                        case Surface::Ceiling:
                            character.OnCeiling = true;
                            left = Slide(left, hit.Normal);
                            if (glm::dot(velocity, hit.Normal) < 0.0f)
                                velocity = Slide(velocity, hit.Normal);
                            break;
                        case Surface::Wall:
                        {
                            character.OnWall = true;
                            character.WallNormal = hit.Normal;
                            const float pushed = push(hit, velocity);
                            // Not up a slope too steep to stand on by walking into it.
                            glm::vec2 along = Slide(left, hit.Normal);
                            if (left.x * hit.Normal.x < 0.0f && hit.Normal.y > 0.0f && along.y > std::max(left.y, 0.0f))
                                along = left.y < 0.0f ? Slide({ 0.0f, left.y }, hit.Normal) : glm::vec2(0.0f, left.y);
                            left = along;
                            if (velocity.x * hit.Normal.x < 0.0f)
                            {
                                const float slid = Slide({ velocity.x, 0.0f }, hit.Normal).x;
                                velocity.x = std::abs(slid) > std::abs(velocity.x) * 1e-3f ? slid : 0.0f;
                                if (pushed > std::abs(velocity.x))
                                    velocity.x = -std::copysign(pushed, hit.Normal.x);
                            }
                            break;
                        }
                    }
                    if (glm::dot(left, wanted) <= 0.0f || intoCorner(left))
                        break;
                    motion = left;
                }
            };

            const float feel = skin * 2.0f;
            if (wasOnFloor && !goingUp)
            {
                // Along the floor, as fast on a slope as on the flat.
                glm::vec2 motion(0.0f);
                const float sideways = velocity.x * dt;
                if (oldFloorNormal.y > 0.1f)
                    motion = glm::vec2(oldFloorNormal.y, -oldFloorNormal.x) * sideways;
                else
                    motion = glm::vec2(sideways, 0.0f);
                for (int i = 0; i < maxSlides; ++i)
                {
                    const Mover::Hit hit = step(motion, nullptr);
                    if (!hit)
                        break;
                    const float left = glm::length(motion) * (1.0f - hit.Fraction);
                    record(hit, velocity);
                    normals[normalCount++] = hit.Normal;
                    const Surface surface = Classify(hit.Normal, floorCosine);
                    if (surface == Surface::Floor)
                    {
                        landOn(hit);
                        motion = glm::vec2(hit.Normal.y, -hit.Normal.x) * std::copysign(left, sideways);
                        if (intoCorner(motion))
                            break;
                        continue;
                    }
                    if (surface == Surface::Ceiling)
                        character.OnCeiling = true; // (squeezed under it)
                    else
                    {
                        character.OnWall = true;
                        character.WallNormal = hit.Normal;
                    }
                    const float pushed = push(hit, velocity);
                    velocity.x = pushed > 0.0f ? std::copysign(pushed, sideways) : 0.0f;
                    break;
                }
                // Down to the floor: over the edge of a slope, down stairs, or just the gap to it.
                const glm::vec2 down(0.0f, -(std::max(snap, feel) + std::max(-velocity.y, 0.0f) * dt));
                character.OnFloor = false;
                floor = nullptr;
                const Mover::Hit hit = mover.Cast(down);
                if (hit && Classify(hit.Normal, floorCosine) == Surface::Floor)
                {
                    mover.Offset += down * hit.Fraction;
                    record(hit, velocity);
                    landOn(hit);
                }
                else
                    fly({ 0.0f, velocity.y * dt });
            }
            else
            {
                fly(velocity * dt);
                if (!floor && !goingUp)
                {
                    const Mover::Hit hit = mover.Cast({ 0.0f, -feel });
                    if (hit && Classify(hit.Normal, floorCosine) == Surface::Floor)
                    {
                        record(hit, velocity);
                        landOn(hit);
                    }
                }
            }
            if (floor)
            {
                character.FloorNormal = floorNormal;
                velocity.y = std::max(velocity.y, 0.0f);
                if (!goingUp)
                    velocity.y = 0.0f;
            }
            else if (platform)
                velocity += glm::vec2(platformVelocity.x, std::max(platformVelocity.y, 0.0f)); // the platform's swing goes with a jump
        }
        else
        {
            glm::vec2 motion = velocity * dt;
            const glm::vec2 wanted = motion;
            for (int i = 0; i < maxSlides; ++i)
            {
                const Mover::Hit hit = step(motion, nullptr);
                if (!hit)
                    break;
                record(hit, velocity);
                normals[normalCount++] = hit.Normal;
                character.OnWall = true;
                character.WallNormal = hit.Normal;
                const float pushed = push(hit, velocity);
                const glm::vec2 left = motion * (1.0f - hit.Fraction);
                const float length = glm::length(motion);
                const bool headOn = i == 0 && -glm::dot(motion, hit.Normal) > length * 0.9659f; // (within 15 degrees: no creeping sideways)
                if (glm::dot(velocity, hit.Normal) < 0.0f)
                    velocity = (headOn ? glm::vec2(0.0f) : Slide(velocity, hit.Normal)) - hit.Normal * pushed;
                motion = Slide(left, hit.Normal);
                if (headOn || glm::dot(motion, wanted) <= 0.0f)
                    break;
                if (intoCorner(motion))
                {
                    velocity = glm::vec2(0.0f);
                    break;
                }
            }
        }
        character.Velocity = velocity;

        // A body it pushes runs ahead by a part of a tick's way now and then: as long as the character follows, that is one touch.
        for (const Body::Touch& touch : body.Touching)
        {
            const auto same = [&](const auto& entry) { return entry.first.Entity == touch.Entity; };
            if (std::ranges::any_of(body.NewTouches, same))
                continue;
            for (const Candidate& candidate : mover.Candidates)
            {
                if (candidate.Shape.Info->Owner->Entity != touch.Entity || candidate.Owner->Motion != b2_dynamicBody)
                    continue;
                const bool follows = std::ranges::any_of(mover.Shapes, [&](const PlacedShape& shape)
                {
                    const SeparationResult gap = Separation(candidate.Shape, shape, mover.Offset);
                    return gap.Distance <= glm::length(asked) * dt + skin * 2.0f && glm::dot(asked, gap.Normal) < 0.0f;
                });
                if (follows)
                {
                    body.NewTouches.push_back({ touch, {} }); // (known already: no enter, so no point is needed)
                    break;
                }
            }
        }

        // ---- done: where it is now ----
        body.Current.Position = start + glm::dvec2(mover.Offset);
        if (!m_InFixedUpdate)
        {
            // Moved once a frame: drawn where it is.
            body.Previous = body.Current;
            body.Shown = body.Current;
        }
        if (mover.Offset != glm::vec2(0.0f))
        {
            b2Body_SetTransform(body.Handle, { static_cast<float>(body.Current.Position.x), static_cast<float>(body.Current.Position.y) },
                                b2MakeRot(static_cast<float>(body.Current.Angle)));
            WritePose(body, body.Current, true);
        }

        body.Platform = entt::null;
        body.PlatformVelocity = glm::vec2(0.0f);
        if (floor && floor->Owner->IsMoving())
        {
            const Body& under = *floor->Owner;
            body.Platform = under.Entity;
            // Measured where the platform will be after the coming step, as the character already is.
            const bool same = platform == &under;
            glm::vec2 linear = ToGlm(b2Body_GetLinearVelocity(under.Handle));
            float angular = b2Body_GetAngularVelocity(under.Handle);
            if (under.Motion == b2_dynamicBody)
            {
                const glm::vec2 arm = -ToGlm(b2Body_GetWorldVector(under.Handle, b2Body_GetLocalCenter(under.Handle)));
                linear += glm::vec2(-arm.y, arm.x) * angular;
                if (glm::length(linear) < 0.01f * upm && std::abs(angular) < 0.01f)
                    linear = glm::vec2(0.0f), angular = 0.0f;
            }
            if (under.StepStart.Position == under.Current.Position && under.StepStart.Angle == under.Current.Angle)
            {
                linear += under.HandVelocity;
                angular += under.HandAngular;
            }
            const float ahead = same && m_InFixedUpdate ? m_FixedDelta : 0.0f; // (just landed: not carried yet)
            Affine2 pose = Affine2::Rotation(under.Current.Angle + angular * ahead);
            pose.T = under.Current.Position + glm::dvec2(linear * ahead);
            body.PlatformAnchor = pose.InversePoint(body.Current.Position);
            body.PlatformPlace = body.Current.Position;
            body.PlatformVelocity = same ? platformVelocity : linear;
        }
        return !body.Slides.empty();
    }

    std::span<const Physics2DWorld::SlideCollision> Physics2DWorld::GetSlideCollisions(entt::entity entity)
    {
        const auto it = m_ByEntity.find(entity);
        return it != m_ByEntity.end() ? std::span<const SlideCollision>(it->second->Slides) : std::span<const SlideCollision>();
    }

    glm::vec2 Physics2DWorld::GetPlatformVelocity(entt::entity entity)
    {
        const auto it = m_ByEntity.find(entity);
        return it != m_ByEntity.end() ? it->second->PlatformVelocity : glm::vec2(0.0f);
    }
}

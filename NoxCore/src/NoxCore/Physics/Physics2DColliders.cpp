// The 2D physics' geometry: colliders as convex shapes and chains in their body's space, their outlines, and the distance between two
// shapes.
#include "Physics2DInternal.h"

#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/Spline/SplineMeshBuilder.h"
#include "NoxCore/Tilemap/PolygonDecompose.h"

#include <algorithm>
#include <cfloat>
#include <utility>

namespace Nox::Physics2DDetail
{
    Affine2 LocalAffine(const TransformComponent& transform)
    {
        const glm::dvec2 position(transform.Translation.x, transform.Translation.y);
        if (transform.Rotation.x == 0.0f && transform.Rotation.y == 0.0f)
        {
            const double c = std::cos(static_cast<double>(transform.Rotation.z)), s = std::sin(static_cast<double>(transform.Rotation.z));
            return { glm::dvec2(c, s) * static_cast<double>(transform.Scale.x), glm::dvec2(-s, c) * static_cast<double>(transform.Scale.y), position };
        }
        const glm::dmat4 matrix = transform.GetTransform();
        return { glm::dvec2(matrix[0]), glm::dvec2(matrix[1]), position };
    }

    entt::entity ParentOf(Scene& scene, entt::registry& registry, entt::entity entity)
    {
        const auto* relationship = registry.try_get<RelationshipComponent>(entity);
        if (!relationship || relationship->Parent == 0)
            return entt::null;
        const Entity parent = scene.GetEntityByUUID(relationship->Parent);
        return parent ? static_cast<entt::entity>(parent) : entt::entity{ entt::null };
    }

    Affine2 WorldAffine(Scene& scene, entt::registry& registry, entt::entity entity)
    {
        Affine2 world;
        if (const auto* transform = registry.try_get<TransformComponent>(entity))
            world = LocalAffine(*transform);
        for (entt::entity up = ParentOf(scene, registry, entity); up != entt::null; up = ParentOf(scene, registry, up))
        {
            if (const auto* transform = registry.try_get<TransformComponent>(up))
                world = LocalAffine(*transform) * world;
        }
        return world;
    }

    ParentSpace SpaceAbove(Scene& scene, entt::registry& registry, entt::entity entity)
    {
        ParentSpace space;
        for (entt::entity up = ParentOf(scene, registry, entity); up != entt::null; up = ParentOf(scene, registry, up))
        {
            ++space.Depth;
            const auto* transform = registry.try_get<TransformComponent>(up);
            if (!transform)
                continue;
            const double sign = transform->Scale.x * transform->Scale.y < 0.0f ? -1.0 : 1.0;
            space.Affine = LocalAffine(*transform) * space.Affine;
            space.Angle = static_cast<double>(transform->Rotation.z) + sign * space.Angle;
            space.Sign *= sign;
        }
        return space;
    }

    bool HasCollider2D(const entt::registry& registry, entt::entity entity)
    {
        return registry.any_of<BoxCollider2DComponent, CircleCollider2DComponent, CapsuleCollider2DComponent, PolygonCollider2DComponent, SplineCollider2DComponent>(entity);
    }

    namespace
    {
        const SplineComponent* SplineOf(Scene& scene, entt::registry& registry, entt::entity entity, const SplineCollider2DComponent& collider)
        {
            entt::entity owner = entity;
            if (collider.SplineEntity != 0)
            {
                const Entity found = scene.GetEntityByUUID(collider.SplineEntity);
                owner = found ? static_cast<entt::entity>(found) : entt::entity{ entt::null };
            }
            else if (!registry.all_of<SplineComponent>(entity))
                owner = ParentOf(scene, registry, entity);
            return owner != entt::null ? registry.try_get<SplineComponent>(owner) : nullptr;
        }

        template<typename T>
        uint64_t HashSurface(uint64_t hash, const T& collider)
        {
            hash = Mix(Mix(Mix(hash, collider.Density), collider.Friction), collider.Restitution);
            return Mix(hash, static_cast<uint64_t>(collider.IsSensor));
        }

        template<typename T>
        void FillSurface(ColliderShape& shape, const T& collider)
        {
            shape.Trigger = collider.IsSensor;
            shape.Density = collider.Density;
            shape.Friction = collider.Friction;
            shape.Restitution = collider.Restitution;
            if constexpr (requires { collider.RollingResistance; })
            {
                shape.RestitutionThreshold = collider.RestitutionThreshold;
                shape.RollingResistance = collider.RollingResistance;
                shape.TangentSpeed = collider.TangentSpeed;
            }
        }

        glm::vec2 UpOf(const Affine2& toBody)
        {
            const glm::dvec2 up = toBody.Vector({ 0.0, 1.0 });
            const double length = glm::length(up);
            return length > 1e-9 ? glm::vec2(up / length) : glm::vec2(0.0f, 1.0f);
        }

        void EnsureCounterClockwise(std::vector<glm::vec2>& points)
        {
            float area = 0.0f;
            for (size_t i = 0; i < points.size(); ++i)
            {
                const glm::vec2 a = points[i] - points[0], b = points[(i + 1) % points.size()] - points[0];
                area += a.x * b.y - a.y * b.x;
            }
            if (area < 0.0f)
                std::reverse(points.begin(), points.end());
        }

        // Points closer than Box2D's tolerance are one.
        std::vector<glm::vec2> WithoutRepeats(const std::vector<glm::vec2>& points, float distance, bool loop)
        {
            std::vector<glm::vec2> kept;
            for (const glm::vec2& point : points)
                if (kept.empty() || glm::length(point - kept.back()) > distance)
                    kept.push_back(point);
            while (loop && kept.size() > 1 && glm::length(kept.front() - kept.back()) <= distance)
                kept.pop_back();
            return kept;
        }
    }

    uint64_t HashColliders(Scene& scene, entt::registry& registry, entt::entity entity)
    {
        uint64_t hash = 17;
        if (const auto* box = registry.try_get<BoxCollider2DComponent>(entity))
        {
            hash = HashSurface(Mix(Mix(Mix(hash, uint64_t(1)), box->Offset), box->Size), *box);
            hash = Mix(Mix(Mix(Mix(hash, box->RestitutionThreshold), box->RollingResistance), box->TangentSpeed), static_cast<uint64_t>(box->OneWay));
        }
        if (const auto* circle = registry.try_get<CircleCollider2DComponent>(entity))
        {
            hash = HashSurface(Mix(Mix(Mix(hash, uint64_t(2)), circle->Offset), circle->Radius), *circle);
            hash = Mix(Mix(Mix(hash, circle->RestitutionThreshold), circle->RollingResistance), circle->TangentSpeed);
        }
        if (const auto* capsule = registry.try_get<CapsuleCollider2DComponent>(entity))
        {
            hash = HashSurface(Mix(Mix(Mix(Mix(hash, uint64_t(3)), capsule->Offset), capsule->Radius), capsule->Height), *capsule);
            hash = Mix(hash, static_cast<uint64_t>(capsule->Horizontal));
        }
        if (const auto* polygon = registry.try_get<PolygonCollider2DComponent>(entity))
        {
            hash = HashSurface(Mix(hash, uint64_t(4)), *polygon);
            hash = Mix(hash, static_cast<uint64_t>(polygon->Chain) | static_cast<uint64_t>(polygon->OneWay) << 1);
            for (const glm::vec2& point : polygon->Points)
                hash = Mix(hash, point);
        }
        if (const auto* spline = registry.try_get<SplineCollider2DComponent>(entity))
        {
            hash = Mix(Mix(Mix(Mix(hash, uint64_t(5)), static_cast<uint64_t>(spline->SplineEntity)), spline->MaxError), spline->MaxSegmentLength);
            hash = Mix(Mix(Mix(Mix(hash, spline->Friction), spline->Restitution), spline->RollingResistance), spline->TangentSpeed);
            hash = Mix(hash, static_cast<uint64_t>(spline->IsLoop));
            if (const SplineComponent* curve = SplineOf(scene, registry, entity, *spline))
                hash = Mix(Mix(hash, curve->Curve.GetVersion()), static_cast<uint64_t>(curve->ClosedLoop));
        }
        return hash;
    }

    void BuildColliderShapes(Scene& scene, entt::registry& registry, entt::entity entity, const Affine2& toBody, float slop, std::vector<ColliderShape>& out)
    {
        const float smallest = slop * 1.5f;
        const double scaleX = glm::length(toBody.X), scaleY = glm::length(toBody.Y);

        if (const auto* box = registry.try_get<BoxCollider2DComponent>(entity))
        {
            // The corners through the whole transform: a box turned under a stretched parent is the parallelogram it looks like.
            const double hx = std::max(static_cast<double>(std::abs(box->Size.x)), smallest / std::max(scaleX, 1e-6));
            const double hy = std::max(static_cast<double>(std::abs(box->Size.y)), smallest / std::max(scaleY, 1e-6));
            const glm::dvec2 centre(box->Offset);
            ColliderShape shape;
            for (const glm::dvec2& corner : { glm::dvec2(-hx, -hy), glm::dvec2(hx, -hy), glm::dvec2(hx, hy), glm::dvec2(-hx, hy) })
                shape.Points.emplace_back(toBody.Point(centre + corner));
            EnsureCounterClockwise(shape.Points);
            FillSurface(shape, *box);
            shape.OneWay = box->OneWay && !box->IsSensor;
            shape.Up = UpOf(toBody);
            out.push_back(std::move(shape));
        }
        if (const auto* circle = registry.try_get<CircleCollider2DComponent>(entity))
        {
            // A circle stays a circle: the larger of the two scales (a non-uniform scale cannot squash it).
            ColliderShape shape;
            shape.Type = ColliderShape::Kind::Circle;
            shape.Points.emplace_back(toBody.Point(glm::dvec2(circle->Offset)));
            shape.Radius = std::max(static_cast<float>(std::abs(circle->Radius) * std::max(scaleX, scaleY)), smallest);
            FillSurface(shape, *circle);
            out.push_back(std::move(shape));
        }
        if (const auto* capsule = registry.try_get<CapsuleCollider2DComponent>(entity))
        {
            const glm::dvec2 along = capsule->Horizontal ? glm::dvec2(1.0, 0.0) : glm::dvec2(0.0, 1.0);
            const double across = capsule->Horizontal ? scaleY : scaleX;
            const double alongScale = std::max(capsule->Horizontal ? scaleX : scaleY, 1e-6);
            ColliderShape shape;
            shape.Radius = std::max(static_cast<float>(std::abs(capsule->Radius) * across), smallest);
            const double half = std::max(std::abs(static_cast<double>(capsule->Height)) * 0.5 - shape.Radius / alongScale, 0.0); // the core's, in its own space
            const glm::dvec2 centre(capsule->Offset);
            if (half * alongScale * 2.0 > smallest)
            {
                shape.Type = ColliderShape::Kind::Capsule;
                shape.Points = { glm::vec2(toBody.Point(centre - along * half)), glm::vec2(toBody.Point(centre + along * half)) };
            }
            else
            {
                shape.Type = ColliderShape::Kind::Circle;
                shape.Points = { glm::vec2(toBody.Point(centre)) };
            }
            FillSurface(shape, *capsule);
            out.push_back(std::move(shape));
        }
        if (const auto* polygon = registry.try_get<PolygonCollider2DComponent>(entity))
        {
            std::vector<glm::vec2> points;
            points.reserve(polygon->Points.size());
            for (const glm::vec2& point : polygon->Points)
                points.emplace_back(toBody.Point(glm::dvec2(point)));
            points = WithoutRepeats(points, slop * 1.1f, !polygon->Chain);
            ColliderShape shape;
            FillSurface(shape, *polygon);
            shape.OneWay = polygon->OneWay && !polygon->IsSensor;
            shape.Up = UpOf(toBody);
            if (polygon->Chain)
            {
                if (points.size() >= 2)
                {
                    shape.Type = ColliderShape::Kind::Chain;
                    shape.Ghost1 = points[0] * 2.0f - points[1];
                    shape.Ghost2 = points.back() * 2.0f - points[points.size() - 2];
                    shape.Points = std::move(points);
                    out.push_back(std::move(shape));
                }
            }
            else
            {
                for (std::vector<glm::vec2>& piece : DecomposeConvex(points))
                {
                    shape.Points = std::move(piece);
                    out.push_back(shape);
                }
            }
        }
        if (const auto* collider = registry.try_get<SplineCollider2DComponent>(entity))
        {
            if (const SplineComponent* spline = SplineOf(scene, registry, entity, *collider))
            {
                SplineCurve curve = spline->Curve;
                curve.SetDimension(spline->Dimension);
                curve.SetUpMode(spline->UpMode);
                curve.SetClosed(spline->ClosedLoop);
                ColliderShape shape;
                shape.Type = ColliderShape::Kind::Chain;
                shape.Loop = collider->IsLoop || curve.IsClosed();
                shape.TwoSided = !shape.Loop;
                shape.Points = SplineMeshBuilder::BuildCollider2DPoints(curve, collider->MaxError, collider->MaxSegmentLength, glm::vec2(1.0f), shape.Loop, &shape.Ghost1, &shape.Ghost2);
                for (glm::vec2& point : shape.Points)
                    point = glm::vec2(toBody.Point(glm::dvec2(point)));
                shape.Ghost1 = glm::vec2(toBody.Point(glm::dvec2(shape.Ghost1)));
                shape.Ghost2 = glm::vec2(toBody.Point(glm::dvec2(shape.Ghost2)));
                if (toBody.Determinant() < 0.0) // mirrored: the solid side stays the outside
                {
                    std::reverse(shape.Points.begin(), shape.Points.end());
                    std::swap(shape.Ghost1, shape.Ghost2);
                }
                shape.Points = WithoutRepeats(shape.Points, slop * 1.1f, shape.Loop);
                shape.Friction = collider->Friction;
                shape.Restitution = collider->Restitution;
                shape.RollingResistance = collider->RollingResistance;
                shape.TangentSpeed = collider->TangentSpeed;
                if (shape.Points.size() >= (shape.Loop ? 3u : 2u))
                    out.push_back(std::move(shape));
            }
        }
    }

    PlacedShape PlaceShape(b2ShapeId shape, const b2WorldTransform& transform, const glm::vec2& base)
    {
        PlacedShape placed;
        placed.Info = static_cast<Physics2DWorld::ShapeInfo*>(b2Shape_GetUserData(shape));
        const b2Transform relative{ { transform.p.x - base.x, transform.p.y - base.y }, transform.q };
        auto add = [&](const b2Vec2& point) { placed.Points[placed.Count++] = ToGlm(b2TransformPoint(relative, point)); };
        switch (b2Shape_GetType(shape))
        {
            case b2_circleShape:
            {
                const b2Circle circle = b2Shape_GetCircle(shape);
                add(circle.center);
                placed.Radius = circle.radius;
                break;
            }
            case b2_capsuleShape:
            {
                const b2Capsule capsule = b2Shape_GetCapsule(shape);
                add(capsule.center1);
                add(capsule.center2);
                placed.Radius = capsule.radius;
                break;
            }
            case b2_segmentShape:
            {
                const b2Segment segment = b2Shape_GetSegment(shape);
                add(segment.point1);
                add(segment.point2);
                break;
            }
            case b2_chainSegmentShape:
            {
                const b2ChainSegment chain = b2Shape_GetChainSegment(shape);
                add(chain.segment.point1);
                add(chain.segment.point2);
                const glm::vec2 along = placed.Points[1] - placed.Points[0];
                placed.OneSided = true;
                placed.Front = glm::vec2(along.y, -along.x) / std::max(glm::length(along), 1e-9f);
                break;
            }
            case b2_polygonShape:
            {
                const b2Polygon polygon = b2Shape_GetPolygon(shape);
                for (int i = 0; i < polygon.count; ++i)
                    add(polygon.vertices[i]);
                placed.Radius = polygon.radius;
                break;
            }
            default: break;
        }
        return placed;
    }

    SeparationResult Separation(const PlacedShape& a, const PlacedShape& b, const glm::vec2& offsetB)
    {
        SeparationResult result;
        if (a.Count == 0 || b.Count == 0)
            return result;
        b2DistanceInput input{};
        input.proxyA.count = a.Count;
        input.proxyB.count = b.Count;
        for (int i = 0; i < a.Count; ++i)
            input.proxyA.points[i] = ToB2(a.Points[i]);
        for (int i = 0; i < b.Count; ++i)
            input.proxyB.points[i] = ToB2(b.Points[i]);
        input.transform = { ToB2(offsetB), b2Rot_identity };
        input.useRadii = false;
        b2SimplexCache cache{};
        const b2DistanceOutput distance = b2ComputeShapeDistance(&input, &cache, nullptr, 0);
        const float radii = a.Radius + b.Radius;
        if (distance.distance > 1e-5f * b2GetLengthUnitsPerMeter())
        {
            result.Distance = distance.distance - radii;
            result.Normal = ToGlm(distance.normal);
            result.Point = ToGlm(distance.pointA) + result.Normal * a.Radius;
            return result;
        }

        // The cores overlap: the way out over the nearest side of either.
        float best = -FLT_MAX;
        auto tryAxis = [&](const glm::vec2& normal, float separation)
        {
            if (separation > best)
            {
                best = separation;
                result.Normal = normal;
            }
        };
        auto sides = [&](const PlacedShape& shape, auto&& each)
        {
            if (shape.OneSided)
            {
                each(shape.Front, shape.Points[0]);
                return;
            }
            const int edges = shape.Count >= 3 ? shape.Count : (shape.Count == 2 ? 2 : 0);
            for (int i = 0; i < edges; ++i)
            {
                const glm::vec2 from = shape.Points[i], along = shape.Points[(i + 1) % shape.Count] - from;
                const float length = glm::length(along);
                if (length > 1e-9f)
                    each(glm::vec2(along.y, -along.x) / length, from); // counter-clockwise: outwards; a line: both its sides
            }
        };
        sides(a, [&](const glm::vec2& normal, const glm::vec2& from)
        {
            float separation = FLT_MAX;
            for (int i = 0; i < b.Count; ++i)
                separation = std::min(separation, glm::dot(normal, b.Points[i] + offsetB - from));
            tryAxis(normal, separation);
        });
        if (!a.OneSided)
        {
            sides(b, [&](const glm::vec2& normal, const glm::vec2& from)
            {
                float separation = FLT_MAX;
                for (int i = 0; i < a.Count; ++i)
                    separation = std::min(separation, glm::dot(normal, a.Points[i] - (from + offsetB)));
                tryAxis(-normal, separation);
            });
        }
        if (best == -FLT_MAX)
            best = 0.0f; // (two points in one place: up)
        result.Distance = best - radii;
        float deepest = FLT_MAX;
        for (int i = 0; i < b.Count; ++i)
        {
            const float depth = glm::dot(result.Normal, b.Points[i]);
            if (depth < deepest)
            {
                deepest = depth;
                result.Point = b.Points[i] + offsetB - result.Normal * b.Radius;
            }
        }
        return result;
    }
}

namespace Nox
{
    std::vector<Physics2DWorld::Outline> Physics2DWorld::CollectOutlines(Scene& scene, entt::entity entity)
    {
        using namespace Physics2DDetail;
        std::vector<Outline> outlines;
        entt::registry& registry = scene.GetRegistry();
        if (!registry.valid(entity) || !HasCollider2D(registry, entity))
            return outlines;
        const Affine2 world = WorldAffine(scene, registry, entity);
        // Around the entity's place: exact far from the origin.
        Affine2 linear = world;
        linear.T = glm::dvec2(0.0);
        std::vector<ColliderShape> shapes;
        BuildColliderShapes(scene, registry, entity, linear, 0.005f * WorldUnits::PerMeter(), shapes);
        const auto* polygon = registry.try_get<PolygonCollider2DComponent>(entity);
        bool polygonDrawn = false;
        const uint32_t polygonIndex = static_cast<uint32_t>(registry.all_of<BoxCollider2DComponent>(entity)) + static_cast<uint32_t>(registry.all_of<CircleCollider2DComponent>(entity)) +
                                      static_cast<uint32_t>(registry.all_of<CapsuleCollider2DComponent>(entity));
        for (size_t index = 0; index < shapes.size(); ++index)
        {
            const ColliderShape& shape = shapes[index];
            Outline outline;
            outline.Trigger = shape.Trigger;
            outline.OneWay = shape.OneWay;
            auto add = [&](const glm::dvec2& point) { outline.Points.push_back(point + world.T); };
            switch (shape.Type)
            {
                case ColliderShape::Kind::Circle:
                    for (int i = 0; i < 48; ++i)
                    {
                        const double angle = i * 6.283185307179586 / 48.0;
                        add(glm::dvec2(shape.Points[0]) + glm::dvec2(std::cos(angle), std::sin(angle)) * static_cast<double>(shape.Radius));
                    }
                    break;
                case ColliderShape::Kind::Capsule:
                {
                    const glm::dvec2 from(shape.Points[0]), to(shape.Points[1]);
                    const double axis = std::atan2(to.y - from.y, to.x - from.x);
                    for (int i = 0; i <= 48; ++i)
                    {
                        const double angle = axis - 1.5707963267948966 + i * 6.283185307179586 / 48.0;
                        add((i <= 24 ? to : from) + glm::dvec2(std::cos(angle), std::sin(angle)) * static_cast<double>(shape.Radius));
                        if (i == 24)
                            add(from + glm::dvec2(std::cos(angle), std::sin(angle)) * static_cast<double>(shape.Radius));
                    }
                    break;
                }
                case ColliderShape::Kind::Chain:
                    outline.Closed = shape.Loop;
                    for (const glm::vec2& point : shape.Points)
                        add(glm::dvec2(point));
                    break;
                case ColliderShape::Kind::Polygon:
                    if (polygon && !polygon->Chain && index >= polygonIndex)
                    {
                        // The outline as it was drawn, not the convex pieces.
                        if (std::exchange(polygonDrawn, true))
                            continue;
                        for (const glm::vec2& point : polygon->Points)
                            add(linear.Point(glm::dvec2(point)));
                        break;
                    }
                    for (const glm::vec2& point : shape.Points)
                        add(glm::dvec2(point));
                    break;
            }
            outlines.push_back(std::move(outline));
        }
        return outlines;
    }
}

// Voxel world collision in Jolt (docs/plans/Voxel_Plan_2026-11.md §7, VX4): the chunk bodies the engine makes (CreateVoxelChunkShape, the
// same function JoltPhysics3DScene::SetVoxelColliders calls) in a Jolt physics system of their own. Rays from above hit the top voxel
// with its material, falling bodies come to rest on the terrain, and a character controller set up as the engine's (CreateCharacter)
// walks over chunk seams, a change of material and a one-voxel step without catching, leaving the ground or sinking, standing on the
// material under its feet (its footsteps). Included by ToolsTest.cpp (CHECK as there).
#include "NoxCore/Physics/Jolt/JoltContactEvents.h"
#include "NoxCore/Physics/Jolt/JoltVoxelShape.h"
#include "NoxCore/Voxel/VoxelCollision.h"
#include "NoxCore/Voxel/VoxelSceneWorld.h"
#include "NoxCore/Voxel/VoxelWorld.h"

#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <chrono>
#include <map>
#include <thread>

namespace VoxelPhysicsTest
{
    // Two layers: the static world, and what moves.
    constexpr JPH::ObjectLayer Static = 0, Moving = 1;
    class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface
    {
    public:
        JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
        JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override { return JPH::BroadPhaseLayer(static_cast<JPH::uint8>(layer)); }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
        const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override { return layer == JPH::BroadPhaseLayer(0) ? "Static" : "Moving"; }
#endif
    };
    class ObjectVsBroadPhase final : public JPH::ObjectVsBroadPhaseLayerFilter
    {
    public:
        bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer broad) const override
        {
            return layer == Moving || broad == JPH::BroadPhaseLayer(Moving);
        }
    };
    class ObjectPairs final : public JPH::ObjectLayerPairFilter
    {
    public:
        bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override { return a == Moving || b == Moving; }
    };

    struct World
    {
        BroadPhaseLayers BroadPhase;
        ObjectVsBroadPhase ObjectVsBroad;
        ObjectPairs Pairs;
        JPH::PhysicsSystem System;
        std::vector<JPH::Ref<JPH::PhysicsMaterial>> Materials; // one per voxel material id
        std::map<const JPH::PhysicsMaterial*, uint32_t> IdOf;
        std::string Error;

        World()
        {
            System.Init(4096, 0, 8192, 8192, BroadPhase, ObjectVsBroad, Pairs);
        }
        // The chunk bodies as the engine makes them (world units = metres here: WorldUnits::PerMeter 1).
        size_t AddChunks(const std::vector<Nox::Voxel::VoxelCollision::Chunk>& chunks, size_t materialCount, std::span<const uint8_t> roles = {})
        {
            while (Materials.size() < materialCount)
            {
                Materials.push_back(new JPH::PhysicsMaterial());
                IdOf[Materials.back().GetPtr()] = static_cast<uint32_t>(Materials.size() - 1);
            }
            std::vector<const JPH::PhysicsMaterial*> joltOf;
            for (const auto& material : Materials)
                joltOf.push_back(material.GetPtr());
            size_t added = 0;
            JPH::BodyInterface& bodies = System.GetBodyInterface();
            for (const auto& chunk : chunks)
            {
                const Nox::JoltVoxelChunkShape shape = Nox::CreateVoxelChunkShape(chunk.Positions, chunk.Indices, chunk.Materials, joltOf, 1.0f, false, roles);
                if (!shape.Shape)
                {
                    Error = shape.Error;
                    continue;
                }
                JPH::BodyCreationSettings settings(shape.Shape, JPH::RVec3(chunk.Origin.x, chunk.Origin.y, chunk.Origin.z), JPH::Quat::sIdentity(),
                                                   JPH::EMotionType::Static, Static);
                settings.mFriction = 0.5f; // SetVoxelColliders' default
                bodies.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
                ++added;
            }
            System.OptimizeBroadPhase();
            return added;
        }
        // A sub shape's voxel material id (-1: none).
        int MaterialOf(JPH::BodyID body, const JPH::SubShapeID& subShape)
        {
            JPH::BodyLockRead lock(System.GetBodyLockInterface(), body);
            if (!lock.Succeeded())
                return -1;
            const auto found = IdOf.find(lock.GetBody().GetShape()->GetMaterial(subShape));
            return found == IdOf.end() ? -1 : static_cast<int>(found->second);
        }
    };

    void InitJolt()
    {
        if (JPH::Factory::sInstance)
            return;
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
    }
}

static void TestVoxelPhysics()
{
    using namespace Nox::Voxel;
    using namespace VoxelPhysicsTest;
    SECTION("voxel collision in Jolt (VX4)");
    InitJolt();
    JPH::TempAllocatorImpl temp(16 * 1024 * 1024);

    // 1. The generated terrain (a scene world, radius 2): rays straight down at voxel centres hit the first solid voxel from above, at its
    // top, with its material; spheres dropped on it come to rest on it.
    {
        VoxelSceneWorldDesc desc;
        desc.RegionRadius = 2;
        VoxelSceneWorld scene(desc);
        while (!scene.IsReady())
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const VoxelWorld& voxels = *scene.World();
        const float size = desc.VoxelSize;
        const std::vector<VoxelCollision::Chunk> chunks = VoxelCollision::Build(voxels, size);
        World world;
        const auto start = std::chrono::steady_clock::now();
        const size_t bodies = world.AddChunks(chunks, scene.MaterialTable().Size());
        const double bodyMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        int32_t topChunk = INT32_MIN;
        voxels.ForEachChunk([&](const glm::ivec3& c, const VoxelChunk& data) { if (!data.IsEmpty()) topChunk = std::max(topChunk, c.y); });
        const int32_t top = (topChunk + 1) * ChunkSize;

        uint32_t rays = 0, wrongHeight = 0, wrongMaterial = 0, missed = 0;
        for (int32_t z = -2 * ChunkSize + 3; z < 2 * ChunkSize; z += 9)
            for (int32_t x = -2 * ChunkSize + 3; x < 2 * ChunkSize; x += 9)
            {
                int32_t y = top;
                while (y > top - 8 * ChunkSize && voxels.GetVoxel(glm::ivec3(x, y, z)) == Air)
                    --y;
                if (voxels.GetVoxel(glm::ivec3(x, y, z)) == Air)
                    continue;
                ++rays;
                const JPH::RRayCast ray(JPH::RVec3((x + 0.5) * size, (top + 1) * size, (z + 0.5) * size), JPH::Vec3(0.0f, -(top + 1 - y + 4) * size, 0.0f));
                JPH::RayCastResult hit;
                if (!world.System.GetNarrowPhaseQuery().CastRay(ray, hit))
                {
                    ++missed;
                    continue;
                }
                const double height = ray.GetPointOnRay(hit.mFraction).GetY();
                wrongHeight += std::abs(height - (y + 1) * static_cast<double>(size)) > 1e-3;
                wrongMaterial += world.MaterialOf(hit.mBodyID, hit.mSubShapeID2) != voxels.GetVoxel(glm::ivec3(x, y, z));
            }

        // Boxes (40 cm) dropped from 50 cm above the surface at 64 places in the region's middle (8.4 x 8.4 m).
        JPH::BodyInterface& bodyInterface = world.System.GetBodyInterface();
        JPH::RefConst<JPH::Shape> box = new JPH::BoxShape(JPH::Vec3::sReplicate(0.2f));
        std::vector<JPH::BodyID> dropped;
        for (int i = 0; i < 64; ++i)
        {
            const int32_t x = -42 + (i % 8) * 12, z = -42 + (i / 8) * 12;
            int32_t y = top;
            while (y > top - 8 * ChunkSize && voxels.GetVoxel(glm::ivec3(x, y, z)) == Air)
                --y;
            const double ground = (y + 1) * static_cast<double>(size);
            JPH::BodyCreationSettings settings(box, JPH::RVec3((x + 0.5) * size, ground + 0.5, (z + 0.5) * size), JPH::Quat::sIdentity(),
                                               JPH::EMotionType::Dynamic, Moving);
            settings.mFriction = 0.8f;
            dropped.push_back(bodyInterface.CreateAndAddBody(settings, JPH::EActivation::Activate));
        }
        // Every 6 ticks for 6 s no box's centre is inside a solid voxel (a box that fell through would be); at the end, every box
        // still over the region that has stopped lies on the ground (the first solid voxel below it within a metre of its centre).
        JPH::JobSystemSingleThreaded jobs(JPH::cMaxPhysicsJobs);
        const double edge = 2.0 * ChunkSize * size; // the region's sides are open cliffs: a box that slid off falls away
        auto overRegion = [edge](const JPH::RVec3& p) { return std::abs(p.GetX()) < edge - 0.3 && std::abs(p.GetZ()) < edge - 0.3; };
        auto voxelAt = [&](const JPH::RVec3& p) {
            return glm::ivec3(static_cast<int>(std::floor(p.GetX() / size)), static_cast<int>(std::floor(p.GetY() / size)), static_cast<int>(std::floor(p.GetZ() / size)));
        };
        uint32_t inside = 0, floating = 0, leftWorld = 0, moving = 0;
        for (int step = 1; step <= 360; ++step)
        {
            world.System.Update(1.0f / 60.0f, 1, &temp, &jobs);
            if (step % 6 == 0)
                for (const JPH::BodyID body : dropped)
                {
                    const JPH::RVec3 p = bodyInterface.GetCenterOfMassPosition(body);
                    inside += overRegion(p) && voxels.GetVoxel(voxelAt(p)) != Air;
                }
        }
        for (const JPH::BodyID body : dropped)
        {
            const JPH::RVec3 p = bodyInterface.GetCenterOfMassPosition(body);
            if (!overRegion(p))
            {
                ++leftWorld;
                continue;
            }
            if (bodyInterface.GetLinearVelocity(body).Length() > 0.3f)
            {
                ++moving;
                continue;
            }
            glm::ivec3 v = voxelAt(p);
            const int32_t from = v.y;
            while (v.y > from - 20 && voxels.GetVoxel(v) == Air)
                --v.y;
            floating += p.GetY() - (v.y + 1) * static_cast<double>(size) > 1.0;
        }
        CHECK(bodies == chunks.size() && world.Error.empty() && rays > 500 && missed == 0 && wrongHeight == 0 && wrongMaterial == 0 && inside == 0 && floating == 0 && 64 - leftWorld - moving >= 16,
              "terrain: {} chunk bodies made in {:.0f} ms{}; {} rays down: {} missed, {} at the wrong height, {} with the wrong material; 64 boxes "
              "dropped for 6 s: {} times a centre inside the terrain, {} stopped off the ground ({} slid off the region's open edge, {} still sliding: slopes reach 45 degrees)",
              bodies, bodyMs, world.Error.empty() ? "" : " -- " + world.Error, rays, missed, wrongHeight, wrongMaterial, inside, floating, leftWorld, moving);
    }

    // 2. A hand-made floor of 6 x 2 chunks (10 cm voxels, 4 voxels thick, top at 0.4 m): material 2 for x < 0, 3 from x = 0, and one
    // voxel higher (a 10 cm step) from x = 3.2 m. A character set up as the engine's walks at 4 m/s along +x from x = -9 m for 4.5 s: across
    // the chunk seams at -6.4 m, 0 and 6.4 m, the material change and up the step.
    {
        constexpr float size = 0.1f;
        VoxelWorldSettings settings;
        settings.VoxelSize = size;
        VoxelWorld voxels(settings);
        const int32_t stepX = 32;
        for (int32_t z = -64; z < 64; ++z)
            for (int32_t x = -192; x < 192; ++x)
            {
                const int32_t height = x >= stepX ? 5 : 4;
                for (int32_t y = 0; y < height; ++y)
                    voxels.SetVoxel(glm::ivec3(x, y, z), x < 0 ? MaterialId(2) : MaterialId(3));
            }
        const std::vector<VoxelCollision::Chunk> chunks = VoxelCollision::Build(voxels, size);
        World world;
        world.AddChunks(chunks, 4);

        // The engine's character (JoltPhysics3DScene::CreateCharacter): capsule radius 0.3 m, height 1.2 m between the caps, feet at its
        // position.
        const float radius = 0.3f, halfHeight = 0.6f;
        JPH::Ref<JPH::CharacterVirtualSettings> character = new JPH::CharacterVirtualSettings();
        character->mShape = JPH::RotatedTranslatedShapeSettings(JPH::Vec3(0.0f, halfHeight + radius, 0.0f), JPH::Quat::sIdentity(),
                                                                new JPH::CapsuleShape(halfHeight, radius)).Create().Get();
        character->mMaxSlopeAngle = glm::radians(45.0f);
        character->mMaxStrength = 100.0f;
        character->mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;
        character->mCharacterPadding = 0.02f;
        character->mPenetrationRecoverySpeed = 1.0f;
        character->mPredictiveContactDistance = 0.1f;
        character->mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -radius);
        character->mEnhancedInternalEdgeRemoval = false;
        JPH::Ref<JPH::CharacterVirtual> walker = new JPH::CharacterVirtual(character, JPH::RVec3(-9.0, 0.45, 0.05), JPH::Quat::sIdentity(), 0, &world.System);

        const JPH::Vec3 gravity(0.0f, -9.81f, 0.0f);
        const float dt = 1.0f / 60.0f, speed = 4.0f;
        JPH::CharacterVirtual::ExtendedUpdateSettings update;
        const auto broadFilter = world.System.GetDefaultBroadPhaseLayerFilter(Moving);
        const auto layerFilter = world.System.GetDefaultLayerFilter(Moving);
        uint32_t ticks = 0, airborne = 0, wrongFloorHeight = 0, wrongSurface = 0, stalled = 0;
        double previousX = walker->GetPosition().GetX(), worstHeight = 0.0;
        bool landed = false;
        for (; ticks < 270; ++ticks)
        {
            const JPH::Vec3 vertical(0.0f, walker->GetLinearVelocity().GetY(), 0.0f);
            const bool onGround = walker->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
            JPH::Vec3 velocity = onGround && vertical.GetY() < 0.1f ? walker->GetGroundVelocity() : vertical;
            velocity += gravity * dt + JPH::Vec3(speed, 0.0f, 0.0f);
            walker->SetLinearVelocity(velocity);
            walker->ExtendedUpdate(dt, gravity, update, broadFilter, layerFilter, {}, {}, temp);

            const JPH::RVec3 p = walker->GetPosition();
            const bool grounded = walker->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
            landed = landed || grounded;
            if (!landed)
                continue;
            airborne += !grounded;
            stalled += p.GetX() - previousX < speed * dt * 0.5;
            previousX = p.GetX();
            // Its feet on the floor under it (the step: either height within a capsule radius of its edge).
            const double floor = p.GetX() >= stepX * size ? 0.5 : 0.4;
            const double offset = p.GetY() - floor;
            const bool nearStep = std::abs(p.GetX() - stepX * size) < radius + 0.05;
            if (!nearStep)
            {
                worstHeight = std::max(worstHeight, std::abs(offset));
                wrongFloorHeight += std::abs(offset) > 0.03;
                const int material = grounded ? world.MaterialOf(walker->GetGroundBodyID(), walker->GetGroundSubShapeID()) : -1;
                wrongSurface += material != (p.GetX() < 0.0 ? 2 : 3);
            }
        }
        const double travelled = walker->GetPosition().GetX() + 9.0;
        CHECK(world.Error.empty() && chunks.size() == 12 && airborne == 0 && stalled == 0 && wrongFloorHeight == 0 && wrongSurface == 0 &&
                  travelled > speed * ticks * dt * 0.97 && walker->GetPosition().GetY() > 0.49,
              "character over {} chunk bodies: {:.2f} m of {:.2f} m in {} ticks, ends at {:.2f} m (up the step: 0.5 m); off the ground {} ticks, stalled {}, "
              "feet off the floor by more than 3 cm {} (worst {:.3f} m), standing on the wrong material {}",
              chunks.size(), travelled, speed * ticks * dt, ticks, walker->GetPosition().GetY(), airborne, stalled, wrongFloorHeight, worstHeight,
              wrongSurface);
    }

    // 3. More than 32 materials in one chunk (a stamped model's palette): split into mesh shapes of 32 under one compound -- a ray onto
    // each of 40 one-voxel stripes reports that stripe's material.
    {
        constexpr float size = 0.1f;
        VoxelWorldSettings settings;
        settings.VoxelSize = size;
        VoxelWorld voxels(settings);
        for (int32_t x = 0; x < 40; ++x)
            for (int32_t z = 0; z < 8; ++z)
                voxels.SetVoxel(glm::ivec3(x, 0, z), static_cast<MaterialId>(1 + x));
        const std::vector<VoxelCollision::Chunk> chunks = VoxelCollision::Build(voxels, size);
        World world;
        const size_t bodies = world.AddChunks(chunks, 41);
        uint32_t right = 0;
        for (int32_t x = 0; x < 40; ++x)
        {
            const JPH::RRayCast ray(JPH::RVec3((x + 0.5) * size, 1.0, 0.45), JPH::Vec3(0.0f, -2.0f, 0.0f));
            JPH::RayCastResult hit;
            right += world.System.GetNarrowPhaseQuery().CastRay(ray, hit) && world.MaterialOf(hit.mBodyID, hit.mSubShapeID2) == 1 + x;
        }
        CHECK(bodies == 1 && world.Error.empty() && right == 40, "40 materials in one chunk ({} body{}): {} of 40 stripes report their material",
              bodies, world.Error.empty() ? "" : " -- " + world.Error, right);
    }

    // 4. Leaves: a fallen piece (JoltContactEvents::SetThroughLeaves) goes through a crown and lands on the ground under a bush of leaves,
    // another body stays on the crown; both are the same box. With the leaves' own shapes (passed over whole) and without (contact by contact).
    for (const bool ownShapes : { true, false })
    {
        constexpr float size = 0.1f;
        VoxelWorld voxels(VoxelWorldSettings{});
        const std::vector<uint8_t> roles{ 0, 0, VoxelWorld::Leaf, VoxelWorld::Trunk };
        voxels.SetLeaves(std::make_shared<std::vector<uint8_t>>(roles));
        for (int32_t z = 0; z < 40; ++z)
            for (int32_t x = 0; x < 40; ++x)
            {
                for (int32_t y = 0; y < 4; ++y)
                    voxels.SetVoxel({ x, y, z }, 1);
                for (int32_t y = 4; y < 7; ++y)
                    voxels.SetVoxel({ x, y, z }, 2); // (leaves lying on the ground: its faces under them must be there)
                for (int32_t y = 20; y < 24; ++y)
                    voxels.SetVoxel({ x, y, z }, 2);
                if (z >= 28 && z < 36)
                    for (int32_t y = 12; y < 14; ++y)
                        voxels.SetVoxel({ x, y, z }, 3); // (a branch across, lower than the crown)
            }
        const std::vector<VoxelCollision::Chunk> chunks = VoxelCollision::Build(voxels, size);
        Nox::JoltContactEvents events(nullptr); // (before the world: its system keeps a pointer to it)
        World world;
        world.AddChunks(chunks, 4, ownShapes ? std::span<const uint8_t>(roles) : std::span<const uint8_t>());
        world.System.SetContactListener(&events);
        world.System.SetSimShapeFilter(&events);
        events.SetLeaves(0, { world.Materials[2].GetPtr() }, { world.Materials[3].GetPtr() }); // (the chunk bodies' user data is 0 here)
        JPH::BodyInterface& bodies = world.System.GetBodyInterface();
        auto drop = [&](float x, float z = 1.5f, const JPH::PhysicsMaterial* material = nullptr)
        {
            JPH::BodyCreationSettings settings(new JPH::BoxShape(JPH::Vec3(0.4f, 0.3f, 0.4f), JPH::cDefaultConvexRadius, material), JPH::RVec3(x, 3.2, z), JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic, Moving);
            settings.mUserData = 7;
            return bodies.CreateAndAddBody(settings, JPH::EActivation::Activate);
        };
        const JPH::BodyID piece = drop(1.0f), other = drop(3.0f);
        const JPH::BodyID wood = drop(1.0f, 3.2f), crown = drop(3.0f, 3.2f, Nox::JoltContactEvents::PieceLeaves()); // (over the branch)
        for (const JPH::BodyID through : { piece, wood, crown })
            events.SetThroughLeaves(through, true);
        JPH::JobSystemSingleThreaded jobs(JPH::cMaxPhysicsJobs);
        for (int tick = 0; tick < 240; ++tick)
            world.System.Update(1.0f / 60.0f, 1, &temp, &jobs);
        const double pieceY = bodies.GetPosition(piece).GetY(), otherY = bodies.GetPosition(other).GetY();
        const double woodY = bodies.GetPosition(wood).GetY(), crownY = bodies.GetPosition(crown).GetY();
        JPH::RayCastResult top, trunk;
        const bool reported = world.System.GetNarrowPhaseQuery().CastRay({ JPH::RVec3(2.0, 4.0, 1.5), JPH::Vec3(0, -4, 0) }, top) && world.MaterialOf(top.mBodyID, top.mSubShapeID2) == 2 &&
                              world.System.GetNarrowPhaseQuery().CastRay({ JPH::RVec3(2.0, 1.9, 3.2), JPH::Vec3(0, -1, 0) }, trunk) && world.MaterialOf(trunk.mBodyID, trunk.mSubShapeID2) == 3;
        CHECK(reported && std::abs(pieceY - 0.7) < 0.03 && std::abs(otherY - 2.7) < 0.03 && std::abs(woodY - 1.7) < 0.03 && std::abs(crownY - 0.7) < 0.03 && !bodies.IsActive(piece),
              "leaves ({}): a fallen piece goes through them to the ground ({:.2f} m, 0.70), another body lies on the crown ({:.2f} m, 2.70); a piece's wood lies on a branch ({:.2f} m, 1.70), its leaves go through that too ({:.2f} m, 0.70); it sleeps {}; rays report their materials {}",
              ownShapes ? "shapes of their own" : "contact by contact", pieceY, otherY, woodY, crownY, !bodies.IsActive(piece), reported);
    }
}

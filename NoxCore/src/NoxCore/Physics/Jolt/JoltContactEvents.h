#pragma once

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/SimShapeFilter.h>
#include <Jolt/Physics/Collision/PhysicsMaterial.h>

#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Nox
{
    // Jolt's contact listener (it takes one): hands every contact to the next listener (rolling resistance) and notes the contacts
    // that begin on bodies that report them (Unreal's Simulation Generates Hit Events, Unity's OnCollisionEnter): where, the normal,
    // and how fast the two closed in along it -- their velocities at the contact point before the solver resolved it.
    class JoltContactEvents final : public JPH::ContactListener, public JPH::SimShapeFilter
    {
    public:
        struct Contact
        {
            JPH::BodyID Body1, Body2;
            JPH::RVec3 Position;  // the contact points' middle
            JPH::Vec3 Normal;     // out of body 1, into body 2
            float ApproachSpeed;  // native units per second (>= 0)
            bool Began;           // the pair's first: they did not touch before
        };

        explicit JoltContactEvents(JPH::ContactListener* next) : m_Next(next) {}

        // Between steps (not while one runs).
        void SetReporting(JPH::BodyID body, bool report);
        // A voxel world's plants (`owner`: the user data of its chunk bodies; the Jolt materials of its leaf and trunk triangles) and the
        // bodies that go through them (fallen voxel pieces): through the leaves with all of it, through trunks with its own leaves (its
        // shapes of PieceLeaves()) -- two crowns grown into each other come apart. Between steps too.
        using MaterialSet = std::unordered_set<const JPH::PhysicsMaterial*>;
        void SetLeaves(uint64_t owner, MaterialSet leaves, MaterialSet trunks);
        static const JPH::PhysicsMaterial* PieceLeaves();
        void SetThroughLeaves(JPH::BodyID body, bool through);
        // The leaves' own shapes (VoxelLeafShape) passed over whole for those bodies, before any triangle is tested.
        bool ShouldCollide(const JPH::Body& body1, const JPH::Shape* shape1, const JPH::SubShapeID& part1, const JPH::Body& body2,
                           const JPH::Shape* shape2, const JPH::SubShapeID& part2) const override;
        void Clear();
        void Take(std::vector<Contact>& out); // the contacts begun since the last Take
        // The body is about to be destroyed: what it touches, forgotten here.
        void TakeTouching(JPH::BodyID body, std::vector<JPH::BodyID>& others);
        // The pairs that stopped touching since the last call. Jolt also drops a pair's contacts when it falls asleep: `resting` says
        // whether both bodies exist and neither is active -- such a pair still touches, until one wakes without the contact coming back.
        template<typename Resting>
        void TakeEnds(std::vector<std::pair<JPH::BodyID, JPH::BodyID>>& out, Resting resting)
        {
            out.clear();
            std::lock_guard lock(m_Mutex);
            for (auto it = m_Touching.begin(); it != m_Touching.end();)
            {
                const JPH::BodyID body1(static_cast<uint32_t>(it->first >> 32)), body2(static_cast<uint32_t>(it->first));
                if (it->second > 0 || resting(body1, body2))
                {
                    ++it;
                    continue;
                }
                out.emplace_back(body1, body2);
                it = m_Touching.erase(it);
            }
        }

        JPH::ValidateResult OnContactValidate(const JPH::Body& body1, const JPH::Body& body2, JPH::RVec3Arg baseOffset,
                                              const JPH::CollideShapeResult& result) override;
        void OnContactAdded(const JPH::Body& body1, const JPH::Body& body2, const JPH::ContactManifold& manifold,
                            JPH::ContactSettings& settings) override;
        void OnContactPersisted(const JPH::Body& body1, const JPH::Body& body2, const JPH::ContactManifold& manifold,
                                JPH::ContactSettings& settings) override;
        void OnContactRemoved(const JPH::SubShapeIDPair& pair) override;

    private:
        bool ThroughLeaves(const JPH::Body& piece, const JPH::Body& other) const;
        JPH::ContactListener* m_Next = nullptr;
        std::unordered_set<uint32_t> m_ThroughLeaves; // (as m_Reporting)
        uint64_t m_LeafOwner = 0;
        MaterialSet m_LeafMaterials, m_TrunkMaterials;
        std::unordered_set<uint32_t> m_Reporting; // BodyID::GetIndexAndSequenceNumber; read by the step's jobs, changed between steps
        std::vector<Contact> m_Contacts;          // (m_Mutex: the step's jobs add to it concurrently)
        // Touching pairs of reporting bodies: the two ids -> how many of their shapes' contacts there are (0: ended, or asleep).
        std::unordered_map<uint64_t, uint32_t> m_Touching;
        static uint64_t PairKey(JPH::BodyID body1, JPH::BodyID body2)
        {
            return (static_cast<uint64_t>(body1.GetIndexAndSequenceNumber()) << 32) | body2.GetIndexAndSequenceNumber();
        }
        std::mutex m_Mutex;
        static constexpr size_t kMaxContacts = 4096; // a pile-up cannot grow it without bound between two Takes
    };
}

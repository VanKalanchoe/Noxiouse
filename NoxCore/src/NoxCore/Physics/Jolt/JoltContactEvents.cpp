#include "NoxCore/Physics/Jolt/JoltContactEvents.h"
#include "JoltVoxelShape.h"

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/ContactListener.h>

#include <algorithm>
#include <utility>

namespace Nox
{
    void JoltContactEvents::SetReporting(JPH::BodyID body, bool report)
    {
        if (report)
            m_Reporting.insert(body.GetIndexAndSequenceNumber());
        else
            m_Reporting.erase(body.GetIndexAndSequenceNumber());
    }

    void JoltContactEvents::SetLeaves(uint64_t owner, MaterialSet leaves, MaterialSet trunks)
    {
        m_LeafOwner = owner;
        m_LeafMaterials = std::move(leaves);
        m_TrunkMaterials = std::move(trunks);
    }

    const JPH::PhysicsMaterial* JoltContactEvents::PieceLeaves()
    {
        static const JPH::RefConst<JPH::PhysicsMaterial> material = new JPH::PhysicsMaterial();
        return material.GetPtr();
    }

    void JoltContactEvents::SetThroughLeaves(JPH::BodyID body, bool through)
    {
        if (through)
            m_ThroughLeaves.insert(body.GetIndexAndSequenceNumber());
        else
            m_ThroughLeaves.erase(body.GetIndexAndSequenceNumber());
    }

    bool JoltContactEvents::ThroughLeaves(const JPH::Body& piece, const JPH::Body& other) const
    {
        return other.IsStatic() && other.GetUserData() == m_LeafOwner && m_ThroughLeaves.contains(piece.GetID().GetIndexAndSequenceNumber());
    }

    void JoltContactEvents::Clear()
    {
        m_Reporting.clear();
        m_ThroughLeaves.clear();
        m_LeafMaterials.clear();
        m_TrunkMaterials.clear();
        std::lock_guard lock(m_Mutex);
        m_Contacts.clear();
        m_Touching.clear();
    }

    void JoltContactEvents::TakeTouching(JPH::BodyID body, std::vector<JPH::BodyID>& others)
    {
        others.clear();
        std::lock_guard lock(m_Mutex);
        for (auto it = m_Touching.begin(); it != m_Touching.end();)
        {
            const JPH::BodyID body1(static_cast<uint32_t>(it->first >> 32)), body2(static_cast<uint32_t>(it->first));
            if (body1 != body && body2 != body)
            {
                ++it;
                continue;
            }
            others.push_back(body1 == body ? body2 : body1);
            it = m_Touching.erase(it);
        }
    }

    void JoltContactEvents::Take(std::vector<Contact>& out)
    {
        out.clear();
        std::lock_guard lock(m_Mutex);
        out.swap(m_Contacts);
    }

    bool JoltContactEvents::ShouldCollide(const JPH::Body& body1, const JPH::Shape* shape1, const JPH::SubShapeID&, const JPH::Body& body2,
                                          const JPH::Shape* shape2, const JPH::SubShapeID&) const
    {
        if (shape2->GetUserData() == VoxelLeafShape)
            return !ThroughLeaves(body1, body2);
        if (shape1->GetUserData() == VoxelLeafShape)
            return !ThroughLeaves(body2, body1);
        return true;
    }

    JPH::ValidateResult JoltContactEvents::OnContactValidate(const JPH::Body& body1, const JPH::Body& body2, JPH::RVec3Arg baseOffset,
                                                            const JPH::CollideShapeResult& result)
    {
        // A fallen voxel piece and a chunk with leaves: each contact on its own (accepting all of the pair would let the leaves' in too).
        if (!m_LeafMaterials.empty() && !m_ThroughLeaves.empty())
        {
            const bool first = ThroughLeaves(body1, body2);
            if (first || ThroughLeaves(body2, body1))
            {
                const JPH::PhysicsMaterial* on1 = body1.GetShape()->GetMaterial(result.mSubShapeID1);
                const JPH::PhysicsMaterial* on2 = body2.GetShape()->GetMaterial(result.mSubShapeID2);
                const JPH::PhysicsMaterial* world = first ? on2 : on1;
                const bool through = m_LeafMaterials.contains(world) || ((first ? on1 : on2) == PieceLeaves() && m_TrunkMaterials.contains(world));
                return through ? JPH::ValidateResult::RejectContact : JPH::ValidateResult::AcceptContact;
            }
        }
        return m_Next ? m_Next->OnContactValidate(body1, body2, baseOffset, result) : JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
    }

    void JoltContactEvents::OnContactAdded(const JPH::Body& body1, const JPH::Body& body2, const JPH::ContactManifold& manifold,
                                           JPH::ContactSettings& settings)
    {
        if (m_Next)
            m_Next->OnContactAdded(body1, body2, manifold, settings);
        if (m_Reporting.empty() || body1.IsSensor() || body2.IsSensor() || manifold.mRelativeContactPointsOn1.empty())
            return;
        if (!m_Reporting.contains(body1.GetID().GetIndexAndSequenceNumber()) && !m_Reporting.contains(body2.GetID().GetIndexAndSequenceNumber()))
            return;
        // The middle of the contact points (on body 1's surface), and the bodies' velocities there: body 2 moving against the normal
        // (toward body 1) relative to body 1 is the speed they hit with.
        JPH::Vec3 sum = JPH::Vec3::sZero();
        for (const JPH::Vec3& point : manifold.mRelativeContactPointsOn1)
            sum += point;
        const JPH::RVec3 position = manifold.mBaseOffset + sum / static_cast<float>(manifold.mRelativeContactPointsOn1.size());
        const JPH::Vec3 relative = body2.GetPointVelocity(position) - body1.GetPointVelocity(position);
        const float approach = std::max(-relative.Dot(manifold.mWorldSpaceNormal), 0.0f);
        std::lock_guard lock(m_Mutex);
        const auto [touching, began] = m_Touching.try_emplace(PairKey(body1.GetID(), body2.GetID()), 0u);
        ++touching->second;
        if (m_Contacts.size() < kMaxContacts)
            m_Contacts.push_back({ body1.GetID(), body2.GetID(), position, manifold.mWorldSpaceNormal, approach, began });
    }

    void JoltContactEvents::OnContactPersisted(const JPH::Body& body1, const JPH::Body& body2, const JPH::ContactManifold& manifold,
                                               JPH::ContactSettings& settings)
    {
        if (m_Next)
            m_Next->OnContactPersisted(body1, body2, manifold, settings);
    }

    void JoltContactEvents::OnContactRemoved(const JPH::SubShapeIDPair& pair)
    {
        if (m_Next)
            m_Next->OnContactRemoved(pair);
        std::lock_guard lock(m_Mutex);
        if (const auto touching = m_Touching.find(PairKey(pair.GetBody1ID(), pair.GetBody2ID())); touching != m_Touching.end() && touching->second > 0)
            --touching->second;
    }
}

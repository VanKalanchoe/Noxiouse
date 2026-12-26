#include "VoxelNetSync.h"

#include "VoxelChunk.h"
#include "VoxelGenerator.h"
#include "VoxelMaterialTable.h"
#include "VoxelMeshState.h"
#include "VoxelWorld.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <tuple>


// (The engine's log through the host: the voxel sources build without the engine.)
#define VOXEL_NET_REPORT(level, ...) m_Host.Report(IVoxelNetHost::Level::level, std::format(__VA_ARGS__))

namespace Nox::Voxel
{
    namespace
    {
        constexpr size_t MaxMaterialName = 64;
        constexpr size_t MaxReasonLength = 256;

        double Now()
        {
            return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        void WriteChunk(NoxNet::NetWriter& writer, const glm::ivec3& chunk)
        {
            writer.WriteU32(static_cast<uint32_t>(chunk.x));
            writer.WriteU32(static_cast<uint32_t>(chunk.y));
            writer.WriteU32(static_cast<uint32_t>(chunk.z));
        }

        glm::ivec3 ReadChunk(NoxNet::NetReader& reader)
        {
            const int32_t x = static_cast<int32_t>(reader.ReadU32());
            const int32_t y = static_cast<int32_t>(reader.ReadU32());
            const int32_t z = static_cast<int32_t>(reader.ReadU32());
            return { x, y, z };
        }

        bool ChunkOrder(const glm::ivec3& a, const glm::ivec3& b)
        {
            return std::tie(a.y, a.z, a.x) < std::tie(b.y, b.z, b.x);
        }

        // The chunks a brush can touch (its bounds, noise included).
        void BrushChunks(const VoxelBrush& brush, glm::ivec3& chunkMin, glm::ivec3& chunkMax)
        {
            chunkMin = ChunkOf(brush.MinVoxel());
            chunkMax = ChunkOf(brush.MaxVoxel());
        }

        // How far the brush reaches from its centre, in voxels (its largest half extent and the noise).
        double BrushReachVoxels(const VoxelBrush& brush)
        {
            const int64_t extent = std::max({ static_cast<int64_t>(brush.HalfExtent.x), static_cast<int64_t>(brush.HalfExtent.y),
                                              static_cast<int64_t>(brush.HalfExtent.z) });
            return static_cast<double>(extent + brush.NoiseAmplitude) / VoxelBrush::FixedOne;
        }
    }

    void WriteVoxelBrush(NoxNet::NetWriter& writer, const VoxelBrush& brush, const std::string& material)
    {
        writer.WriteU8(static_cast<uint8_t>(brush.Shape));
        writer.WriteU8(static_cast<uint8_t>(brush.Operation));
        for (int axis = 0; axis < 3; ++axis)
            writer.WriteU32(static_cast<uint32_t>(brush.Center[axis]));
        for (int axis = 0; axis < 3; ++axis)
            writer.WriteU32(static_cast<uint32_t>(brush.HalfExtent[axis]));
        writer.WriteU32(static_cast<uint32_t>(brush.NoiseAmplitude));
        writer.WriteU32(brush.NoiseSeed);
        writer.WriteString(brush.Operation == BrushOperation::Subtract ? std::string_view() : std::string_view(material).substr(0, MaxMaterialName));
    }

    bool ReadVoxelBrush(NoxNet::NetReader& reader, VoxelBrush& brush, std::string& material)
    {
        const uint8_t shape = reader.ReadU8(), operation = reader.ReadU8();
        brush = {};
        for (int axis = 0; axis < 3; ++axis)
            brush.Center[axis] = static_cast<int32_t>(reader.ReadU32());
        for (int axis = 0; axis < 3; ++axis)
            brush.HalfExtent[axis] = static_cast<int32_t>(reader.ReadU32());
        brush.NoiseAmplitude = static_cast<int32_t>(reader.ReadU32());
        brush.NoiseSeed = reader.ReadU32();
        material = reader.ReadString(MaxMaterialName);
        if (reader.IsFailed() || shape > 2 || operation > 2 || glm::any(glm::lessThan(brush.HalfExtent, glm::ivec3(0))) || brush.NoiseAmplitude < 0)
            return false;
        brush.Shape = static_cast<BrushShape>(shape);
        brush.Operation = static_cast<BrushOperation>(operation);
        return true;
    }

    VoxelNetSync::VoxelNetSync(Role role, IVoxelNetHost& host, SendFunction send)
        : m_Role(role), m_Host(host), m_Send(std::move(send))
    {
    }

    void VoxelNetSync::Send(uint32_t to, const NoxNet::NetWriter& writer)
    {
        m_Stats.BytesSent += writer.GetData().size();
        if (m_Send)
            m_Send(to, writer.GetData());
    }

    VoxelSceneWorld::EditResult VoxelNetSync::ApplyHere(const VoxelBrush& brush, VoxelSceneWorld& world, const std::function<bool(const glm::ivec3&)>& only,
                                                        uint32_t requester)
    {
        VoxelEditOptions options;
        options.LoosePieces = m_Limits.FallingPieces;
        options.PieceLimits.MaxVoxels = m_Limits.MaxPieceVoxels;
        options.PieceLimits.MaxReach = m_Limits.MaxPieceReach;
        VoxelSceneWorld::EditResult result = world.Apply(brush, only, options);
        // The fallen pieces it reaches (not for a pending brush applied again on the server's chunks: it dug them when it was made).
        if (!only)
            result.PieceVoxelsRemoved = m_Host.DigVoxelPieces(brush, result.Brush.Removed);
        if (result.Brush.ChangedVoxels == 0 && result.Brush.LoadedChunks.empty())
        {
            if (result.PieceVoxelsRemoved > 0)
                ++m_Stats.Applied; // (only pieces: the world is as it was)
            return result;
        }
        if (only)
            result.Brush.RemovedSamples.clear(); // (a pending brush applied again on the server's chunks: its debris flew already)
        m_Host.VoxelWorldEdited(result, result.ChangedMin, result.ChangedMax);
        ++m_Stats.Applied;
        if (m_Role == Role::Server)
        {
            for (const std::vector<glm::ivec3>* list : { &result.Brush.ChangedChunks, &result.Brush.LoadedChunks })
                for (const glm::ivec3& chunk : *list)
                {
                    m_Touched.insert(ChunkKey(chunk));
                    ForgetHash(ChunkKey(chunk));
                }
            if (m_Limits.HideSecretLayer)
            {
                // Chunks the edit generated have secrets of their own; secrets it dug or painted are settled; what it exposed is queued
                // (sent after the edit's own message: its hashes are of the view before the reveals).
                EnsureSecrets(world, &result.Brush.LoadedChunks);
                SettleSecrets(brush);
                SettlePieces(world, result.Pieces);
                glm::ivec3 lo = result.ChangedMin - glm::ivec3(1), hi = result.ChangedMax + glm::ivec3(1); // (falling pieces too)
                for (const glm::ivec3& chunk : result.Brush.LoadedChunks)
                {
                    lo = glm::min(lo, chunk * ChunkSize - glm::ivec3(1));
                    hi = glm::max(hi, chunk * ChunkSize + glm::ivec3(ChunkSize));
                }
                UpdateExposure(world, lo, hi);
                // What it exposed: to the client who dug (all of it: its own hole) and to every client near enough.
                const glm::ivec3 exposedLo = result.ChangedMin - glm::ivec3(1), exposedHi = result.ChangedMax + glm::ivec3(1);
                const double radius = m_Limits.RevealDistanceMeters / world.Desc().VoxelSize;
                std::vector<glm::dvec3> positions;
                for (const auto& [client, state] : m_Clients)
                {
                    if (!state.Synchronized)
                        continue;
                    if (client == requester)
                        QueueReveals(client, exposedLo, exposedHi, nullptr, 0.0);
                    else
                    {
                        ClientVoxelPositions(client, world, positions);
                        if (!positions.empty())
                            QueueReveals(client, exposedLo, exposedHi, &positions, radius);
                    }
                }
            }
        }
        return result;
    }

    uint64_t VoxelNetSync::ChunkHash(const VoxelSceneWorld& world, const glm::ivec3& chunk, uint32_t client)
    {
        // What the client holds: the secret voxels not revealed to it are the public layer's. Most chunks have no reveals for it: the
        // public view's hash, shared by every client.
        const uint64_t key = ChunkKey(chunk);
        const bool own = client != 0 && HasRevealsFor(key, client);
        if (!own)
        {
            if (auto found = m_Hashes.find(key); found != m_Hashes.end())
                return found->second;
        }
        else if (auto found = m_ClientHashes.find(key); found != m_ClientHashes.end())
            for (const auto& [who, hash] : found->second)
                if (who == client)
                    return hash;
        uint64_t hash = 0;
        if (const std::unique_ptr<VoxelChunk> view = ClientView(world, chunk, own ? client : 0))
            hash = view->Hash();
        else if (const VoxelChunk* data = world.World()->Find(chunk))
            hash = data->Hash();
        if (own)
            m_ClientHashes[key].emplace_back(client, hash);
        else
            m_Hashes[key] = hash;
        return hash;
    }

    void VoxelNetSync::ForgetHash(uint64_t chunkKey)
    {
        m_Hashes.erase(chunkKey);
        m_ClientHashes.erase(chunkKey);
    }

    void VoxelNetSync::SendEdit(uint32_t from, uint32_t request, const VoxelBrush& brush, const std::string& material,
                                const std::vector<glm::ivec3>& chunks, VoxelSceneWorld& world)
    {
        // Every client gets the same edit; the hashes are of its own view (the secret voxels revealed to it).
        ++m_Sequence;
        m_Stats.Sequence = m_Sequence;
        for (const auto& [client, state] : m_Clients)
        {
            if (!state.Synchronized)
                continue;
            NoxNet::NetWriter writer(64 + chunks.size() * 20);
            writer.WriteU8(static_cast<uint8_t>(VoxelNetMessage::Edit));
            writer.WriteU32(m_Sequence);
            writer.WriteU32(from);
            writer.WriteU32(request);
            WriteVoxelBrush(writer, brush, material);
            writer.WriteVarU32(static_cast<uint32_t>(chunks.size()));
            for (const glm::ivec3& chunk : chunks)
            {
                WriteChunk(writer, chunk);
                writer.WriteU64(ChunkHash(world, chunk, client));
            }
            Send(client, writer);
        }
    }

    // ---- The secret layer (§3b; server) -----------------------------------------------------------------------------------------

    void VoxelNetSync::PrepareSecrets()
    {
        if (VoxelSceneWorld* world = m_Host.EditableVoxelWorld())
            EnsureSecrets(*world);
    }

    void VoxelNetSync::EnsureSecrets(VoxelSceneWorld& world, const std::vector<glm::ivec3>* chunks)
    {
        if (m_Role != Role::Server || !m_Limits.HideSecretLayer)
            return;
        const VoxelGenerator* generator = world.World()->Generator();
        std::vector<glm::ivec3> todo;
        if (chunks)
        {
            for (const glm::ivec3& chunk : *chunks)
                if (!m_SecretsKnown.contains(ChunkKey(chunk)) && world.World()->Find(chunk))
                    todo.push_back(chunk);
        }
        else
            world.World()->ForEachChunk([&](const glm::ivec3& chunk, const VoxelChunk&)
            {
                if (!m_SecretsKnown.contains(ChunkKey(chunk)))
                    todo.push_back(chunk);
            });
        if (todo.empty())
            return;
        // A voxel is secret where the secret layer's generation differs from the public layer's and the server still has the secret
        // material there (not dug, not painted over): generated both ways on worker threads.
        std::vector<std::vector<SecretVoxel>> found(todo.size());
        if (generator)
            VoxelParallelFor(todo.size(), VoxelBuildThreads(), [&](size_t i)
            {
                const VoxelChunk* actual = world.World()->Find(todo[i]);
                if (!actual)
                    return;
                VoxelChunk publicLayer, secretLayer;
                generator->Generate(todo[i], false, publicLayer);
                generator->Generate(todo[i], true, secretLayer);
                if (publicLayer.Hash() == secretLayer.Hash())
                    return; // (no secret voxels in this chunk)
                for (uint32_t index = 0; index < static_cast<uint32_t>(ChunkSize * ChunkSize * ChunkSize); ++index)
                {
                    const int32_t x = static_cast<int32_t>(index % ChunkSize), y = static_cast<int32_t>((index / ChunkSize) % ChunkSize),
                                  z = static_cast<int32_t>(index / (ChunkSize * ChunkSize));
                    const MaterialId secret = secretLayer.Get(x, y, z), publicMaterial = publicLayer.Get(x, y, z);
                    if (secret != publicMaterial && actual->Get(x, y, z) == secret)
                        found[i].push_back({ index, publicMaterial, secret, false });
                }
            });
        glm::ivec3 lo(std::numeric_limits<int32_t>::max()), hi(std::numeric_limits<int32_t>::min());
        for (size_t i = 0; i < todo.size(); ++i)
        {
            const uint64_t key = ChunkKey(todo[i]);
            m_SecretsKnown.insert(key);
            ForgetHash(key);
            if (!found[i].empty())
            {
                m_Stats.SecretVoxels += found[i].size();
                m_Secrets[key] = std::move(found[i]);
                lo = glm::min(lo, todo[i] * ChunkSize);
                hi = glm::max(hi, todo[i] * ChunkSize + glm::ivec3(ChunkSize - 1));
            }
        }
        if (lo.x <= hi.x)
            UpdateExposure(world, lo - glm::ivec3(1), hi + glm::ivec3(1));
    }

    std::unique_ptr<VoxelChunk> VoxelNetSync::ClientView(const VoxelSceneWorld& world, const glm::ivec3& chunk, uint32_t client) const
    {
        if (m_Role != Role::Server || !m_Limits.HideSecretLayer)
            return nullptr;
        const auto secrets = m_Secrets.find(ChunkKey(chunk));
        const VoxelChunk* actual = world.World()->Find(chunk);
        if (secrets == m_Secrets.end() || secrets->second.empty() || !actual)
            return nullptr;
        auto view = std::make_unique<VoxelChunk>(*actual);
        bool hidden = false;
        for (const SecretVoxel& secret : secrets->second)
            if (client == 0 || !secret.RevealedFor(client))
            {
                view->Set(static_cast<int32_t>(secret.Index % ChunkSize), static_cast<int32_t>((secret.Index / ChunkSize) % ChunkSize),
                          static_cast<int32_t>(secret.Index / (ChunkSize * ChunkSize)), secret.Public);
                hidden = true;
            }
        return hidden ? std::move(view) : nullptr;
    }

    size_t VoxelNetSync::RevealedCount(uint32_t client) const
    {
        size_t count = 0;
        for (const auto& [key, secrets] : m_Secrets)
            for (const SecretVoxel& secret : secrets)
                count += secret.RevealedFor(client);
        return count;
    }

    bool VoxelNetSync::HasRevealsFor(uint64_t chunkKey, uint32_t client) const
    {
        const auto secrets = m_Secrets.find(chunkKey);
        return secrets != m_Secrets.end() &&
               std::any_of(secrets->second.begin(), secrets->second.end(), [client](const SecretVoxel& s) { return s.RevealedFor(client); });
    }

    void VoxelNetSync::ClientVoxelPositions(uint32_t client, const VoxelSceneWorld& world, std::vector<glm::dvec3>& out)
    {
        m_Host.ClientPositions(client, out);
        const double unitsPerVoxel = world.Desc().VoxelSize * m_Host.UnitsPerMeter();
        for (glm::dvec3& position : out)
            position /= unitsPerVoxel;
    }

    void VoxelNetSync::UpdateExposure(const VoxelSceneWorld& world, const glm::ivec3& lo, const glm::ivec3& hi)
    {
        // A secret voxel is exposed when one of its 26 neighbours is air (a chunk not loaded counts as solid: the region's bottom and
        // sides reveal nothing).
        const VoxelWorld& voxels = *world.World();
        auto air = [&voxels](const glm::ivec3& voxel) { return voxels.Find(ChunkOf(voxel)) && voxels.GetVoxel(voxel) == Air; };
        const glm::ivec3 chunkLo = ChunkOf(lo), chunkHi = ChunkOf(hi);
        for (int32_t z = chunkLo.z; z <= chunkHi.z; ++z)
            for (int32_t y = chunkLo.y; y <= chunkHi.y; ++y)
                for (int32_t x = chunkLo.x; x <= chunkHi.x; ++x)
                {
                    const auto found = m_Secrets.find(ChunkKey(glm::ivec3(x, y, z)));
                    if (found == m_Secrets.end())
                        continue;
                    const glm::ivec3 base = glm::ivec3(x, y, z) * ChunkSize;
                    for (SecretVoxel& secret : found->second)
                    {
                        const glm::ivec3 voxel = base + glm::ivec3(static_cast<int32_t>(secret.Index % ChunkSize),
                                                                   static_cast<int32_t>((secret.Index / ChunkSize) % ChunkSize),
                                                                   static_cast<int32_t>(secret.Index / (ChunkSize * ChunkSize)));
                        if (glm::any(glm::lessThan(voxel, lo)) || glm::any(glm::greaterThan(voxel, hi)))
                            continue;
                        bool exposed = false;
                        for (int dz = -1; dz <= 1 && !exposed; ++dz)
                            for (int dy = -1; dy <= 1 && !exposed; ++dy)
                                for (int dx = -1; dx <= 1 && !exposed; ++dx)
                                    exposed = (dx | dy | dz) != 0 && air(voxel + glm::ivec3(dx, dy, dz));
                        secret.Exposed = exposed;
                    }
                }
    }

    void VoxelNetSync::SettleSecrets(const VoxelBrush& brush)
    {
        // A dig or paint over a secret voxel leaves the same on every machine (air; the paint's material): no longer secret.
        if (brush.Operation == BrushOperation::Add)
            return;
        const glm::ivec3 chunkLo = ChunkOf(brush.MinVoxel()), chunkHi = ChunkOf(brush.MaxVoxel());
        for (int32_t z = chunkLo.z; z <= chunkHi.z; ++z)
            for (int32_t y = chunkLo.y; y <= chunkHi.y; ++y)
                for (int32_t x = chunkLo.x; x <= chunkHi.x; ++x)
                {
                    const uint64_t key = ChunkKey(glm::ivec3(x, y, z));
                    const auto found = m_Secrets.find(key);
                    if (found == m_Secrets.end())
                        continue;
                    const glm::ivec3 base = glm::ivec3(x, y, z) * ChunkSize;
                    const size_t before = found->second.size();
                    std::erase_if(found->second, [&](const SecretVoxel& secret)
                    {
                        return brush.Contains(base + glm::ivec3(static_cast<int32_t>(secret.Index % ChunkSize),
                                                                static_cast<int32_t>((secret.Index / ChunkSize) % ChunkSize),
                                                                static_cast<int32_t>(secret.Index / (ChunkSize * ChunkSize))));
                    });
                    if (found->second.size() != before)
                    {
                        m_Stats.SecretVoxels -= before - found->second.size();
                        ForgetHash(key);
                    }
                }
    }

    void VoxelNetSync::SettlePieces(const VoxelSceneWorld& world, const std::vector<LoosePiece>& pieces)
    {
        // A falling piece's voxels are air on every machine now: no longer secret.
        for (const LoosePiece& piece : pieces)
            for (const glm::ivec3& voxel : piece.Voxels)
            {
                const uint64_t key = ChunkKey(ChunkOf(voxel));
                const auto found = m_Secrets.find(key);
                if (found == m_Secrets.end())
                    continue;
                const glm::ivec3 local = LocalOf(voxel);
                const uint32_t index = static_cast<uint32_t>(local.x + ChunkSize * (local.y + ChunkSize * local.z));
                const size_t before = found->second.size();
                std::erase_if(found->second, [index](const SecretVoxel& secret) { return secret.Index == index; });
                if (found->second.size() != before)
                {
                    m_Stats.SecretVoxels -= before - found->second.size();
                    ForgetHash(key);
                }
            }
        (void)world;
    }

    void VoxelNetSync::QueueReveals(uint32_t client, const glm::ivec3& lo, const glm::ivec3& hi, const std::vector<glm::dvec3>* near, double radiusVoxels)
    {
        const glm::ivec3 chunkLo = ChunkOf(lo), chunkHi = ChunkOf(hi);
        const double radius2 = radiusVoxels * radiusVoxels;
        for (int32_t z = chunkLo.z; z <= chunkHi.z; ++z)
            for (int32_t y = chunkLo.y; y <= chunkHi.y; ++y)
                for (int32_t x = chunkLo.x; x <= chunkHi.x; ++x)
                {
                    const uint64_t key = ChunkKey(glm::ivec3(x, y, z));
                    const auto found = m_Secrets.find(key);
                    if (found == m_Secrets.end())
                        continue;
                    const glm::ivec3 base = glm::ivec3(x, y, z) * ChunkSize;
                    for (const SecretVoxel& secret : found->second)
                    {
                        if (!secret.Exposed || secret.RevealedFor(client))
                            continue;
                        const glm::ivec3 voxel = base + glm::ivec3(static_cast<int32_t>(secret.Index % ChunkSize),
                                                                   static_cast<int32_t>((secret.Index / ChunkSize) % ChunkSize),
                                                                   static_cast<int32_t>(secret.Index / (ChunkSize * ChunkSize)));
                        if (glm::any(glm::lessThan(voxel, lo)) || glm::any(glm::greaterThan(voxel, hi)))
                            continue;
                        if (near)
                        {
                            bool close = false;
                            for (const glm::dvec3& position : *near)
                            {
                                const glm::dvec3 d = glm::dvec3(voxel) + glm::dvec3(0.5) - position;
                                close = close || glm::dot(d, d) <= radius2;
                            }
                            if (!close)
                                continue;
                        }
                        m_RevealQueue.push_back({ client, key, secret.Index });
                    }
                }
    }

    void VoxelNetSync::FlushReveals(VoxelSceneWorld& world)
    {
        if (m_RevealQueue.empty())
            return;
        std::sort(m_RevealQueue.begin(), m_RevealQueue.end());
        m_RevealQueue.erase(std::unique(m_RevealQueue.begin(), m_RevealQueue.end()), m_RevealQueue.end());
        // Each client's own (sorted by client): marked revealed to it (its hashes and chunks show them from now on), sent in pieces.
        size_t begin = 0;
        while (begin < m_RevealQueue.size())
        {
            const uint32_t client = m_RevealQueue[begin].Client;
            size_t end = begin;
            while (end < m_RevealQueue.size() && m_RevealQueue[end].Client == client)
                ++end;
            std::vector<std::pair<glm::ivec3, MaterialId>> revealed;
            for (size_t q = begin; q < end; ++q)
            {
                const QueuedReveal& reveal = m_RevealQueue[q];
                const auto found = m_Secrets.find(reveal.Chunk);
                if (found == m_Secrets.end())
                    continue;
                const uint32_t index = reveal.Index;
                const auto secret = std::find_if(found->second.begin(), found->second.end(), [index](const SecretVoxel& s) { return s.Index == index; });
                if (secret == found->second.end() || secret->RevealedFor(client))
                    continue;
                const glm::ivec3 voxel = ChunkFromKey(reveal.Chunk) * ChunkSize + glm::ivec3(static_cast<int32_t>(index % ChunkSize),
                                                                                             static_cast<int32_t>((index / ChunkSize) % ChunkSize),
                                                                                             static_cast<int32_t>(index / (ChunkSize * ChunkSize)));
                revealed.emplace_back(voxel, secret->Secret);
                secret->RevealedTo.push_back(client);
                m_ClientHashes.erase(reveal.Chunk);
            }
            begin = end;
            if (m_Clients.contains(client))
                SendReveals(client, revealed, world);
        }
        m_RevealQueue.clear();
    }

    void VoxelNetSync::SendReveals(uint32_t client, const std::vector<std::pair<glm::ivec3, MaterialId>>& revealed, VoxelSceneWorld& world)
    {
        m_Stats.Revealed += revealed.size();
        SendVoxelList(client, VoxelNetMessage::Reveal, revealed, world);
    }

    void VoxelNetSync::SendVoxelList(uint32_t client, VoxelNetMessage type, const std::vector<std::pair<glm::ivec3, MaterialId>>& voxels,
                                     VoxelSceneWorld& world)
    {
        const size_t piece = MaxChunksPerMessage * 64;
        for (size_t first = 0; first < voxels.size(); first += piece)
        {
            const size_t count = std::min(piece, voxels.size() - first);
            // The materials by name (a palette of those in this message), then each voxel and its palette index.
            std::vector<MaterialId> palette;
            for (size_t i = first; i < first + count; ++i)
                if (std::find(palette.begin(), palette.end(), voxels[i].second) == palette.end())
                    palette.push_back(voxels[i].second);
            NoxNet::NetWriter writer(32 + count * 14);
            writer.WriteU8(static_cast<uint8_t>(type));
            writer.WriteVarU32(static_cast<uint32_t>(palette.size()));
            for (MaterialId material : palette)
                writer.WriteString(std::string_view(world.MaterialTable().Get(material).Name).substr(0, MaxMaterialName));
            writer.WriteVarU32(static_cast<uint32_t>(count));
            for (size_t i = first; i < first + count; ++i)
            {
                WriteChunk(writer, voxels[i].first);
                writer.WriteVarU32(static_cast<uint32_t>(std::find(palette.begin(), palette.end(), voxels[i].second) - palette.begin()));
            }
            Send(client, writer);
        }
    }

    VoxelSceneWorld::EditResult VoxelNetSync::PlaceVoxels(const std::vector<std::pair<glm::ivec3, MaterialId>>& voxels)
    {
        VoxelSceneWorld* world = m_Host.EditableVoxelWorld();
        if (m_Role != Role::Server || !world || voxels.empty())
            return {};
        glm::ivec3 lo, hi;
        VoxelSceneWorld::EditResult result = world->SetVoxels(voxels, lo, hi);
        if (result.Brush.ChangedChunks.empty() && result.Brush.LoadedChunks.empty())
            return result;
        result.ChangedMin = lo;
        result.ChangedMax = hi;
        m_Host.VoxelWorldEdited(result, lo, hi);
        ++m_Stats.Applied;
        for (const std::vector<glm::ivec3>* list : { &result.Brush.ChangedChunks, &result.Brush.LoadedChunks })
            for (const glm::ivec3& chunk : *list)
            {
                m_Touched.insert(ChunkKey(chunk)); // (a joining client gets these chunks)
                ForgetHash(ChunkKey(chunk));
            }
        if (m_Limits.HideSecretLayer)
        {
            EnsureSecrets(*world, &result.Brush.LoadedChunks);
            UpdateExposure(*world, lo - glm::ivec3(1), hi + glm::ivec3(1));
        }
        for (const auto& [client, state] : m_Clients)
            if (state.Synchronized)
                SendVoxelList(client, VoxelNetMessage::Place, voxels, *world);
        return result;
    }

    // ---------------------------------------------------------------------------------------------------------------------------------
    // Both

    VoxelSceneWorld::EditResult VoxelNetSync::Apply(const VoxelBrush& brush, const std::string& material, std::string* refused)
    {
        VoxelSceneWorld* world = m_Host.EditableVoxelWorld();
        auto refuse = [&](std::string reason)
        {
            if (refused)
                *refused = std::move(reason);
            return VoxelSceneWorld::EditResult{};
        };
        if (!world)
            return refuse("the voxel world is still being built");

        if (m_Role == Role::Server)
        {
            VoxelSceneWorld::EditResult result = ApplyHere(brush, *world);
            if (result.Brush.ChangedVoxels == 0 && result.Brush.LoadedChunks.empty() && result.PieceVoxelsRemoved == 0)
                return result; // (nothing here changed: no one is told; a brush that dug only pieces is sent -- every machine digs its own)
            // To every client, with the hashes of the chunks it changed (theirs had the same voxels before: they apply the same brush).
            std::vector<glm::ivec3> chunks = result.Brush.ChangedChunks;
            chunks.insert(chunks.end(), result.Brush.LoadedChunks.begin(), result.Brush.LoadedChunks.end());
            std::sort(chunks.begin(), chunks.end(), ChunkOrder);
            chunks.erase(std::unique(chunks.begin(), chunks.end()), chunks.end());
            SendEdit(0, 0, brush, material, chunks, *world); // (the server's own)
            FlushReveals(*world);
            return result;
        }

        // Client: predicted -- applied now, sent, remembered until the server answers.
        if (!m_Synchronized)
            return refuse("the server's voxel world has not arrived yet");
        if (m_Limits.MaxSizeMeters > 0.0f)
        {
            const double reachMeters = BrushReachVoxels(brush) * world->Desc().VoxelSize;
            if (reachMeters > m_Limits.MaxSizeMeters + world->Desc().VoxelSize * 0.5)
                return refuse(std::format("the brush reaches {:.2f} m, the server allows {:.2f} m (Voxel World: Max Edit Size)", reachMeters,
                                          m_Limits.MaxSizeMeters));
        }
        Pending pending;
        pending.Request = m_NextRequest++;
        pending.Brush = brush;
        pending.Material = material;
        BrushChunks(brush, pending.ChunkMin, pending.ChunkMax);
        VoxelSceneWorld::EditResult result = ApplyHere(brush, *world);
        m_Pending.push_back(pending);
        NoxNet::NetWriter writer(64);
        writer.WriteU8(static_cast<uint8_t>(VoxelNetMessage::EditRequest));
        writer.WriteU32(pending.Request);
        WriteVoxelBrush(writer, brush, material);
        Send(0, writer);
        return result;
    }

    bool VoxelNetSync::OnMessage(uint32_t from, uint8_t type, NoxNet::NetReader& reader)
    {
        m_Stats.BytesReceived += reader.GetRemaining() + 1;
        if (m_Role == Role::Server)
        {
            switch (static_cast<VoxelNetMessage>(type))
            {
            case VoxelNetMessage::EditRequest: return ReceiveEditRequest(from, reader);
            case VoxelNetMessage::ChunkRequest: return ReceiveChunkRequest(from, reader);
            default: return false; // (a server's message sent to the server)
            }
        }
        if (type != static_cast<uint8_t>(VoxelNetMessage::Edit) && type != static_cast<uint8_t>(VoxelNetMessage::Reject) &&
            type != static_cast<uint8_t>(VoxelNetMessage::WorldState) && type != static_cast<uint8_t>(VoxelNetMessage::Chunks) &&
            type != static_cast<uint8_t>(VoxelNetMessage::Reveal) && type != static_cast<uint8_t>(VoxelNetMessage::Place))
            return false;
        // In order: while the world is being built (or older messages wait), this one waits too.
        VoxelSceneWorld* world = m_Queue.empty() ? m_Host.EditableVoxelWorld() : nullptr;
        if (!world)
        {
            const std::span<const uint8_t> rest = reader.ReadBytes(reader.GetRemaining());
            m_Queue.push_back(Queued{ from, type, std::vector<uint8_t>(rest.begin(), rest.end()) });
            return true;
        }
        return Process(type, reader, *world);
    }

    void VoxelNetSync::Update()
    {
        if (m_Role == Role::Server)
        {
            if (m_WaitingJoins.empty() && (!m_Limits.HideSecretLayer || m_Clients.empty()))
                return;
            VoxelSceneWorld* world = m_Host.EditableVoxelWorld();
            if (!world)
                return;
            std::vector<uint32_t> joins;
            joins.swap(m_WaitingJoins);
            for (uint32_t client : joins)
                if (m_Clients.contains(client))
                    SendWorld(client, *world);
            // Four times a second: exposed secret voxels within the reveal distance of a client's own entities.
            if (m_Limits.HideSecretLayer && Now() >= m_NextRevealScan)
            {
                m_NextRevealScan = Now() + 0.25;
                EnsureSecrets(*world);
                // Each client: what is exposed within the distance of its own entities (another player's tunnels far away stay hidden).
                const double radius = m_Limits.RevealDistanceMeters / world->Desc().VoxelSize;
                std::vector<glm::dvec3> positions;
                for (const auto& [client, state] : m_Clients)
                {
                    if (!state.Synchronized)
                        continue;
                    ClientVoxelPositions(client, *world, positions);
                    for (const glm::dvec3& center : positions)
                    {
                        const glm::ivec3 lo(glm::floor(center - glm::dvec3(radius))), hi(glm::floor(center + glm::dvec3(radius)));
                        QueueReveals(client, lo, hi, &positions, radius);
                    }
                }
                FlushReveals(*world);
            }
            return;
        }
        if (m_Queue.empty())
            return;
        VoxelSceneWorld* world = m_Host.EditableVoxelWorld();
        if (!world)
            return;
        while (!m_Queue.empty())
        {
            Queued message = std::move(m_Queue.front());
            m_Queue.pop_front();
            NoxNet::NetReader reader(message.Bytes);
            if (!Process(message.Type, reader, *world))
                VOXEL_NET_REPORT(Error, "Voxel network: a malformed message ({}) from the server was ignored", message.Type);
        }
    }

    // ---------------------------------------------------------------------------------------------------------------------------------
    // Server

    void VoxelNetSync::OnClientJoined(uint32_t client)
    {
        if (m_Role != Role::Server)
            return;
        ServerClient& state = m_Clients[client];
        state = {};
        state.Tokens = std::max(1.0, 2.0 * m_Limits.EditsPerSecond);
        state.LastRefill = Now();
        state.ChunkTokens = 1024.0;
        if (VoxelSceneWorld* world = m_Host.EditableVoxelWorld())
            SendWorld(client, *world);
        else
            m_WaitingJoins.push_back(client);
    }

    void VoxelNetSync::OnClientLeft(uint32_t client)
    {
        m_Clients.erase(client);
        std::erase(m_WaitingJoins, client);
        std::erase_if(m_RevealQueue, [client](const QueuedReveal& reveal) { return reveal.Client == client; });
        // (its reveals forgotten: a client id is not used again, but its lists would only grow)
        for (auto& [key, secrets] : m_Secrets)
            for (SecretVoxel& secret : secrets)
                std::erase(secret.RevealedTo, client);
        for (auto& [key, hashes] : m_ClientHashes)
            std::erase_if(hashes, [client](const std::pair<uint32_t, uint64_t>& entry) { return entry.first == client; });
    }

    void VoxelNetSync::SendWorld(uint32_t client, VoxelSceneWorld& world)
    {
        EnsureSecrets(world); // (the hashes and chunks are of the public view)
        // The chunks this game's edits changed, as they are now (the client built the scene's world as the game started), then every
        // chunk's hash: the client compares the rest (generation on another compiler or CPU) and asks for what differs.
        std::vector<glm::ivec3> touched;
        touched.reserve(m_Touched.size());
        for (uint64_t key : m_Touched)
            touched.push_back(ChunkFromKey(key));
        std::sort(touched.begin(), touched.end(), ChunkOrder);
        SendChunks(client, touched, world);

        std::vector<glm::ivec3> all;
        world.World()->ForEachChunk([&all](const glm::ivec3& chunk, const VoxelChunk&) { all.push_back(chunk); });
        std::sort(all.begin(), all.end(), ChunkOrder);
        const size_t piece = MaxChunksPerMessage * 64;
        for (size_t first = 0; first < all.size() || first == 0; first += piece)
        {
            const size_t count = std::min(piece, all.size() - std::min(first, all.size()));
            NoxNet::NetWriter writer(16 + count * 20);
            writer.WriteU8(static_cast<uint8_t>(VoxelNetMessage::WorldState));
            writer.WriteU32(m_Sequence);
            writer.WriteBool(first + count >= all.size());
            writer.WriteVarU32(static_cast<uint32_t>(count));
            for (size_t i = first; i < first + count; ++i)
            {
                WriteChunk(writer, all[i]);
                writer.WriteU64(ChunkHash(world, all[i], client));
            }
            Send(client, writer);
            if (all.empty())
                break;
        }
        if (auto found = m_Clients.find(client); found != m_Clients.end())
            found->second.Synchronized = true;
    }

    void VoxelNetSync::SendChunks(uint32_t client, const std::vector<glm::ivec3>& chunks, VoxelSceneWorld& world)
    {
        NoxNet::NetWriter writer(1024);
        uint32_t count = 0;
        std::vector<uint8_t> body;
        auto flush = [&]()
        {
            if (count == 0)
                return;
            NoxNet::NetWriter message(body.size() + 8);
            message.WriteU8(static_cast<uint8_t>(VoxelNetMessage::Chunks));
            message.WriteVarU32(count);
            message.WriteBytes(body);
            Send(client, message);
            body.clear();
            count = 0;
        };
        for (const glm::ivec3& chunk : chunks)
        {
            NoxNet::NetWriter entry(64);
            WriteChunk(entry, chunk);
            const std::unique_ptr<VoxelChunk> view = ClientView(world, chunk, client); // (the secret voxels not revealed to it as the public layer's)
            if (const VoxelChunk* data = view ? view.get() : world.World()->Find(chunk))
            {
                const std::vector<uint8_t> encoded = data->Encode();
                entry.WriteU8(1);
                entry.WriteVarU32(static_cast<uint32_t>(encoded.size()));
                entry.WriteBytes(encoded);
            }
            else
                entry.WriteU8(0); // not loaded here: what the generator makes
            if (count > 0 && (body.size() + entry.GetData().size() > MaxChunkBytesPerMessage || count >= MaxChunksPerMessage))
                flush();
            body.insert(body.end(), entry.GetData().begin(), entry.GetData().end());
            ++count;
            ++m_Stats.ChunksSent;
        }
        flush();
    }

    std::string VoxelNetSync::Check(uint32_t client, const VoxelBrush& brush, const std::string& material, VoxelSceneWorld& world)
    {
        if (brush.Operation != BrushOperation::Subtract && world.MaterialTable().Find(material) == Air)
            return std::format("no voxel material '{}'", material);
        const double voxelMeters = world.Desc().VoxelSize;
        if (m_Limits.MaxSizeMeters > 0.0f)
        {
            const double reachMeters = BrushReachVoxels(brush) * voxelMeters;
            if (reachMeters > m_Limits.MaxSizeMeters + voxelMeters * 0.5)
                return std::format("the brush reaches {:.2f} m, the server allows {:.2f} m", reachMeters, m_Limits.MaxSizeMeters);
        }
        if (m_Limits.ReachMeters > 0.0f)
        {
            std::vector<glm::dvec3> positions;
            m_Host.ClientPositions(client, positions);
            if (positions.empty())
                return "the client has no entity of its own to edit from";
            const double unitsPerVoxel = voxelMeters * m_Host.UnitsPerMeter();
            const glm::dvec3 center = glm::dvec3(brush.Center) / static_cast<double>(VoxelBrush::FixedOne) * unitsPerVoxel;
            double nearest = std::numeric_limits<double>::max();
            for (const glm::dvec3& position : positions)
                nearest = std::min(nearest, glm::length(position - center));
            const double nearestMeters = nearest / m_Host.UnitsPerMeter();
            if (nearestMeters > m_Limits.ReachMeters)
                return std::format("out of reach: {:.1f} m from the client's nearest entity, the server allows {:.1f} m", nearestMeters,
                                   m_Limits.ReachMeters);
        }
        if (m_Limits.EditsPerSecond > 0.0f)
        {
            ServerClient& state = m_Clients[client];
            const double now = Now();
            const double capacity = std::max(1.0, 2.0 * m_Limits.EditsPerSecond);
            state.Tokens = std::min(capacity, state.Tokens + (now - state.LastRefill) * m_Limits.EditsPerSecond);
            state.LastRefill = now;
            if (state.Tokens < 1.0)
                return std::format("too many edits: the server allows {:.0f} a second", m_Limits.EditsPerSecond);
            state.Tokens -= 1.0;
        }
        return {};
    }

    bool VoxelNetSync::ReceiveEditRequest(uint32_t from, NoxNet::NetReader& reader)
    {
        const uint32_t request = reader.ReadU32();
        VoxelBrush brush;
        std::string material;
        if (!ReadVoxelBrush(reader, brush, material) || !reader.IsAtEnd())
            return false;
        if (!m_Clients.contains(from))
            return true; // (not joined: nothing to answer)
        VoxelSceneWorld* world = m_Host.EditableVoxelWorld();
        std::string reason = world ? Check(from, brush, material, *world) : std::string("the server's voxel world is still being built");
        if (world && reason.empty())
            brush.Material = brush.Operation == BrushOperation::Subtract ? Air : world->MaterialTable().Find(material);
        // The game's own rules (scripts: tools, costs, protected areas), once the limits passed.
        if (world && reason.empty() && m_EditFilter)
            if (std::string refusal = m_EditFilter(from, brush, material); !refusal.empty())
                reason = "the game refused it: " + refusal;
        if (world && reason.empty())
        {
            const VoxelSceneWorld::EditResult applied = ApplyHere(brush, *world, {}, from);
            if (m_EditApplied)
                m_EditApplied(from, brush, material, applied.Brush);
            std::vector<glm::ivec3> pieceChunks = applied.Brush.ChangedChunks; // (falling pieces reach past the brush's chunks)
            // To every client: who asked (it applied the brush already), and the hashes of every loaded chunk the brush can reach --
            // the asking client's prediction may have changed chunks the server's application did not.
            glm::ivec3 chunkMin, chunkMax;
            BrushChunks(brush, chunkMin, chunkMax);
            std::vector<glm::ivec3> chunks;
            for (int32_t y = chunkMin.y; y <= chunkMax.y; ++y)
                for (int32_t z = chunkMin.z; z <= chunkMax.z; ++z)
                    for (int32_t x = chunkMin.x; x <= chunkMax.x; ++x)
                        if (world->World()->Find({ x, y, z }))
                            chunks.emplace_back(x, y, z);
            for (const glm::ivec3& chunk : pieceChunks)
                if (std::find(chunks.begin(), chunks.end(), chunk) == chunks.end())
                    chunks.push_back(chunk);
            SendEdit(from, request, brush, material, chunks, *world);
            FlushReveals(*world);
            return true;
        }

        // Refused: why, then the chunks the brush can reach as they are here (the client's prediction changed them).
        ++m_Stats.Rejected;
        m_Stats.LastRejection = reason;
        VOXEL_NET_REPORT(Info, "Voxel network: client {}'s edit refused: {}", from, reason);
        NoxNet::NetWriter writer(32 + reason.size());
        writer.WriteU8(static_cast<uint8_t>(VoxelNetMessage::Reject));
        writer.WriteU32(request);
        writer.WriteString(std::string_view(reason).substr(0, MaxReasonLength));
        Send(from, writer);
        if (!world)
            return true;
        glm::ivec3 chunkMin, chunkMax;
        BrushChunks(brush, chunkMin, chunkMax);
        std::vector<glm::ivec3> chunks;
        for (int32_t y = chunkMin.y; y <= chunkMax.y && chunks.size() < MaxChunksPerMessage; ++y)
            for (int32_t z = chunkMin.z; z <= chunkMax.z && chunks.size() < MaxChunksPerMessage; ++z)
                for (int32_t x = chunkMin.x; x <= chunkMax.x && chunks.size() < MaxChunksPerMessage; ++x)
                    if (world->InRegion({ x, y, z }) && y >= world->World()->MinChunkY() && y <= world->World()->MaxChunkY())
                        chunks.emplace_back(x, y, z);
        SendChunks(from, chunks, *world);
        return true;
    }

    bool VoxelNetSync::ReceiveChunkRequest(uint32_t from, NoxNet::NetReader& reader)
    {
        const uint32_t count = reader.ReadVarU32();
        if (count > MaxChunksPerMessage)
            return false;
        std::vector<glm::ivec3> chunks;
        chunks.reserve(count);
        for (uint32_t i = 0; i < count; ++i)
            chunks.push_back(ReadChunk(reader));
        if (!reader.IsAtEnd())
            return false;
        auto found = m_Clients.find(from);
        VoxelSceneWorld* world = m_Host.EditableVoxelWorld();
        if (found == m_Clients.end() || !world)
            return true;
        // At most 256 chunks a second (1024 at once): a client asking for the world over and over is dropped.
        ServerClient& state = found->second;
        const double now = Now();
        state.ChunkTokens = std::min(1024.0, state.ChunkTokens + (now - state.LastRefill) * 256.0);
        state.LastRefill = now;
        state.ChunkTokens -= static_cast<double>(count);
        if (state.ChunkTokens < -1024.0)
            return false;
        std::erase_if(chunks, [world](const glm::ivec3& chunk) { return !world->InRegion(chunk); });
        SendChunks(from, chunks, *world);
        return true;
    }

    // ---------------------------------------------------------------------------------------------------------------------------------
    // Client

    bool VoxelNetSync::Process(uint8_t type, NoxNet::NetReader& reader, VoxelSceneWorld& world)
    {
        switch (static_cast<VoxelNetMessage>(type))
        {
        case VoxelNetMessage::Edit: return ReceiveEdit(reader, world);
        case VoxelNetMessage::Reject: return ReceiveReject(reader, world);
        case VoxelNetMessage::Chunks: return ReceiveChunks(reader, world);
        case VoxelNetMessage::WorldState: return ReceiveWorldState(reader, world);
        case VoxelNetMessage::Reveal: return ReceiveReveal(reader, world);
        case VoxelNetMessage::Place: return ReceivePlace(reader, world);
        default: return false;
        }
    }

    bool VoxelNetSync::PendingReaches(const glm::ivec3& chunk) const
    {
        for (const Pending& pending : m_Pending)
            if (glm::all(glm::greaterThanEqual(chunk, pending.ChunkMin)) && glm::all(glm::lessThanEqual(chunk, pending.ChunkMax)))
                return true;
        return false;
    }

    bool VoxelNetSync::ReceiveEdit(NoxNet::NetReader& reader, VoxelSceneWorld& world)
    {
        const uint32_t sequence = reader.ReadU32();
        const uint32_t requester = reader.ReadU32();
        const uint32_t request = reader.ReadU32();
        VoxelBrush brush;
        std::string material;
        if (!ReadVoxelBrush(reader, brush, material))
            return false;
        const uint32_t count = reader.ReadVarU32();
        if (count > (1u << 20))
            return false;
        std::vector<std::pair<glm::ivec3, uint64_t>> hashes;
        hashes.reserve(std::min<uint32_t>(count, 4096));
        for (uint32_t i = 0; i < count && !reader.IsFailed(); ++i)
        {
            const glm::ivec3 chunk = ReadChunk(reader);
            hashes.emplace_back(chunk, reader.ReadU64());
        }
        if (!reader.IsAtEnd())
            return false;
        if (m_LastSequence != 0 && sequence != m_LastSequence + 1)
            VOXEL_NET_REPORT(Warning, "Voxel network: edit {} arrived after {} (the chunks' hashes correct what that changes)", sequence, m_LastSequence);
        m_LastSequence = sequence;
        m_Stats.Sequence = sequence;

        if (requester != 0 && requester == m_LocalClient)
        {
            // Our own: applied already when it was made.
            if (m_Pending.empty() || m_Pending.front().Request != request)
                return false;
            m_Pending.pop_front();
        }
        else
        {
            brush.Material = brush.Operation == BrushOperation::Subtract ? Air : world.MaterialTable().Find(material);
            if (brush.Operation != BrushOperation::Subtract && brush.Material == Air)
                VOXEL_NET_REPORT(Warning, "Voxel network: no voxel material '{}' here: the server's chunks are asked for instead", material);
            else
                ApplyHere(brush, world);
        }
        Compare(hashes, world);
        return true;
    }

    bool VoxelNetSync::ReceiveReject(NoxNet::NetReader& reader, VoxelSceneWorld&)
    {
        const uint32_t request = reader.ReadU32();
        std::string reason = reader.ReadString(MaxReasonLength);
        if (!reader.IsAtEnd() || m_Pending.empty() || m_Pending.front().Request != request)
            return false;
        // (The chunks it reached follow as they are on the server: ReceiveChunks puts them in and applies the other pending brushes.)
        m_Pending.pop_front();
        ++m_Stats.Rejected;
        VOXEL_NET_REPORT(Info, "Voxel network: the server refused an edit: {}", reason);
        m_Stats.LastRejection = std::move(reason);
        return true;
    }

    bool VoxelNetSync::ReceiveChunks(NoxNet::NetReader& reader, VoxelSceneWorld& world, std::vector<glm::ivec3>* replacedOut)
    {
        const uint32_t count = reader.ReadVarU32();
        if (count > MaxChunksPerMessage)
            return false;
        std::vector<std::pair<glm::ivec3, std::unique_ptr<VoxelChunk>>> chunks;
        std::vector<glm::ivec3> positions;
        for (uint32_t i = 0; i < count; ++i)
        {
            const glm::ivec3 position = ReadChunk(reader);
            const uint8_t present = reader.ReadU8();
            std::unique_ptr<VoxelChunk> data;
            if (present == 1)
            {
                const uint32_t size = reader.ReadVarU32();
                const std::span<const uint8_t> bytes = reader.ReadBytes(size);
                if (reader.IsFailed())
                    return false;
                data = std::make_unique<VoxelChunk>();
                std::string error;
                if (!VoxelChunk::Decode(bytes, *data, error))
                {
                    VOXEL_NET_REPORT(Error, "Voxel network: chunk ({}, {}, {}) from the server is unreadable: {}", position.x, position.y, position.z, error);
                    return false;
                }
            }
            else if (present != 0)
                return false;
            chunks.emplace_back(position, std::move(data)); // (null: what the generator makes)
            positions.push_back(position);
        }
        if (!reader.IsAtEnd())
            return false;
        glm::ivec3 lo, hi;
        const VoxelSceneWorld::EditResult result = world.ReplaceChunks(std::move(chunks), lo, hi);
        if (!result.Brush.ChangedChunks.empty() || !result.Brush.LoadedChunks.empty())
            m_Host.VoxelWorldEdited(result, lo, hi);
        m_Stats.ChunksReceived += count;
        for (const glm::ivec3& position : positions)
            m_Requested.erase(ChunkKey(position));
        // The server's chunks hold every edit it confirmed; ours still pending go on top again.
        Reapply(positions, world);
        if (replacedOut)
            *replacedOut = std::move(positions);
        return true;
    }

    bool VoxelNetSync::ReceiveWorldState(NoxNet::NetReader& reader, VoxelSceneWorld& world)
    {
        const uint32_t sequence = reader.ReadU32();
        const bool last = reader.ReadBool();
        const uint32_t count = reader.ReadVarU32();
        if (count > MaxChunksPerMessage * 64)
            return false;
        std::vector<std::pair<glm::ivec3, uint64_t>> hashes;
        hashes.reserve(count);
        for (uint32_t i = 0; i < count && !reader.IsFailed(); ++i)
        {
            const glm::ivec3 chunk = ReadChunk(reader);
            hashes.emplace_back(chunk, reader.ReadU64());
        }
        if (!reader.IsAtEnd())
            return false;
        m_LastSequence = sequence;
        m_Stats.Sequence = sequence;
        Compare(hashes, world);
        if (last && !m_Synchronized)
        {
            m_Synchronized = true;
            VOXEL_NET_REPORT(Info, "Voxel network: the server's voxel world arrived (edit {}; {} chunks received, {} differed from the ones built here)",
                          sequence, m_Stats.ChunksReceived, m_Stats.HashMismatches);
        }
        return true;
    }

    bool VoxelNetSync::ReceivePlace(NoxNet::NetReader& reader, VoxelSceneWorld& world)
    {
        std::vector<std::pair<glm::ivec3, MaterialId>> voxels;
        uint32_t count = 0;
        if (!ReadVoxelList(reader, world, voxels, count))
            return false;
        // The voxels the server placed (a piece settled); this machine's pending brushes go on top again.
        glm::ivec3 lo, hi;
        VoxelSceneWorld::EditResult result = world.SetVoxels(voxels, lo, hi);
        if (result.Brush.ChangedChunks.empty() && result.Brush.LoadedChunks.empty())
            return true;
        result.ChangedMin = lo;
        result.ChangedMax = hi;
        m_Host.VoxelWorldEdited(result, lo, hi);
        ++m_Stats.Applied;
        std::vector<glm::ivec3> chunks = result.Brush.ChangedChunks;
        chunks.insert(chunks.end(), result.Brush.LoadedChunks.begin(), result.Brush.LoadedChunks.end());
        Reapply(chunks, world);
        return true;
    }

    bool VoxelNetSync::ReadVoxelList(NoxNet::NetReader& reader, VoxelSceneWorld& world, std::vector<std::pair<glm::ivec3, MaterialId>>& voxels,
                                     uint32_t& count)
    {
        const uint32_t paletteCount = reader.ReadVarU32();
        if (paletteCount > 4096)
            return false;
        std::vector<MaterialId> palette;
        for (uint32_t i = 0; i < paletteCount && !reader.IsFailed(); ++i)
        {
            const std::string name = reader.ReadString(MaxMaterialName);
            const MaterialId id = world.MaterialTable().Find(name);
            if (id == Air)
                VOXEL_NET_REPORT(Warning, "Voxel network: no voxel material '{}' here for a voxel the server set", name);
            palette.push_back(id);
        }
        count = reader.ReadVarU32();
        if (count > MaxChunksPerMessage * 64)
            return false;
        voxels.reserve(count);
        for (uint32_t i = 0; i < count && !reader.IsFailed(); ++i)
        {
            const glm::ivec3 voxel = ReadChunk(reader);
            const uint32_t index = reader.ReadVarU32();
            if (index >= palette.size())
                return false;
            if (palette[index] != Air)
                voxels.emplace_back(voxel, palette[index]);
        }
        return reader.IsAtEnd();
    }

    bool VoxelNetSync::ReceiveReveal(NoxNet::NetReader& reader, VoxelSceneWorld& world)
    {
        std::vector<std::pair<glm::ivec3, MaterialId>> voxels;
        uint32_t count = 0;
        if (!ReadVoxelList(reader, world, voxels, count))
            return false;
        // The secret voxels as the server has them; this machine's pending brushes go on top again (one may have dug one already).
        glm::ivec3 lo, hi;
        const VoxelSceneWorld::EditResult result = world.SetVoxels(voxels, lo, hi);
        m_Stats.Revealed += count;
        if (result.Brush.ChangedChunks.empty() && result.Brush.LoadedChunks.empty())
            return true;
        m_Host.VoxelWorldEdited(result, lo, hi);
        std::vector<glm::ivec3> chunks = result.Brush.ChangedChunks;
        chunks.insert(chunks.end(), result.Brush.LoadedChunks.begin(), result.Brush.LoadedChunks.end());
        Reapply(chunks, world);
        return true;
    }

    void VoxelNetSync::Compare(const std::vector<std::pair<glm::ivec3, uint64_t>>& hashes, VoxelSceneWorld& world)
    {
        for (const auto& [chunk, hash] : hashes)
        {
            // A chunk a pending brush reaches is compared when the server answers that brush (its hash then includes it).
            if (PendingReaches(chunk) || m_Requested.contains(ChunkKey(chunk)))
                continue;
            const VoxelChunk* data = world.World()->Find(chunk);
            if (data && data->Hash() == hash)
                continue;
            if (!data && world.Desc().Streaming)
                continue; // (an endless world: not streamed in here yet -- generated when it is, its edits come as brushes)
            ++m_Stats.HashMismatches;
            m_Requested.insert(ChunkKey(chunk));
            m_ToRequest.push_back(chunk);
        }
        RequestChunks();
    }

    void VoxelNetSync::RequestChunks()
    {
        while (!m_ToRequest.empty())
        {
            const size_t count = std::min(m_ToRequest.size(), MaxChunksPerMessage);
            NoxNet::NetWriter writer(8 + count * 12);
            writer.WriteU8(static_cast<uint8_t>(VoxelNetMessage::ChunkRequest));
            writer.WriteVarU32(static_cast<uint32_t>(count));
            for (size_t i = 0; i < count; ++i)
                WriteChunk(writer, m_ToRequest[i]);
            m_ToRequest.erase(m_ToRequest.begin(), m_ToRequest.begin() + static_cast<std::ptrdiff_t>(count));
            Send(0, writer);
        }
    }

    void VoxelNetSync::Reapply(const std::vector<glm::ivec3>& chunks, VoxelSceneWorld& world)
    {
        if (m_Pending.empty() || chunks.empty())
            return;
        ankerl::unordered_dense::set<uint64_t> keys;
        for (const glm::ivec3& chunk : chunks)
            keys.insert(ChunkKey(chunk));
        auto inSet = [&keys](const glm::ivec3& chunk) { return keys.contains(ChunkKey(chunk)); };
        for (const Pending& pending : m_Pending)
            ApplyHere(pending.Brush, world, inSet);
    }
}

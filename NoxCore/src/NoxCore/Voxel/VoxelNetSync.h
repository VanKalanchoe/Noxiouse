#pragma once
// Voxel edits in multiplayer (docs/Voxel_Plan_2026-11.md §1 Edits, §3a; VX5 part 3). Every machine builds the scene's world itself (the
// same seed, generator and saved edits give the same voxels); during the game only edits travel, as brush operations, and chunks only
// where a machine's copy differs from the server's.
//
//   client                                           server
//   VoxelWorld.Apply(brush): applied at once     -->  EditRequest: checked (reach from the client's own entities, size, rate,
//   (predicted), remembered as pending                 material); applied, numbered, sent to every client:
//                                                <--  Edit: the brush, who asked, and the hashes of the chunks it reached
//   own edit: forgotten (applied already);             -- or, refused --
//   another's: applied; then every listed chunk  <--  Reject: why, and the chunks it reached as the server has them (the
//   no pending brush reaches is compared:              client puts them in and applies its other pending brushes again)
//   ChunkRequest for those that differ           -->
//                                                <--  Chunks: those chunks, encoded (VoxelChunk::Encode)
//   joining:                                     <--  Chunks (every chunk the game edited so far), then WorldState: the edit
//                                                     number and every chunk's hash (in pieces) -- a client whose generated chunks
//                                                     differ (another compiler or CPU) asks for them
//
// Messages travel reliably and in order (one lane), so a chunk the server sends is its state after every edit the client has seen.
// The transport is the caller's (the engine's NetReplication: message types from FirstMessage, NoxNet hands them up unchanged); this
// class only reads and writes the messages' bytes, so tests drive a server and clients directly.

#include "VoxelSceneWorld.h"

#include <NoxNet/NetBuffer.h>

#include <ankerl/unordered_dense.h>

#include <cstdint>
#include <deque>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace Nox::Voxel
{
    // The message types (after NoxNet's own 32-36: the engine's message layer starts at 64).
    enum class VoxelNetMessage : uint8_t
    {
        EditRequest = 64,  // client -> server
        Edit = 65,         // server -> clients
        Reject = 66,       // server -> the requesting client
        WorldState = 67,   // server -> a joining client
        ChunkRequest = 68, // client -> server
        Chunks = 69,       // server -> client
        Reveal = 70,       // server -> clients: secret voxels that became public (exposed near a player, §3b)
    };
    constexpr uint8_t VoxelNetFirstMessage = 64, VoxelNetLastMessage = 70;

    // What the server allows a client's brushes (the Voxel World component's fields). 0: no limit.
    struct VoxelNetLimits
    {
        float ReachMeters = 8.0f;     // the brush's centre within this of one of the client's own entities
        float MaxSizeMeters = 3.0f;   // the brush's reach from its centre (radius or half size, noise included)
        float EditsPerSecond = 15.0f; // sustained; twice that in a burst
        // The secret layer (§3b): the clients generate the public layer only (VoxelWorld::SetSecretLayer(false)); the server keeps its
        // secret voxels (ores) out of the hashes and chunks it sends and reveals one once it is exposed (air beside it) -- by an edit,
        // or within RevealDistanceMeters of a client's own entity. Off: every machine generates everything.
        bool HideSecretLayer = false;
        float RevealDistanceMeters = 32.0f;
    };

    // What the sync edits: the scene's world (its own copy), and where a client's entities are.
    class IVoxelNetHost
    {
    public:
        virtual ~IVoxelNetHost() = default;
        // The ready world this machine edits (made its own copy first); null while none is built.
        virtual VoxelSceneWorld* EditableVoxelWorld() = 0;
        // The world changed (a brush, or chunks replaced): the collision follows. `lo` / `hi`: the voxel box it covers.
        virtual void VoxelWorldEdited(const VoxelSceneWorld::EditResult& result, const glm::ivec3& lo, const glm::ivec3& hi) = 0;
        // Server: where client `client`'s entities are, in world units (the reach check; none: its brushes are refused).
        virtual void ClientPositions(uint32_t client, std::vector<glm::dvec3>& positions) = 0;
        // World units per metre (WorldUnits; tests use 100).
        virtual double UnitsPerMeter() const = 0;
        // What the sync has to say (the engine's log).
        enum class Level : uint8_t { Info, Warning, Error };
        virtual void Report(Level level, const std::string& text) = 0;
    };

    class VoxelNetSync
    {
    public:
        enum class Role : uint8_t { Server, Client };
        // `send(to, message)`: one message to a client (the server; `to` is the client id) or to the server (a client; `to` is 0).
        using SendFunction = std::function<void(uint32_t to, std::span<const uint8_t> message)>;
        VoxelNetSync(Role role, IVoxelNetHost& host, SendFunction send);

        Role GetRole() const { return m_Role; }
        void SetLimits(const VoxelNetLimits& limits) { m_Limits = limits; }
        const VoxelNetLimits& GetLimits() const { return m_Limits; }
        // Client: its own id (the server's Welcome): how it recognises its own edits.
        void SetLocalClient(uint32_t client) { m_LocalClient = client; }

        // A brush this machine's game applies (scripts). Server: applied and sent to every client. Client: applied at once (predicted)
        // and sent to the server, corrected if the server refuses it or ends up with other voxels. `material`: Add / Paint (by name).
        // Returns what was applied here; `refused` says why nothing was (a client before the server's world arrived, a brush over
        // the limits).
        VoxelSceneWorld::EditResult Apply(const VoxelBrush& brush, const std::string& material, std::string* refused = nullptr);

        // A message of this layer (its type byte read already: VoxelNetFirstMessage .. VoxelNetLastMessage). False: malformed (the
        // caller drops the connection). Messages that need the world wait while it is being built (Update applies them).
        bool OnMessage(uint32_t from, uint8_t type, NoxNet::NetReader& reader);
        // Server: a client joined (it gets the edited chunks and the hashes once the world is ready) / left.
        void OnClientJoined(uint32_t client);
        void OnClientLeft(uint32_t client);
        // Once a frame: what waited for the world.
        void Update();

        // Client: the server's world arrived (edits can be made from now on).
        bool IsSynchronized() const { return m_Synchronized; }
        size_t PendingCount() const { return m_Pending.size(); }

        struct Stats
        {
            uint32_t Sequence = 0;          // edits the server applied this game (client: the last one received)
            uint64_t Applied = 0;           // brushes applied here (own and others')
            uint64_t Rejected = 0;          // server: brushes refused; client: own brushes the server refused
            uint64_t ChunksSent = 0;        // server
            uint64_t ChunksReceived = 0;    // client
            uint64_t HashMismatches = 0;    // client: chunks that differed from the server's
            uint64_t BytesSent = 0;
            uint64_t BytesReceived = 0;
            uint64_t SecretVoxels = 0;      // server: secret voxels not revealed yet
            uint64_t Revealed = 0;          // server: sent; client: received
            std::string LastRejection;
        };
        const Stats& GetStats() const { return m_Stats; }

        // Server: the secret voxels of every loaded chunk worked out (done before the first client is served; tests call it).
        void PrepareSecrets();
        static constexpr size_t MaxChunksPerMessage = 64;        // requests, hashes are sent in pieces of this many x 64
        static constexpr size_t MaxChunkBytesPerMessage = 256 * 1024; // chunk messages are cut before this

    private:
        struct Pending
        {
            uint32_t Request = 0;
            VoxelBrush Brush;
            std::string Material;
            glm::ivec3 ChunkMin{ 0 }, ChunkMax{ 0 };
        };
        struct ServerClient
        {
            double Tokens = 0.0;
            double LastRefill = 0.0;
            double ChunkTokens = 0.0; // chunk requests: at most 256 chunks a second
            bool Synchronized = false;
        };
        struct SecretVoxel
        {
            uint32_t Index = 0;      // x + 64 (y + 64 z) in its chunk
            MaterialId Public = Air; // what the clients generated there
            MaterialId Secret = Air; // what the server has
            bool Exposed = false;    // an air voxel beside it (26 neighbours; unloaded chunks count as solid)
        };
        struct Queued
        {
            uint32_t From = 0;
            uint8_t Type = 0;
            std::vector<uint8_t> Bytes;
        };

        // Server
        bool ReceiveEditRequest(uint32_t from, NoxNet::NetReader& reader);
        bool ReceiveChunkRequest(uint32_t from, NoxNet::NetReader& reader);
        std::string Check(uint32_t client, const VoxelBrush& brush, const std::string& material, VoxelSceneWorld& world);
        void SendWorld(uint32_t client, VoxelSceneWorld& world);
        void SendChunks(uint32_t client, const std::vector<glm::ivec3>& chunks, VoxelSceneWorld& world);
        uint64_t ChunkHash(const VoxelSceneWorld& world, const glm::ivec3& chunk);
        // The secret layer (server, HideSecretLayer).
        void EnsureSecrets(VoxelSceneWorld& world, const std::vector<glm::ivec3>* chunks = nullptr);
        std::unique_ptr<VoxelChunk> PublicView(const VoxelSceneWorld& world, const glm::ivec3& chunk) const; // null: no secrets in it
        void UpdateExposure(const VoxelSceneWorld& world, const glm::ivec3& lo, const glm::ivec3& hi);
        void SettleSecrets(const VoxelBrush& brush);
        void QueueReveals(const glm::ivec3& lo, const glm::ivec3& hi, const std::vector<glm::dvec3>* near, double radiusVoxels);
        void FlushReveals(VoxelSceneWorld& world);
        void Broadcast(std::span<const uint8_t> message);
        // Client
        bool Process(uint8_t type, NoxNet::NetReader& reader, VoxelSceneWorld& world);
        bool ReceiveEdit(NoxNet::NetReader& reader, VoxelSceneWorld& world);
        bool ReceiveReject(NoxNet::NetReader& reader, VoxelSceneWorld& world);
        bool ReceiveChunks(NoxNet::NetReader& reader, VoxelSceneWorld& world, std::vector<glm::ivec3>* replaced = nullptr);
        bool ReceiveWorldState(NoxNet::NetReader& reader, VoxelSceneWorld& world);
        bool ReceiveReveal(NoxNet::NetReader& reader, VoxelSceneWorld& world);
        void Compare(const std::vector<std::pair<glm::ivec3, uint64_t>>& hashes, VoxelSceneWorld& world);
        void RequestChunks();
        bool PendingReaches(const glm::ivec3& chunk) const;
        void Reapply(const std::vector<glm::ivec3>& chunks, VoxelSceneWorld& world);
        // Both
        VoxelSceneWorld::EditResult ApplyHere(const VoxelBrush& brush, VoxelSceneWorld& world,
                                              const std::function<bool(const glm::ivec3&)>& only = {});
        void Send(uint32_t to, const NoxNet::NetWriter& writer);

        Role m_Role;
        IVoxelNetHost& m_Host;
        SendFunction m_Send;
        VoxelNetLimits m_Limits;
        uint32_t m_LocalClient = 0;
        Stats m_Stats;
        // Server
        uint32_t m_Sequence = 0;
        ankerl::unordered_dense::map<uint32_t, ServerClient> m_Clients;
        std::vector<uint32_t> m_WaitingJoins;               // joined before the world was ready
        ankerl::unordered_dense::set<uint64_t> m_Touched;   // chunks this game's edits changed or loaded (what a joining client gets)
        ankerl::unordered_dense::map<uint64_t, uint64_t> m_Hashes; // chunk -> its (public view's) hash (dropped when it changes)
        ankerl::unordered_dense::map<uint64_t, std::vector<SecretVoxel>> m_Secrets; // chunk -> its secret voxels not revealed yet
        ankerl::unordered_dense::set<uint64_t> m_SecretsKnown;     // chunks whose secret voxels were worked out
        std::vector<std::pair<uint64_t, uint32_t>> m_RevealQueue;  // (chunk key, index) to reveal at the next FlushReveals
        double m_NextRevealScan = 0.0;
        // Client
        bool m_Synchronized = false;
        uint32_t m_NextRequest = 1;
        uint32_t m_LastSequence = 0;
        std::deque<Pending> m_Pending;
        std::deque<Queued> m_Queue;                          // arrived before the world was ready
        std::vector<glm::ivec3> m_ToRequest;
        ankerl::unordered_dense::set<uint64_t> m_Requested;  // asked for, not yet arrived
    };

    // A brush on the wire (fixed point as it is: the same integers on every machine; the material by name).
    void WriteVoxelBrush(NoxNet::NetWriter& writer, const VoxelBrush& brush, const std::string& material);
    bool ReadVoxelBrush(NoxNet::NetReader& reader, VoxelBrush& brush, std::string& material);
}

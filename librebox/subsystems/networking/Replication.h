#pragma once
// Server-authoritative replication of the instance tree.
//
// The server owns the simulation (scripts and physics) and sends clients the
// replicable instances under Workspace, Lighting and ReplicatedStorage.
//
// - Changes are tracked as they happen (Instance::MarkChanged), so a tick
//   costs time in proportion to what changed, not to the size of the map.
// - Each player only receives parts within ServerConfig::streamRadius of their
//   camera ("streaming"). A part and everything inside it stream together.
// - Moving parts go over the unreliable channel; the first and last move of
//   each burst go reliably so nothing comes to rest out of place.
// - New players are sent what they need at a capped rate per tick, so a
//   large map doesn't swamp them.
// - Clients render a little in the past and interpolate between snapshots.
#include "bootstrap/instances/Part.h"
#include "core/datatypes/Vector3Game.h"
#include "subsystems/networking/NetTransport.h"
#include "subsystems/networking/Protocol.h"

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct Workspace;

namespace net {

struct ServerConfig {
    uint16_t port{DEFAULT_PORT};
    size_t maxPlayers{32};
    // Players receive parts within this many studs of their camera. 0 or less
    // sends every part to every player.
    float streamRadius{1024.0f};
};

class ReplicationServer {
public:
    ReplicationServer();
    ~ReplicationServer();
    ReplicationServer(const ReplicationServer&) = delete;
    ReplicationServer& operator=(const ReplicationServer&) = delete;

    bool Start(const ServerConfig& config);
    // Tells every player the server is shutting down, then disconnects them.
    void Stop();

    // Call once per frame before physics: connects, client messages, leaves.
    // Call SendUpdates after physics and scripts so players get fresh state.
    void ReceiveAndApply(Workspace& workspace);
    void SendUpdates(Workspace& workspace, double now);

    // A windowed server is also a player: it gets an avatar and can fire.
    void SetHostView(Workspace& workspace, const Vector3Game& position, const Vector3Game& look);
    void Fire(Workspace& workspace, const Vector3Game& origin, const Vector3Game& direction);

    size_t PlayerCount() const;

private:
    // How a player appears to others: a sphere at their camera with an arrow
    // (shaft + tip) pointing where they look.
    struct Avatar {
        std::shared_ptr<Part> body;
        std::shared_ptr<Part> shaft;
        std::shared_ptr<Part> tip;

        bool Exists() const { return body && body->Alive; }
        void Place(const Vector3Game& position, const Vector3Game& look);
        void Destroy();
    };

    // One replicated instance, indexed by its NetId.
    struct Entry {
        std::shared_ptr<Instance> instance; // null: free slot
        // NetId of the stream unit (the outermost part containing this
        // instance), or 0 if it is sent to every player regardless of distance.
        uint32_t unit{0};
        bool isRoot{false};
        // Grid placement; only used when this entry is a stream unit.
        bool inGrid{false};
        bool large{false};
        int64_t cell{0};
        uint32_t movedTick{0};     // last tick its CFrame changed
        uint32_t prevMovedTick{0}; // the change before that
    };

    struct Client {
        PeerId peer{0};
        bool ready{false};    // said Hello with our protocol version
        bool welcomed{false};
        Avatar avatar;
        Vector3Game focus{0.0f, 8.0f, 0.0f};
        std::vector<uint8_t> known;           // by NetId: 1 if the client has it
        std::unordered_set<uint32_t> units;   // stream units in range
        std::deque<uint32_t> pending;         // to create when the budget allows
        double nextStreamCheck{0.0};
        ByteWriter reliable;
        ByteWriter reliableMoves;   // Transforms entries for the reliable stream
        uint32_t reliableMoveCount{0};
        ByteWriter unreliableMoves; // Transforms entries for the next unreliable packet
        uint32_t unreliableMoveCount{0};
    };

    static void OnInstanceChanged(Instance& instance);

    // Instance tree bookkeeping
    bool InReplicatedTree(const Instance& instance) const;
    uint32_t Register(const std::shared_ptr<Instance>& instance);
    void Unregister(uint32_t id);
    uint32_t ComputeUnit(const Instance& instance) const;
    void RecomputeUnits(Instance& top);
    void UpdateGrid(uint32_t id);
    void RemoveFromGrid(uint32_t id);
    float UnitRadius(const Instance& instance) const;
    void ProcessStructure();
    void ProcessChanges();

    // Per-client sending
    bool Knows(const Client& client, uint32_t id) const;
    void SetKnown(Client& client, uint32_t id, bool known);
    bool Desired(const Client& client, uint32_t id) const;
    bool InRange(const Client& client, uint32_t unitId, float radius) const;
    bool SendCreate(Client& client, uint32_t id, int depth = 0);
    void SendSubtree(Client& client, Instance& instance);
    void SendDestroy(Client& client, uint32_t id);
    void ForgetSubtree(Client& client, Instance& instance);
    void Reconcile(Client& client, uint32_t id);
    void Welcome(Client& client);
    void UpdateStreaming(Client& client, double now);
    void DrainPending(Client& client);
    void AddMove(Client& client, uint32_t id, bool reliable);
    void FlushClient(Client& client);
    void Kick(Client& client, const std::string& reason);
    void HandleMessage(Client& client, Workspace& workspace, const std::vector<uint8_t>& data);
    void LogStats(double now);

    Avatar CreateAvatar(Workspace& workspace, const std::string& name);

    ServerConfig config_;
    NetHost host_;
    bool running_{false};
    uint32_t tick_{0};
    double nextTick_{0.0};
    double nextStatsLog_{0.0};

    std::vector<Entry> entries_{1}; // [0] is never used: 0 means "no id"
    std::vector<uint32_t> freeIds_;
    size_t liveEntries_{0};
    std::vector<std::shared_ptr<Instance>> roots_;
    std::vector<size_t> rootConnections_;

    std::vector<std::weak_ptr<Instance>> touched_; // added to or removed from the tree
    std::vector<std::weak_ptr<Instance>> changed_; // MarkChanged since last tick
    std::vector<uint32_t> created_;
    std::vector<uint32_t> reparented_;
    std::vector<uint32_t> moved_;
    std::vector<uint32_t> movedLastTick_;

    std::unordered_map<int64_t, std::vector<uint32_t>> grid_;
    std::vector<uint32_t> largeUnits_; // bigger than a grid cell: checked every time

    std::unordered_map<PeerId, Client> clients_;
    std::deque<std::weak_ptr<Part>> projectiles_;
    Avatar hostAvatar_;
    uint32_t avatarsCreated_{0};
};

class ReplicationClient {
public:
    bool Connect(const std::string& hostName, uint16_t port, uint32_t timeoutMs);
    bool IsConnected() const { return host_.IsConnected(); }

    // Call once per frame: applies server messages, moves replicated parts
    // along their interpolated paths and sends this client's camera.
    void Update(Workspace& workspace, double now, double dt,
                const Vector3Game& cameraPosition, const Vector3Game& cameraLook);
    void Fire(const Vector3Game& origin, const Vector3Game& direction);

private:
    struct Sample {
        double time;
        CFrame cframe;
    };
    struct Replica {
        std::shared_ptr<Instance> instance;
        BasePart* part{nullptr};
        uint32_t lastTick{0};
        Sample samples[4];
        int sampleCount{0};
        bool animating{false};
    };

    bool Apply(Workspace& workspace, const std::vector<uint8_t>& packet, double now);
    Instance* Find(uint32_t id);
    void DestroyReplica(uint32_t id);
    void ApplyTransform(uint32_t id, uint32_t tick, const CFrame& cframe);
    void UpdateClock(uint32_t tick, double now);
    void Animate(double now);

    NetHost host_;
    std::unordered_map<uint32_t, Replica> replicas_;
    std::unordered_set<uint32_t> ownAvatarIds_;
    std::vector<uint32_t> animating_;
    double clockOffset_{0.0}; // server time minus local time
    bool haveClock_{false};
    bool welcomed_{false};
    double nextInputSend_{0.0};
    bool reportedDisconnect_{false};
};

} // namespace net

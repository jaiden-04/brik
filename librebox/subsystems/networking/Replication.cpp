#include "subsystems/networking/Replication.h"

#include "bootstrap/Game.h"
#include "bootstrap/instances/Part.h"
#include "bootstrap/instances/Workspace.h"
#include "bootstrap/services/Service.h"
#include "core/logging/Logging.h"
#include "subsystems/networking/PropertyCodec.h"

#include <algorithm>
#include <cmath>

namespace net {

namespace {

constexpr const char* ROOT_SERVICES[] = {"Workspace", "Lighting", "ReplicatedStorage"};

// Streaming
constexpr float GRID_CELL = 128.0f;          // studs
constexpr float STREAM_OUT_FACTOR = 1.25f;   // leave range at 1.25x the radius, so edges don't flicker
constexpr double STREAM_CHECK_SECONDS = 0.25;

// Budgets
constexpr size_t CREATE_BUDGET_BYTES = 24 * 1024;   // per player per tick (~720 KB/s) while joining
constexpr size_t UNRELIABLE_PACKET_BYTES = 1100;    // stays under a typical 1200-byte UDP payload
constexpr int MAX_TREE_DEPTH = 256;

// Client interpolation
constexpr double INTERPOLATION_DELAY = 0.1;  // render this far behind the newest snapshot
constexpr double SETTLE_SECONDS = 0.5;       // stop animating a part this long after its last move
constexpr float SNAP_DISTANCE = 30.0f;       // farther jumps are teleports, not motion
constexpr double INPUT_SEND_SECONDS = 1.0 / 20.0;

// Demo avatar and projectiles
constexpr size_t MAX_PROJECTILES = 200;
constexpr float PROJECTILE_SPEED = 120.0f;
constexpr float AVATAR_DIAMETER = 2.5f;
constexpr float ARROW_LENGTH = 2.0f;
constexpr float ARROW_THICKNESS = 0.35f;
constexpr float ARROW_TIP_SIZE = 0.8f;
const Color3 ARROW_COLOR{1.0f, 1.0f, 1.0f};

ReplicationServer* activeServer = nullptr;

bool IsBasePart(const Instance& instance) {
    return instance.Class == InstanceClass::Part;
}

bool IsFinite(const Vector3Game& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

float Length(const Vector3Game& v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

Vector3Game Normalized(const Vector3Game& v, const Vector3Game& fallback) {
    float length = Length(v);
    if (length < 1e-4f) return fallback;
    return Vector3Game{v.x / length, v.y / length, v.z / length};
}

Vector3Game Along(const Vector3Game& origin, const Vector3Game& direction, float distance) {
    return Vector3Game{origin.x + direction.x * distance, origin.y + direction.y * distance,
                       origin.z + direction.z * distance};
}

// Frame centred at `centre` whose local Z axis (the axis Size.Z scales) is `direction`.
CFrame FacingFrame(const Vector3Game& centre, const Vector3Game& direction) {
    return CFrame::lookAt(centre, Along(centre, direction, 1.0f));
}

int64_t CellKey(float x, float z) {
    auto cx = static_cast<int32_t>(std::floor(x / GRID_CELL));
    auto cz = static_cast<int32_t>(std::floor(z / GRID_CELL));
    return (static_cast<int64_t>(cx) << 32) | static_cast<uint32_t>(cz);
}

std::shared_ptr<Part> NewPart() {
    return std::dynamic_pointer_cast<Part>(Instance::New("Part"));
}

void WriteTransformEntry(ByteWriter& out, uint32_t id, const BasePart& part) {
    out.PutVar(id);
    out.PutCFrame(part.CF.R, part.CF.p.x, part.CF.p.y, part.CF.p.z);
}

void WriteTransformsMessage(ByteWriter& out, uint32_t tick, uint32_t count, const ByteWriter& entries) {
    out.PutType(MessageType::Transforms);
    out.Put(tick);
    out.PutVar(count);
    out.Append(entries);
}

template <class Fn>
void ForEachInSubtree(Instance& instance, const Fn& fn) {
    fn(instance);
    for (const auto& child : instance.Children) {
        if (child) ForEachInSubtree(*child, fn);
    }
}

} // namespace

// ============================== server ==============================

ReplicationServer::ReplicationServer() = default;

ReplicationServer::~ReplicationServer() {
    if (activeServer == this) {
        activeServer = nullptr;
        Instance::changeHook = nullptr;
    }
}

bool ReplicationServer::Start(const ServerConfig& config) {
    config_ = config;
    if (!host_.Listen(config.port, config.maxPlayers)) {
        LOGE("Server: could not listen on UDP port %u (already in use?)", static_cast<unsigned>(config.port));
        return false;
    }

    activeServer = this;
    Instance::changeHook = &ReplicationServer::OnInstanceChanged;

    for (const char* name : ROOT_SERVICES) {
        auto service = Service::Get(name);
        if (!service) continue;
        roots_.push_back(service);
        uint32_t id = Register(service);
        entries_[id].isRoot = true;

        // Everything already under the root, then whatever arrives later.
        for (const auto& descendant : service->GetDescendants()) touched_.push_back(descendant);
        auto touch = [this](const std::shared_ptr<Instance>& instance) { touched_.push_back(instance); };
        rootConnections_.push_back(service->OnDescendantAdded(touch));
        rootConnections_.push_back(service->OnDescendantRemoved(touch));
    }

    running_ = true;
    if (config.streamRadius > 0.0f) {
        LOGI("Server: listening on UDP port %u (max %zu players, streaming radius %.0f studs)",
             static_cast<unsigned>(config.port), config.maxPlayers, config.streamRadius);
    } else {
        LOGI("Server: listening on UDP port %u (max %zu players, streaming off)",
             static_cast<unsigned>(config.port), config.maxPlayers);
    }
    return true;
}

void ReplicationServer::Stop() {
    if (!running_) return;
    running_ = false;
    for (auto& [_, client] : clients_) {
        if (!client.ready) continue;
        client.reliable.PutType(MessageType::Kick);
        client.reliable.PutString("The server is shutting down");
        host_.Send(client.peer, client.reliable.buffer, Channel::Reliable);
        client.reliable.Clear();
    }
    host_.Shutdown(1000);
    clients_.clear();

    for (size_t i = 0; i < roots_.size(); ++i) {
        roots_[i]->Disconnect(rootConnections_[2 * i]);
        roots_[i]->Disconnect(rootConnections_[2 * i + 1]);
    }
    if (activeServer == this) {
        activeServer = nullptr;
        Instance::changeHook = nullptr;
    }
    LOGI("Server: stopped");
}

size_t ReplicationServer::PlayerCount() const {
    size_t count = 0;
    for (const auto& [_, client] : clients_) count += client.ready ? 1 : 0;
    return count;
}

void ReplicationServer::OnInstanceChanged(Instance& instance) {
    if (activeServer) activeServer->changed_.push_back(instance.weak_from_this());
}

// ---------------- instance tree bookkeeping ----------------

bool ReplicationServer::InReplicatedTree(const Instance& instance) const {
    if (!instance.Alive) return false;
    const Instance* current = &instance;
    for (int depth = 0; current && depth < MAX_TREE_DEPTH; ++depth) {
        for (const auto& root : roots_) {
            if (root.get() == current) return true;
        }
        if (!IsReplicable(current->Class)) return false;
        auto parent = current->Parent.lock();
        current = parent.get();
    }
    return false;
}

uint32_t ReplicationServer::ComputeUnit(const Instance& instance) const {
    if (config_.streamRadius <= 0.0f) return 0;
    // The outermost part in the chain of parts that ends at this instance.
    uint32_t unit = 0;
    const Instance* current = &instance;
    for (int depth = 0; current && depth < MAX_TREE_DEPTH; ++depth) {
        if (IsBasePart(*current)) unit = current->NetId;
        else if (unit != 0) break; // a non-part above the parts: the chain ends
        auto parent = current->Parent.lock();
        current = parent.get();
    }
    return unit;
}

uint32_t ReplicationServer::Register(const std::shared_ptr<Instance>& instance) {
    if (instance->NetId != 0) return instance->NetId;

    // Parents first, so units and Create messages can refer to them.
    if (auto parent = instance->Parent.lock()) {
        bool isRoot = std::find(roots_.begin(), roots_.end(), instance) != roots_.end();
        if (!isRoot && parent->NetId == 0) Register(parent);
    }

    uint32_t id;
    if (!freeIds_.empty()) {
        id = freeIds_.back();
        freeIds_.pop_back();
    } else {
        id = static_cast<uint32_t>(entries_.size());
        entries_.emplace_back();
    }
    instance->NetId = id;
    instance->ChangedProps = 0;
    ++liveEntries_;

    Entry& entry = entries_[id];
    entry = Entry{};
    entry.instance = instance;
    entry.unit = ComputeUnit(*instance);
    if (entry.unit == id) UpdateGrid(id);
    created_.push_back(id);
    return id;
}

void ReplicationServer::Unregister(uint32_t id) {
    Entry& entry = entries_[id];
    if (!entry.instance || entry.isRoot) return;
    for (auto& [_, client] : clients_) {
        if (Knows(client, id)) SendDestroy(client, id);
        client.units.erase(id);
    }
    RemoveFromGrid(id);
    entry.instance->NetId = 0;
    entry.instance->ChangedProps = 0;
    entry = Entry{};
    freeIds_.push_back(id);
    --liveEntries_;
}

float ReplicationServer::UnitRadius(const Instance& instance) const {
    if (!IsBasePart(instance)) return 0.0f;
    const auto& size = static_cast<const BasePart&>(instance).Size;
    return 0.5f * std::sqrt(size.x * size.x + size.y * size.y + size.z * size.z);
}

void ReplicationServer::UpdateGrid(uint32_t id) {
    Entry& entry = entries_[id];
    if (!entry.instance || entry.unit != id) return;
    const auto& part = static_cast<const BasePart&>(*entry.instance);
    bool large = UnitRadius(part) > GRID_CELL;
    int64_t cell = CellKey(part.CF.p.x, part.CF.p.z);
    if (entry.inGrid && entry.large == large && (large || entry.cell == cell)) return;

    RemoveFromGrid(id);
    entry.inGrid = true;
    entry.large = large;
    entry.cell = cell;
    if (large) largeUnits_.push_back(id);
    else grid_[cell].push_back(id);
}

void ReplicationServer::RemoveFromGrid(uint32_t id) {
    Entry& entry = entries_[id];
    if (!entry.inGrid) return;
    auto& list = entry.large ? largeUnits_ : grid_[entry.cell];
    auto it = std::find(list.begin(), list.end(), id);
    if (it != list.end()) {
        *it = list.back();
        list.pop_back();
    }
    if (!entry.large && list.empty()) grid_.erase(entry.cell);
    entry.inGrid = false;
}

void ReplicationServer::RecomputeUnits(Instance& top) {
    ForEachInSubtree(top, [this](Instance& instance) {
        uint32_t id = instance.NetId;
        if (id == 0 || id >= entries_.size() || !entries_[id].instance) return;
        Entry& entry = entries_[id];
        uint32_t unit = ComputeUnit(instance);
        if (unit == entry.unit) return;
        if (entry.unit == id) RemoveFromGrid(id);
        entry.unit = unit;
        if (unit == id) UpdateGrid(id);
    });
}

void ReplicationServer::ProcessStructure() {
    if (touched_.empty()) return;
    std::vector<std::weak_ptr<Instance>> touched;
    touched.swap(touched_);
    std::unordered_set<Instance*> seen;
    seen.reserve(touched.size());

    for (const auto& weak : touched) {
        auto instance = weak.lock();
        if (!instance || !seen.insert(instance.get()).second) continue;
        bool inTree = InReplicatedTree(*instance);
        uint32_t id = instance->NetId;
        if (inTree && id == 0) {
            Register(instance);
        } else if (inTree) {
            reparented_.push_back(id);
        } else if (id != 0) {
            Unregister(id);
        }
    }

    for (uint32_t id : reparented_) {
        if (entries_[id].instance) RecomputeUnits(*entries_[id].instance);
    }
}

void ReplicationServer::ProcessChanges() {
    std::vector<std::weak_ptr<Instance>> changed;
    changed.swap(changed_);
    ByteWriter message;

    for (const auto& weak : changed) {
        auto instance = weak.lock();
        if (!instance) continue;
        uint64_t props = instance->ChangedProps;
        instance->ChangedProps = 0;
        uint32_t id = instance->NetId;
        if (id == 0 || props == 0) continue;
        Entry& entry = entries_[id];

        if (props & PropBit(Prop::CFrame)) {
            if (entry.movedTick != tick_) {
                entry.prevMovedTick = entry.movedTick;
                entry.movedTick = tick_;
                moved_.push_back(id);
            }
            if (entry.unit == id) UpdateGrid(id);
        }
        if ((props & PropBit(Prop::Size)) && entry.unit == id) UpdateGrid(id);

        // Everything but CFrame (sent as Transforms) and Attributes goes in one message.
        uint64_t plain = props & ~(PropBit(Prop::CFrame) | PropBit(Prop::Attributes) | PropBit(Prop::Parent));
        if (plain) {
            message.Clear();
            message.PutType(MessageType::Properties);
            message.PutVar(id);
            size_t countAt = message.Size();
            message.Put(uint8_t{0});
            uint8_t count = 0;
            for (int bit = 0; bit < 64; ++bit) {
                if (plain & (uint64_t{1} << bit)) {
                    WriteProp(message, *instance, static_cast<Prop>(bit));
                    ++count;
                }
            }
            message.buffer[countAt] = count;
            for (auto& [_, client] : clients_) {
                if (Knows(client, id)) client.reliable.Append(message);
            }
        }
        if (props & PropBit(Prop::Attributes)) {
            message.Clear();
            message.PutType(MessageType::Attributes);
            message.PutVar(id);
            WriteAttributes(message, *instance);
            for (auto& [_, client] : clients_) {
                if (Knows(client, id)) client.reliable.Append(message);
            }
        }
    }
}

// ---------------- per-client sending ----------------

bool ReplicationServer::Knows(const Client& client, uint32_t id) const {
    return id < client.known.size() && client.known[id] != 0;
}

void ReplicationServer::SetKnown(Client& client, uint32_t id, bool known) {
    if (id >= client.known.size()) {
        if (!known) return;
        client.known.resize(std::max<size_t>(id + 1, entries_.size()), 0);
    }
    client.known[id] = known ? 1 : 0;
}

bool ReplicationServer::Desired(const Client& client, uint32_t id) const {
    if (id >= entries_.size() || !entries_[id].instance) return false;
    uint32_t unit = entries_[id].unit;
    return unit == 0 || client.units.count(unit) != 0;
}

bool ReplicationServer::InRange(const Client& client, uint32_t unitId, float radius) const {
    const Entry& entry = entries_[unitId];
    if (!entry.instance) return false;
    const auto& part = static_cast<const BasePart&>(*entry.instance);
    Vector3Game offset = part.CF.p - client.focus;
    return Length(offset) - UnitRadius(part) <= radius;
}

bool ReplicationServer::SendCreate(Client& client, uint32_t id, int depth) {
    if (Knows(client, id)) return true;
    if (depth > MAX_TREE_DEPTH || id >= entries_.size() || !entries_[id].instance) return false;
    Instance& instance = *entries_[id].instance;
    auto parent = instance.Parent.lock();
    if (!parent || parent->NetId == 0) return false;
    if (!SendCreate(client, parent->NetId, depth + 1)) return false;

    ByteWriter& out = client.reliable;
    out.PutType(MessageType::Create);
    out.PutVar(id);
    out.PutVar(parent->NetId);
    out.PutString(instance.GetClassName());
    out.PutString(instance.Name);
    out.Put(tick_);
    const auto& props = CreationProps(instance.Class);
    out.Put(static_cast<uint8_t>(props.size()));
    for (Prop prop : props) WriteProp(out, instance, prop);
    WriteAttributes(out, instance);
    SetKnown(client, id, true);
    return true;
}

void ReplicationServer::SendSubtree(Client& client, Instance& instance) {
    if (instance.NetId == 0) return; // not replicable (a script, say): skip it and everything under it
    if (!SendCreate(client, instance.NetId)) return;
    for (const auto& child : instance.Children) {
        if (child) SendSubtree(client, *child);
    }
}

void ReplicationServer::SendDestroy(Client& client, uint32_t id) {
    client.reliable.PutType(MessageType::Destroy);
    client.reliable.PutVar(id);
    SetKnown(client, id, false);
}

void ReplicationServer::ForgetSubtree(Client& client, Instance& instance) {
    ForEachInSubtree(instance, [&](Instance& node) {
        if (node.NetId != 0) SetKnown(client, node.NetId, false);
    });
}

void ReplicationServer::Reconcile(Client& client, uint32_t id) {
    Entry& entry = entries_[id];
    if (!entry.instance) return;
    Instance& instance = *entry.instance;
    bool known = Knows(client, id);
    if (!Desired(client, id)) {
        if (known) {
            SendDestroy(client, id);
            ForgetSubtree(client, instance);
        }
        return;
    }
    if (!known) {
        SendSubtree(client, instance);
        return;
    }
    auto parent = instance.Parent.lock();
    if (!parent || !SendCreate(client, parent->NetId)) return;
    client.reliable.PutType(MessageType::Properties);
    client.reliable.PutVar(id);
    client.reliable.Put(uint8_t{1});
    WriteProp(client.reliable, instance, Prop::Parent);
}

void ReplicationServer::Welcome(Client& client) {
    ByteWriter& out = client.reliable;
    out.PutType(MessageType::Welcome);
    out.Put(PROTOCOL_VERSION);
    out.Put(tick_);
    out.Put(static_cast<uint8_t>(roots_.size()));
    for (const auto& root : roots_) {
        out.PutString(root->Name);
        out.PutVar(root->NetId);
        SetKnown(client, root->NetId, true);
    }
    std::vector<uint32_t> own;
    for (const auto& part : {client.avatar.body, client.avatar.shaft, client.avatar.tip}) {
        if (part && part->NetId != 0) own.push_back(part->NetId);
    }
    out.Put(static_cast<uint8_t>(own.size()));
    for (uint32_t id : own) out.PutVar(id);

    // Root services' own properties (Lighting's, for instance).
    for (const auto& root : roots_) {
        const auto& props = CreationProps(root->Class);
        if (props.empty()) continue;
        out.PutType(MessageType::Properties);
        out.PutVar(root->NetId);
        out.Put(static_cast<uint8_t>(props.size()));
        for (Prop prop : props) WriteProp(out, *root, prop);
    }

    // Everything that isn't streamed by distance; streaming adds the rest.
    for (uint32_t id = 1; id < entries_.size(); ++id) {
        const Entry& entry = entries_[id];
        if (entry.instance && !entry.isRoot && entry.unit == 0) client.pending.push_back(id);
    }
    client.welcomed = true;
    client.nextStreamCheck = 0.0;
}

void ReplicationServer::UpdateStreaming(Client& client, double now) {
    if (config_.streamRadius <= 0.0f || now < client.nextStreamCheck) return;
    client.nextStreamCheck = now + STREAM_CHECK_SECONDS;

    const float radius = config_.streamRadius;
    const float outRadius = radius * STREAM_OUT_FACTOR;
    std::unordered_set<uint32_t> inRange;
    inRange.reserve(client.units.size() + 64);
    auto consider = [&](uint32_t id) {
        bool had = client.units.count(id) != 0;
        if (InRange(client, id, had ? outRadius : radius)) inRange.insert(id);
    };

    auto lowX = static_cast<int32_t>(std::floor((client.focus.x - outRadius) / GRID_CELL));
    auto highX = static_cast<int32_t>(std::floor((client.focus.x + outRadius) / GRID_CELL));
    auto lowZ = static_cast<int32_t>(std::floor((client.focus.z - outRadius) / GRID_CELL));
    auto highZ = static_cast<int32_t>(std::floor((client.focus.z + outRadius) / GRID_CELL));
    // Parts reach at most GRID_CELL beyond their own cell; widen by one cell.
    for (int32_t cx = lowX - 1; cx <= highX + 1; ++cx) {
        for (int32_t cz = lowZ - 1; cz <= highZ + 1; ++cz) {
            auto it = grid_.find((static_cast<int64_t>(cx) << 32) | static_cast<uint32_t>(cz));
            if (it == grid_.end()) continue;
            for (uint32_t id : it->second) consider(id);
        }
    }
    for (uint32_t id : largeUnits_) consider(id);

    for (uint32_t id : client.units) {
        if (inRange.count(id) != 0) continue;
        if (Knows(client, id) && entries_[id].instance) {
            SendDestroy(client, id);
            ForgetSubtree(client, *entries_[id].instance);
        }
    }
    for (uint32_t id : inRange) {
        if (client.units.count(id) == 0) client.pending.push_back(id);
    }
    client.units.swap(inRange);
}

void ReplicationServer::DrainPending(Client& client) {
    while (!client.pending.empty() && client.reliable.Size() < CREATE_BUDGET_BYTES) {
        uint32_t id = client.pending.front();
        client.pending.pop_front();
        if (Knows(client, id) || !Desired(client, id)) continue;
        Entry& entry = entries_[id];
        if (entry.unit == id) SendSubtree(client, *entry.instance);
        else SendCreate(client, id);
    }
}

void ReplicationServer::AddMove(Client& client, uint32_t id, bool reliable) {
    const auto& part = static_cast<const BasePart&>(*entries_[id].instance);
    if (reliable) {
        WriteTransformEntry(client.reliableMoves, id, part);
        ++client.reliableMoveCount;
        return;
    }
    WriteTransformEntry(client.unreliableMoves, id, part);
    ++client.unreliableMoveCount;
    if (client.unreliableMoves.Size() >= UNRELIABLE_PACKET_BYTES) {
        ByteWriter packet;
        WriteTransformsMessage(packet, tick_, client.unreliableMoveCount, client.unreliableMoves);
        host_.Send(client.peer, packet.buffer, Channel::Unreliable);
        client.unreliableMoves.Clear();
        client.unreliableMoveCount = 0;
    }
}

void ReplicationServer::FlushClient(Client& client) {
    if (client.reliableMoveCount > 0) {
        WriteTransformsMessage(client.reliable, tick_, client.reliableMoveCount, client.reliableMoves);
        client.reliableMoves.Clear();
        client.reliableMoveCount = 0;
    }
    if (!client.reliable.Empty()) {
        host_.Send(client.peer, client.reliable.buffer, Channel::Reliable);
        client.reliable.Clear();
    }
    if (client.unreliableMoveCount > 0) {
        ByteWriter packet;
        WriteTransformsMessage(packet, tick_, client.unreliableMoveCount, client.unreliableMoves);
        host_.Send(client.peer, packet.buffer, Channel::Unreliable);
        client.unreliableMoves.Clear();
        client.unreliableMoveCount = 0;
    }
}

void ReplicationServer::Kick(Client& client, const std::string& reason) {
    LOGI("Server: kicking player %u: %s", client.peer, reason.c_str());
    ByteWriter out;
    out.PutType(MessageType::Kick);
    out.PutString(reason);
    host_.Send(client.peer, out.buffer, Channel::Reliable);
    host_.Disconnect(client.peer);
}

void ReplicationServer::SendUpdates(Workspace&, double now) {
    if (!running_ || now < nextTick_) return;
    nextTick_ = std::max(nextTick_ + SEND_INTERVAL, now);
    ++tick_;

    ProcessStructure();
    ProcessChanges();

    for (auto& [_, client] : clients_) {
        if (!client.ready) continue;
        if (!client.welcomed) {
            Welcome(client);
            // Its own avatar is right here; send it before anything else.
            for (const auto& part : {client.avatar.body, client.avatar.shaft, client.avatar.tip}) {
                if (part && part->NetId != 0) {
                    uint32_t unit = entries_[part->NetId].unit;
                    if (unit != 0) client.units.insert(unit);
                    SendSubtree(client, *part);
                }
            }
        }

        for (uint32_t id : created_) {
            Entry& entry = entries_[id];
            if (!entry.instance || Knows(client, id)) continue;
            // A new part close by is sent now rather than at the next streaming check.
            if (entry.unit == id && config_.streamRadius > 0.0f && InRange(client, id, config_.streamRadius)) {
                client.units.insert(id);
            }
            if (Desired(client, id)) SendCreate(client, id);
        }
        for (uint32_t id : reparented_) Reconcile(client, id);

        UpdateStreaming(client, now);
        DrainPending(client);
    }

    // Transforms: unreliable mid-motion; reliable when a part starts or stops.
    for (uint32_t id : moved_) {
        Entry& entry = entries_[id];
        if (!entry.instance || !IsBasePart(*entry.instance)) continue;
        bool continuing = entry.prevMovedTick + 1 == tick_;
        for (auto& [_, client] : clients_) {
            if (Knows(client, id)) AddMove(client, id, !continuing);
        }
    }
    for (uint32_t id : movedLastTick_) {
        Entry& entry = entries_[id];
        if (!entry.instance || entry.movedTick == tick_ || !IsBasePart(*entry.instance)) continue;
        for (auto& [_, client] : clients_) {
            if (Knows(client, id)) AddMove(client, id, true);
        }
    }
    movedLastTick_.swap(moved_);
    moved_.clear();
    created_.clear();
    reparented_.clear();

    for (auto& [_, client] : clients_) {
        if (client.ready) FlushClient(client);
    }
    host_.Flush();
    LogStats(now);
}

void ReplicationServer::LogStats(double now) {
    constexpr double STATS_SECONDS = 60.0;
    if (nextStatsLog_ == 0.0) nextStatsLog_ = now + STATS_SECONDS;
    if (now < nextStatsLog_) return;
    double elapsed = now - (nextStatsLog_ - STATS_SECONDS);
    nextStatsLog_ = now + STATS_SECONDS;
    uint64_t sent = 0, received = 0;
    host_.TakeTrafficTotals(sent, received);
    LOGI("Server: %zu players, %zu instances, %.1f KB/s out, %.1f KB/s in",
         PlayerCount(), liveEntries_, sent / 1024.0 / elapsed, received / 1024.0 / elapsed);
}

// ---------------- players ----------------

void ReplicationServer::Avatar::Place(const Vector3Game& position, const Vector3Game& look) {
    if (!Exists()) return;
    Vector3Game direction = Normalized(look, Vector3Game{0.0f, 0.0f, 1.0f});
    float radius = AVATAR_DIAMETER * 0.5f;

    body->SetCFrame(CFrame(position));
    if (shaft) shaft->SetCFrame(FacingFrame(Along(position, direction, radius + ARROW_LENGTH * 0.5f), direction));
    if (tip) {
        // A cube turned 45 degrees about its right axis shows a point forward.
        float tipCentre = radius + ARROW_LENGTH + ARROW_TIP_SIZE * 0.35f;
        tip->SetCFrame(FacingFrame(Along(position, direction, tipCentre), direction)
                       * CFrame::fromEulerAnglesXYZ(0.785398f, 0.0f, 0.0f));
    }
}

void ReplicationServer::Avatar::Destroy() {
    for (auto* part : {&body, &shaft, &tip}) {
        if (*part) (*part)->Destroy();
        part->reset();
    }
}

ReplicationServer::Avatar ReplicationServer::CreateAvatar(Workspace& workspace, const std::string& name) {
    Avatar avatar;
    avatar.body = NewPart();
    avatar.shaft = NewPart();
    avatar.tip = NewPart();
    if (!avatar.body || !avatar.shaft || !avatar.tip) return Avatar{};

    float hue = std::fmod(0.17f * static_cast<float>(avatarsCreated_++), 1.0f);
    avatar.body->Name = name;
    avatar.body->Shape = PartShape::Ball;
    avatar.body->Size = ::Vector3{AVATAR_DIAMETER, AVATAR_DIAMETER, AVATAR_DIAMETER};
    avatar.body->Color = Color3::fromHSV(hue, 0.7f, 1.0f);

    avatar.shaft->Name = name + "Arrow";
    avatar.shaft->Size = ::Vector3{ARROW_THICKNESS, ARROW_THICKNESS, ARROW_LENGTH};
    avatar.tip->Name = name + "ArrowTip";
    avatar.tip->Size = ::Vector3{ARROW_TIP_SIZE, ARROW_TIP_SIZE, ARROW_TIP_SIZE};

    auto parent = workspace.shared_from_this();
    for (const auto& part : {avatar.body, avatar.shaft, avatar.tip}) {
        part->Anchored = true;
        if (part != avatar.body) {
            part->Color = ARROW_COLOR;
            part->CanCollide = false; // only the sphere pushes things
        }
        part->SetParent(parent);
    }
    avatar.Place(Vector3Game{0.0f, 8.0f, 0.0f}, Vector3Game{0.0f, 0.0f, 1.0f});
    return avatar;
}

void ReplicationServer::HandleMessage(Client& client, Workspace& workspace, const std::vector<uint8_t>& data) {
    ByteReader in(data.data(), data.size());
    while (!in.AtEnd()) {
        uint8_t type = 0;
        if (!in.Get(type)) return;

        if (type == static_cast<uint8_t>(MessageType::Hello)) {
            uint32_t version = 0;
            if (!in.Get(version)) return;
            if (client.ready) continue;
            if (version != PROTOCOL_VERSION) {
                Kick(client, "Version mismatch: server is on protocol " + std::to_string(PROTOCOL_VERSION)
                                 + ", you are on " + std::to_string(version) + ". Please update.");
                return;
            }
            client.ready = true;
            client.avatar = CreateAvatar(workspace, "Player" + std::to_string(client.peer));
            LOGI("Server: player %u joined (%zu online)", client.peer, PlayerCount());
            continue;
        }
        if (!client.ready) return; // nothing else counts before Hello

        Vector3Game a, b;
        if (!in.Get(a) || !in.Get(b) || !IsFinite(a) || !IsFinite(b)) return;
        if (type == static_cast<uint8_t>(MessageType::Input)) {
            client.focus = a;
            client.avatar.Place(a, b);
        } else if (type == static_cast<uint8_t>(MessageType::Fire)) {
            Fire(workspace, a, b);
        } else {
            return; // unknown message: drop the rest of the packet
        }
    }
}

void ReplicationServer::ReceiveAndApply(Workspace& workspace) {
    if (!running_) return;
    std::vector<NetEvent> events;
    host_.Poll(events);

    for (auto& event : events) {
        switch (event.type) {
        case NetEvent::Type::Connected: {
            Client client;
            client.peer = event.peer;
            clients_[event.peer] = std::move(client);
            break;
        }
        case NetEvent::Type::Disconnected: {
            auto it = clients_.find(event.peer);
            if (it == clients_.end()) break;
            bool wasPlayer = it->second.ready;
            it->second.avatar.Destroy();
            clients_.erase(it);
            if (wasPlayer) LOGI("Server: player %u left (%zu online)", event.peer, PlayerCount());
            break;
        }
        case NetEvent::Type::Received: {
            auto it = clients_.find(event.peer);
            if (it != clients_.end()) HandleMessage(it->second, workspace, event.data);
            break;
        }
        }
    }
}

void ReplicationServer::SetHostView(Workspace& workspace, const Vector3Game& position,
                                    const Vector3Game& look) {
    if (!hostAvatar_.Exists()) {
        hostAvatar_ = CreateAvatar(workspace, "Host");
        // The host looks out from inside this avatar, so don't draw it here.
        for (const auto& part : {hostAvatar_.body, hostAvatar_.shaft, hostAvatar_.tip}) {
            if (part) part->HiddenLocally = true;
        }
    }
    hostAvatar_.Place(position, look);
}

void ReplicationServer::Fire(Workspace& workspace, const Vector3Game& origin, const Vector3Game& direction) {
    float length = Length(direction);
    if (length < 1e-4f) return;
    Vector3Game dir{direction.x / length, direction.y / length, direction.z / length};

    auto projectile = NewPart();
    if (!projectile) return;
    static float hue = 0.0f;
    hue = std::fmod(hue + 0.13f, 1.0f);
    projectile->Name = "Projectile";
    projectile->Size = ::Vector3{2.0f, 2.0f, 2.0f};
    projectile->Color = Color3::fromHSV(hue, 0.8f, 1.0f);
    projectile->CF = CFrame(Along(origin, dir, 4.0f));
    projectile->Velocity = Vector3Game{dir.x * PROJECTILE_SPEED, dir.y * PROJECTILE_SPEED,
                                       dir.z * PROJECTILE_SPEED};
    projectile->VelocityDirty = true;
    projectile->SetParent(workspace.shared_from_this());

    projectiles_.push_back(projectile);
    while (projectiles_.size() > MAX_PROJECTILES) {
        if (auto oldest = projectiles_.front().lock()) oldest->Destroy();
        projectiles_.pop_front();
    }
}

// ============================== client ==============================

bool ReplicationClient::Connect(const std::string& hostName, uint16_t port, uint32_t timeoutMs) {
    LOGI("Client: connecting to %s:%u ...", hostName.c_str(), static_cast<unsigned>(port));
    if (!host_.Connect(hostName, port, timeoutMs)) {
        LOGE("Client: could not connect to %s:%u", hostName.c_str(), static_cast<unsigned>(port));
        return false;
    }
    ByteWriter hello;
    hello.PutType(MessageType::Hello);
    hello.Put(PROTOCOL_VERSION);
    host_.Send(host_.ServerPeer(), hello.buffer, Channel::Reliable);
    host_.Flush();
    LOGI("Client: connected");
    return true;
}

Instance* ReplicationClient::Find(uint32_t id) {
    auto it = replicas_.find(id);
    return it == replicas_.end() ? nullptr : it->second.instance.get();
}

void ReplicationClient::DestroyReplica(uint32_t id) {
    auto it = replicas_.find(id);
    if (it == replicas_.end()) return;
    auto instance = it->second.instance;
    // Everything under it goes too; forget those ids now so they can be reused.
    ForEachInSubtree(*instance, [this](Instance& node) {
        if (node.NetId != 0) replicas_.erase(node.NetId);
    });
    replicas_.erase(id);
    instance->Destroy();
}

void ReplicationClient::UpdateClock(uint32_t tick, double now) {
    double candidate = tick * SEND_INTERVAL - now;
    if (!haveClock_ || std::fabs(candidate - clockOffset_) > 1.0) {
        clockOffset_ = candidate;
        haveClock_ = true;
        return;
    }
    // Follow the earliest arrivals closely (least delayed) and drift slowly otherwise.
    double rate = candidate > clockOffset_ ? 0.3 : 0.02;
    clockOffset_ += (candidate - clockOffset_) * rate;
}

void ReplicationClient::ApplyTransform(uint32_t id, uint32_t tick, const CFrame& cframe) {
    auto it = replicas_.find(id);
    if (it == replicas_.end() || !it->second.part) return;
    Replica& replica = it->second;
    if (tick <= replica.lastTick) return; // older than what we have (unreliable packets reorder)
    replica.lastTick = tick;
    double time = tick * SEND_INTERVAL;

    Vector3Game jump = cframe.p - replica.part->CF.p;
    if (Length(jump) > SNAP_DISTANCE) {
        replica.part->CF = cframe;
        replica.samples[0] = {time, cframe};
        replica.sampleCount = 1;
    } else if (!replica.animating || replica.sampleCount == 0) {
        // Starting from rest: move from where it is now over one tick.
        replica.samples[0] = {time - SEND_INTERVAL, replica.part->CF};
        replica.samples[1] = {time, cframe};
        replica.sampleCount = 2;
    } else {
        if (replica.sampleCount == 4) {
            for (int i = 0; i < 3; ++i) replica.samples[i] = replica.samples[i + 1];
            replica.sampleCount = 3;
        }
        replica.samples[replica.sampleCount++] = {time, cframe};
    }
    if (!replica.animating) {
        replica.animating = true;
        animating_.push_back(id);
    }
}

void ReplicationClient::Animate(double now) {
    double renderTime = now + clockOffset_ - INTERPOLATION_DELAY;
    for (size_t i = 0; i < animating_.size();) {
        auto it = replicas_.find(animating_[i]);
        bool keep = false;
        if (it != replicas_.end() && it->second.part && it->second.sampleCount > 0) {
            Replica& replica = it->second;
            const Sample* samples = replica.samples;
            int count = replica.sampleCount;
            const Sample& newest = samples[count - 1];
            if (renderTime >= newest.time) {
                replica.part->CF = newest.cframe;
                keep = renderTime < newest.time + SETTLE_SECONDS;
            } else if (renderTime <= samples[0].time) {
                replica.part->CF = samples[0].cframe;
                keep = true;
            } else {
                for (int s = 0; s + 1 < count; ++s) {
                    if (renderTime < samples[s + 1].time) {
                        double span = samples[s + 1].time - samples[s].time;
                        float alpha = span > 0 ? static_cast<float>((renderTime - samples[s].time) / span) : 1.0f;
                        replica.part->CF = samples[s].cframe.lerp(samples[s + 1].cframe, alpha);
                        break;
                    }
                }
                keep = true;
            }
            if (!keep) replica.animating = false;
        }
        if (keep) {
            ++i;
        } else {
            animating_[i] = animating_.back();
            animating_.pop_back();
        }
    }
}

bool ReplicationClient::Apply(Workspace& workspace, const std::vector<uint8_t>& packet, double now) {
    auto find = [this](uint32_t id) { return Find(id); };
    ByteReader in(packet.data(), packet.size());
    while (!in.AtEnd()) {
        uint8_t rawType = 0;
        if (!in.Get(rawType)) return false;

        switch (static_cast<MessageType>(rawType)) {
        case MessageType::Welcome: {
            uint32_t version = 0, tick = 0;
            uint8_t rootCount = 0;
            if (!in.Get(version) || !in.Get(tick) || !in.Get(rootCount)) return false;
            if (version != PROTOCOL_VERSION) {
                LOGE("Client: server speaks protocol %u, this player speaks %u", version, PROTOCOL_VERSION);
                return false;
            }
            UpdateClock(tick, now);
            for (uint8_t i = 0; i < rootCount; ++i) {
                std::string service;
                uint32_t id = 0;
                if (!in.GetString(service) || !in.GetVar(id)) return false;
                std::shared_ptr<Instance> local = service == "Workspace"
                    ? std::static_pointer_cast<Instance>(workspace.shared_from_this())
                    : std::static_pointer_cast<Instance>(Service::Get(service));
                if (!local) continue;
                local->NetId = id;
                replicas_[id].instance = local;
            }
            uint8_t ownCount = 0;
            if (!in.Get(ownCount)) return false;
            ownAvatarIds_.clear();
            for (uint8_t i = 0; i < ownCount; ++i) {
                uint32_t id = 0;
                if (!in.GetVar(id)) return false;
                ownAvatarIds_.insert(id);
            }
            welcomed_ = true;
            LOGI("Client: joined the game");
            break;
        }
        case MessageType::Create: {
            uint32_t id = 0, parentId = 0, tick = 0;
            std::string className, name;
            if (!in.GetVar(id) || !in.GetVar(parentId) || !in.GetString(className) || !in.GetString(name)
                || !in.Get(tick)) {
                return false;
            }
            if (replicas_.count(id) != 0) DestroyReplica(id);

            auto instance = Instance::New(className);
            if (!instance) instance = Instance::New("Folder"); // unknown class: keep the tree intact
            if (!instance) return false;
            instance->Name = name;
            instance->NetId = id;

            uint8_t propCount = 0;
            if (!in.Get(propCount)) return false;
            for (uint8_t i = 0; i < propCount; ++i) {
                if (!ReadProp(in, *instance, find)) return false;
            }
            if (!ReadAttributes(in, *instance)) return false;

            Replica& replica = replicas_[id];
            replica = Replica{};
            replica.instance = instance;
            replica.lastTick = tick;
            if (instance->Class == InstanceClass::Part) {
                replica.part = static_cast<BasePart*>(instance.get());
                if (ownAvatarIds_.count(id) != 0) replica.part->HiddenLocally = true; // our camera is in it
            }
            Instance* parent = Find(parentId);
            if (parent) instance->SetParent(parent->shared_from_this());
            else LOGW("Client: '%s' arrived before its parent %u", name.c_str(), parentId);
            break;
        }
        case MessageType::Properties: {
            uint32_t id = 0;
            uint8_t count = 0;
            if (!in.GetVar(id) || !in.Get(count)) return false;
            Instance* instance = Find(id);
            if (!instance) return false; // can't skip values of unknown length
            for (uint8_t i = 0; i < count; ++i) {
                if (!ReadProp(in, *instance, find)) return false;
            }
            break;
        }
        case MessageType::Attributes: {
            uint32_t id = 0;
            if (!in.GetVar(id)) return false;
            Instance* instance = Find(id);
            if (!instance) return false;
            if (!ReadAttributes(in, *instance)) return false;
            break;
        }
        case MessageType::Destroy: {
            uint32_t id = 0;
            if (!in.GetVar(id)) return false;
            DestroyReplica(id);
            break;
        }
        case MessageType::Transforms: {
            uint32_t tick = 0, count = 0;
            if (!in.Get(tick) || !in.GetVar(count)) return false;
            UpdateClock(tick, now);
            for (uint32_t i = 0; i < count; ++i) {
                uint32_t id = 0;
                CFrame cframe;
                if (!in.GetVar(id) || !in.GetCFrame(cframe.R, cframe.p.x, cframe.p.y, cframe.p.z)) return false;
                ApplyTransform(id, tick, cframe);
            }
            break;
        }
        case MessageType::Kick: {
            std::string reason;
            in.GetString(reason);
            LOGW("Client: disconnected by the server: %s", reason.c_str());
            reportedDisconnect_ = true;
            return true;
        }
        default:
            LOGW("Client: unknown message %u, dropping rest of packet", rawType);
            return false;
        }
    }
    return true;
}

void ReplicationClient::Update(Workspace& workspace, double now, double dt,
                               const Vector3Game& cameraPosition, const Vector3Game& cameraLook) {
    (void)dt;
    std::vector<NetEvent> events;
    host_.Poll(events);
    for (auto& event : events) {
        if (event.type == NetEvent::Type::Received) {
            if (!Apply(workspace, event.data, now)) LOGW("Client: malformed packet from server");
        } else if (event.type == NetEvent::Type::Disconnected && !reportedDisconnect_) {
            LOGW("Client: disconnected from server");
            reportedDisconnect_ = true;
        }
    }

    Animate(now);

    if (IsConnected() && welcomed_ && now >= nextInputSend_) {
        nextInputSend_ = now + INPUT_SEND_SECONDS;
        ByteWriter input;
        input.PutType(MessageType::Input);
        input.Put(cameraPosition);
        input.Put(cameraLook);
        host_.Send(host_.ServerPeer(), input.buffer, Channel::Unreliable);
    }
    host_.Flush();
}

void ReplicationClient::Fire(const Vector3Game& origin, const Vector3Game& direction) {
    if (!IsConnected() || !welcomed_) return;
    ByteWriter fire;
    fire.PutType(MessageType::Fire);
    fire.Put(origin);
    fire.Put(direction);
    host_.Send(host_.ServerPeer(), fire.buffer, Channel::Reliable);
}

} // namespace net

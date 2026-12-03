#include "subsystems/networking/NetTransport.h"

#include <enet/enet.h>

#include <cstdio>
#include <unordered_map>

namespace net {

namespace {

int libraryUsers = 0;

bool AcquireLibrary() {
    if (libraryUsers == 0 && enet_initialize() != 0) {
        std::fprintf(stderr, "ENet initialisation failed\n");
        return false;
    }
    ++libraryUsers;
    return true;
}

void ReleaseLibrary() {
    if (libraryUsers > 0 && --libraryUsers == 0) enet_deinitialize();
}

ENetPacket* MakePacket(const std::vector<uint8_t>& data, Channel channel) {
    enet_uint32 flags = channel == Channel::Reliable ? ENET_PACKET_FLAG_RELIABLE : 0;
    return enet_packet_create(data.data(), data.size(), flags);
}

} // namespace

struct NetHost::Impl {
    ENetHost* host = nullptr;
    bool libraryAcquired = false;
    std::unordered_map<PeerId, ENetPeer*> peers;
    PeerId nextPeerId = 1;

    PeerId Register(ENetPeer* peer) {
        PeerId id = nextPeerId++;
        peer->data = reinterpret_cast<void*>(static_cast<uintptr_t>(id));
        peers[id] = peer;
        return id;
    }

    static PeerId IdOf(const ENetPeer* peer) {
        return static_cast<PeerId>(reinterpret_cast<uintptr_t>(peer->data));
    }
};

NetHost::NetHost() : impl_(new Impl()) {
    impl_->libraryAcquired = AcquireLibrary();
}

NetHost::~NetHost() {
    DisconnectAll();
    if (impl_->host) enet_host_destroy(impl_->host);
    if (impl_->libraryAcquired) ReleaseLibrary();
    delete impl_;
}

bool NetHost::Listen(uint16_t port, size_t maxClients) {
    if (!impl_->libraryAcquired || impl_->host) return false;
    ENetAddress address{};
    address.host = ENET_HOST_ANY;
    address.port = port;
    impl_->host = enet_host_create(&address, maxClients, CHANNEL_COUNT, 0, 0);
    return impl_->host != nullptr;
}

bool NetHost::Connect(const std::string& hostName, uint16_t port, uint32_t timeoutMs) {
    if (!impl_->libraryAcquired || impl_->host) return false;
    impl_->host = enet_host_create(nullptr, 1, CHANNEL_COUNT, 0, 0);
    if (!impl_->host) return false;

    ENetAddress address{};
    if (enet_address_set_host(&address, hostName.c_str()) != 0) return false;
    address.port = port;

    ENetPeer* peer = enet_host_connect(impl_->host, &address, CHANNEL_COUNT, 0);
    if (!peer) return false;

    ENetEvent event;
    if (enet_host_service(impl_->host, &event, timeoutMs) > 0 && event.type == ENET_EVENT_TYPE_CONNECT) {
        serverPeer_ = impl_->Register(peer);
        connected_ = true;
        return true;
    }
    enet_peer_reset(peer);
    return false;
}

void NetHost::Poll(std::vector<NetEvent>& events) {
    if (!impl_->host) return;
    ENetEvent event;
    while (enet_host_service(impl_->host, &event, 0) > 0) {
        switch (event.type) {
        case ENET_EVENT_TYPE_CONNECT: {
            PeerId id = impl_->Register(event.peer);
            events.push_back({NetEvent::Type::Connected, id, {}});
            break;
        }
        case ENET_EVENT_TYPE_DISCONNECT: {
            PeerId id = Impl::IdOf(event.peer);
            impl_->peers.erase(id);
            if (id == serverPeer_) connected_ = false;
            events.push_back({NetEvent::Type::Disconnected, id, {}});
            break;
        }
        case ENET_EVENT_TYPE_RECEIVE: {
            NetEvent received{NetEvent::Type::Received, Impl::IdOf(event.peer), {}};
            received.data.assign(event.packet->data, event.packet->data + event.packet->dataLength);
            enet_packet_destroy(event.packet);
            events.push_back(std::move(received));
            break;
        }
        default:
            break;
        }
    }
}

void NetHost::Send(PeerId peer, const std::vector<uint8_t>& data, Channel channel) {
    auto it = impl_->peers.find(peer);
    if (it == impl_->peers.end() || data.empty()) return;
    enet_peer_send(it->second, static_cast<enet_uint8>(channel), MakePacket(data, channel));
}

void NetHost::Broadcast(const std::vector<uint8_t>& data, Channel channel) {
    if (!impl_->host || data.empty()) return;
    enet_host_broadcast(impl_->host, static_cast<enet_uint8>(channel), MakePacket(data, channel));
}

void NetHost::Flush() {
    if (impl_->host) enet_host_flush(impl_->host);
}

void NetHost::Disconnect(PeerId peer) {
    auto it = impl_->peers.find(peer);
    if (it != impl_->peers.end()) enet_peer_disconnect_later(it->second, 0);
}

void NetHost::Shutdown(uint32_t timeoutMs) {
    if (!impl_->host) return;
    for (auto& [_, peer] : impl_->peers) enet_peer_disconnect_later(peer, 0);
    ENetEvent event;
    while (!impl_->peers.empty() && enet_host_service(impl_->host, &event, timeoutMs) > 0) {
        if (event.type == ENET_EVENT_TYPE_DISCONNECT) {
            impl_->peers.erase(Impl::IdOf(event.peer));
        } else if (event.type == ENET_EVENT_TYPE_RECEIVE) {
            enet_packet_destroy(event.packet);
        }
    }
    DisconnectAll(); // anyone who didn't answer in time
}

uint32_t NetHost::RoundTripMs(PeerId peer) const {
    auto it = impl_->peers.find(peer);
    return it == impl_->peers.end() ? 0 : it->second->roundTripTime;
}

void NetHost::TakeTrafficTotals(uint64_t& sent, uint64_t& received) {
    sent = received = 0;
    if (!impl_->host) return;
    sent = impl_->host->totalSentData;
    received = impl_->host->totalReceivedData;
    impl_->host->totalSentData = 0;
    impl_->host->totalReceivedData = 0;
}

void NetHost::DisconnectAll() {
    if (!impl_->host) return;
    for (auto& [_, peer] : impl_->peers) enet_peer_disconnect_now(peer, 0);
    impl_->peers.clear();
    connected_ = false;
    enet_host_flush(impl_->host);
}

} // namespace net

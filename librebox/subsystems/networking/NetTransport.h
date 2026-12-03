#pragma once
// ENet-backed transport. Kept free of engine/raylib headers because ENet pulls
// in winsock/windows.h, whose names clash with raylib's.
#include <cstdint>
#include <string>
#include <vector>

namespace net {

using PeerId = uint32_t;

enum class Channel : uint8_t {
    Reliable = 0,   // ordered + guaranteed (instance create/destroy/properties)
    Unreliable = 1, // latest-wins traffic (client input)
};
constexpr uint8_t CHANNEL_COUNT = 2;

struct NetEvent {
    enum class Type { Connected, Disconnected, Received };
    Type type;
    PeerId peer;
    std::vector<uint8_t> data;
};

class NetHost {
public:
    NetHost();
    ~NetHost();
    NetHost(const NetHost&) = delete;
    NetHost& operator=(const NetHost&) = delete;

    bool Listen(uint16_t port, size_t maxClients);
    // Blocks until the server accepts or timeoutMs elapses.
    bool Connect(const std::string& hostName, uint16_t port, uint32_t timeoutMs);

    // Non-blocking: drains everything ENet has queued.
    void Poll(std::vector<NetEvent>& events);

    void Send(PeerId peer, const std::vector<uint8_t>& data, Channel channel);
    void Broadcast(const std::vector<uint8_t>& data, Channel channel);
    void Flush();
    // Drops everyone at once without waiting for acknowledgements.
    void DisconnectAll();
    // Disconnects one peer once their queued packets have gone out.
    void Disconnect(PeerId peer);
    // Disconnects everyone gracefully, waiting up to timeoutMs for them to
    // acknowledge so final messages (such as a shutdown notice) arrive.
    void Shutdown(uint32_t timeoutMs);

    // Smoothed round-trip time in milliseconds, or 0 for an unknown peer.
    uint32_t RoundTripMs(PeerId peer) const;
    // Bytes sent and received by this host since the last call.
    void TakeTrafficTotals(uint64_t& sent, uint64_t& received);

    // Client side: the single server peer.
    PeerId ServerPeer() const { return serverPeer_; }
    bool IsConnected() const { return connected_; }

private:
    struct Impl;
    Impl* impl_;
    PeerId serverPeer_{0};
    bool connected_{false};
};

} // namespace net

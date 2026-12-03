#pragma once
// Wire format shared by ReplicationServer and ReplicationClient.
//
// A packet is a sequence of messages, each [u8 MessageType][payload]. Values
// are little-endian (every platform we target is). Instance ids, counts and
// string lengths are LEB128 varints, so the common small values take 1-2 bytes.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

namespace net {

constexpr uint16_t DEFAULT_PORT = 53640;
constexpr uint32_t PROTOCOL_VERSION = 4;

// Server snapshots per second; clients interpolate between them.
constexpr uint32_t SEND_RATE = 30;
constexpr double SEND_INTERVAL = 1.0 / SEND_RATE;

enum class MessageType : uint8_t {
    // ---- server -> client (reliable unless noted) ----
    // u32 version, u32 tick, u8 rootCount {string service, var id},
    // u8 ownCount {var id}: the instances that are this player's avatar
    Welcome = 1,
    // var id, var parentId, string className, string name, u32 tick,
    // u8 propCount {u8 Prop, value}, attributes
    Create = 2,
    // var id, u8 propCount {u8 Prop, value}
    Properties = 3,
    // var id, attributes (the full set, replacing the old one)
    Attributes = 4,
    // var id: the instance and everything under it
    Destroy = 5,
    // u32 tick, var count {var id, PackedCFrame}. Unreliable while parts move,
    // reliable for the first and last move so nothing comes to rest out of place.
    Transforms = 6,
    // string reason; the server disconnects straight after
    Kick = 7,

    // ---- client -> server ----
    Hello = 31,  // u32 version. Nothing is sent to a client before this.
    Input = 32,  // vec3 cameraPosition, vec3 cameraLook (unreliable)
    Fire = 33,   // vec3 origin, vec3 direction
};

// Attribute value tags.
enum class AttributeType : uint8_t { Bool = 0, Number = 1, String = 2, Vector3 = 3, Color = 4 };

// ---- rotation packing ----
// A rotation as a unit quaternion with its largest component dropped
// ("smallest three"): 2 bits say which was dropped, the other three are
// 15-bit fixed point. Accurate to about 0.003 degrees, in 7 bytes.

inline void MatrixToQuaternion(const float r[9], float q[4]) {
    float trace = r[0] + r[4] + r[8];
    if (trace > 0.0f) {
        float s = std::sqrt(trace + 1.0f) * 2.0f;
        q[3] = 0.25f * s;
        q[0] = (r[7] - r[5]) / s;
        q[1] = (r[2] - r[6]) / s;
        q[2] = (r[3] - r[1]) / s;
    } else if (r[0] > r[4] && r[0] > r[8]) {
        float s = std::sqrt(1.0f + r[0] - r[4] - r[8]) * 2.0f;
        q[3] = (r[7] - r[5]) / s;
        q[0] = 0.25f * s;
        q[1] = (r[1] + r[3]) / s;
        q[2] = (r[2] + r[6]) / s;
    } else if (r[4] > r[8]) {
        float s = std::sqrt(1.0f + r[4] - r[0] - r[8]) * 2.0f;
        q[3] = (r[2] - r[6]) / s;
        q[0] = (r[1] + r[3]) / s;
        q[1] = 0.25f * s;
        q[2] = (r[5] + r[7]) / s;
    } else {
        float s = std::sqrt(1.0f + r[8] - r[0] - r[4]) * 2.0f;
        q[3] = (r[3] - r[1]) / s;
        q[0] = (r[2] + r[6]) / s;
        q[1] = (r[5] + r[7]) / s;
        q[2] = 0.25f * s;
    }
}

inline void QuaternionToMatrix(const float q[4], float r[9]) {
    float x = q[0], y = q[1], z = q[2], w = q[3];
    r[0] = 1 - 2 * (y * y + z * z);
    r[1] = 2 * (x * y - z * w);
    r[2] = 2 * (x * z + y * w);
    r[3] = 2 * (x * y + z * w);
    r[4] = 1 - 2 * (x * x + z * z);
    r[5] = 2 * (y * z - x * w);
    r[6] = 2 * (x * z - y * w);
    r[7] = 2 * (y * z + x * w);
    r[8] = 1 - 2 * (x * x + y * y);
}

struct PackedRotation {
    uint8_t bytes[7];
};

namespace detail {
constexpr float ROTATION_RANGE = 0.70710678f; // the smaller three lie in +-1/sqrt(2)
constexpr float ROTATION_SCALE = 16383.0f;    // 15 bits each, signed
} // namespace detail

inline PackedRotation PackRotation(const float matrix[9]) {
    float q[4];
    MatrixToQuaternion(matrix, q);
    int largest = 0;
    for (int i = 1; i < 4; ++i) {
        if (std::fabs(q[i]) > std::fabs(q[largest])) largest = i;
    }
    // q and -q are the same rotation; make the dropped one positive.
    float sign = q[largest] < 0.0f ? -1.0f : 1.0f;
    float length = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (length < 1e-6f) length = 1.0f;

    uint64_t bits = static_cast<uint64_t>(largest);
    int shift = 2;
    for (int i = 0; i < 4; ++i) {
        if (i == largest) continue;
        float value = sign * q[i] / length / detail::ROTATION_RANGE;
        value = value < -1.0f ? -1.0f : (value > 1.0f ? 1.0f : value);
        auto fixed = static_cast<int32_t>(std::lround(value * detail::ROTATION_SCALE));
        bits |= static_cast<uint64_t>(fixed & 0x7FFF) << shift;
        shift += 15;
    }
    PackedRotation packed{};
    for (int i = 0; i < 7; ++i) packed.bytes[i] = static_cast<uint8_t>(bits >> (8 * i));
    return packed;
}

inline void UnpackRotation(const PackedRotation& packed, float matrix[9]) {
    uint64_t bits = 0;
    for (int i = 0; i < 7; ++i) bits |= static_cast<uint64_t>(packed.bytes[i]) << (8 * i);
    int largest = static_cast<int>(bits & 3);
    float q[4];
    float sumSquares = 0.0f;
    int shift = 2;
    for (int i = 0; i < 4; ++i) {
        if (i == largest) continue;
        auto fixed = static_cast<int32_t>((bits >> shift) & 0x7FFF);
        if (fixed & 0x4000) fixed -= 0x8000; // sign-extend 15 bits
        q[i] = static_cast<float>(fixed) / detail::ROTATION_SCALE * detail::ROTATION_RANGE;
        sumSquares += q[i] * q[i];
        shift += 15;
    }
    q[largest] = std::sqrt(std::fmax(0.0f, 1.0f - sumSquares));
    QuaternionToMatrix(q, matrix);
}

// ---- byte streams ----

class ByteWriter {
public:
    std::vector<uint8_t> buffer;

    template <class T>
    void Put(const T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
        buffer.insert(buffer.end(), bytes, bytes + sizeof(T));
    }

    void PutType(MessageType type) { Put(static_cast<uint8_t>(type)); }

    void PutVar(uint32_t value) {
        while (value >= 0x80) {
            buffer.push_back(static_cast<uint8_t>(value | 0x80));
            value >>= 7;
        }
        buffer.push_back(static_cast<uint8_t>(value));
    }

    void PutString(const std::string& text) {
        size_t length = text.size() > 0xFFFF ? 0xFFFF : text.size();
        PutVar(static_cast<uint32_t>(length));
        buffer.insert(buffer.end(), text.begin(), text.begin() + static_cast<std::ptrdiff_t>(length));
    }

    void PutVector3(float x, float y, float z) {
        Put(x);
        Put(y);
        Put(z);
    }

    // Position as three floats plus a packed rotation: 19 bytes.
    void PutCFrame(const float rotation[9], float x, float y, float z) {
        PutVector3(x, y, z);
        Put(PackRotation(rotation));
    }

    void Append(const ByteWriter& other) {
        buffer.insert(buffer.end(), other.buffer.begin(), other.buffer.end());
    }

    size_t Size() const { return buffer.size(); }
    bool Empty() const { return buffer.empty(); }
    void Clear() { buffer.clear(); }
};

class ByteReader {
public:
    ByteReader(const uint8_t* data, size_t size) : data_(data), size_(size) {}

    template <class T>
    bool Get(T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        if (failed_ || offset_ + sizeof(T) > size_) return Fail();
        std::memcpy(&value, data_ + offset_, sizeof(T));
        offset_ += sizeof(T);
        return true;
    }

    bool GetVar(uint32_t& value) {
        value = 0;
        for (int shift = 0; shift < 35; shift += 7) {
            uint8_t byte = 0;
            if (!Get(byte)) return false;
            value |= static_cast<uint32_t>(byte & 0x7F) << shift;
            if ((byte & 0x80) == 0) return true;
        }
        return Fail(); // more than 5 bytes: corrupt
    }

    bool GetString(std::string& text) {
        uint32_t length = 0;
        if (!GetVar(length) || offset_ + length > size_) return Fail();
        text.assign(reinterpret_cast<const char*>(data_ + offset_), length);
        offset_ += length;
        return true;
    }

    bool GetVector3(float& x, float& y, float& z) {
        return Get(x) && Get(y) && Get(z) && std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
    }

    bool GetCFrame(float rotation[9], float& x, float& y, float& z) {
        PackedRotation packed{};
        if (!GetVector3(x, y, z) || !Get(packed)) return false;
        UnpackRotation(packed, rotation);
        return true;
    }

    bool AtEnd() const { return failed_ || offset_ >= size_; }
    bool Failed() const { return failed_; }

private:
    bool Fail() {
        failed_ = true;
        return false;
    }

    const uint8_t* data_;
    size_t size_;
    size_t offset_ = 0;
    bool failed_ = false;
};

} // namespace net

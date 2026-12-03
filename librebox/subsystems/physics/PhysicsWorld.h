#pragma once
// Thin wrapper around Jolt Physics. Deliberately free of engine/raylib types so
// Jolt's headers never meet raylib's global names in the same translation unit.
#include <cstdint>
#include <memory>

namespace physics {

using BodyHandle = uint32_t;
constexpr BodyHandle kInvalidBody = 0xFFFFFFFFu;

// Collision shapes in part space (half extents x, y, z):
// Box; Sphere fits the smallest extent; Cylinder runs along X with a radius
// fitting Y and Z; Wedge has a full back face (+Z) and slopes down to -Z.
enum class ShapeKind : uint8_t { Box, Sphere, Cylinder, Wedge };

struct BodyDesc {
    float position[3]{0, 0, 0};
    float rotation[4]{0, 0, 0, 1}; // quaternion x, y, z, w
    float halfExtents[3]{0.5f, 0.5f, 0.5f};
    ShapeKind shape{ShapeKind::Box};
    bool anchored{false};
    bool canCollide{true};
    float friction{0.3f};
    float restitution{0.0f};
};

class PhysicsWorld {
public:
    PhysicsWorld();
    ~PhysicsWorld();

    // workerThreads: extra threads for the solver; -1 picks one fewer than the
    // core count, 0 keeps all physics on the calling thread.
    bool Init(int workerThreads = -1);
    void Shutdown();
    bool IsReady() const;

    BodyHandle AddBody(const BodyDesc& desc);
    void Remove(BodyHandle body);

    void SetTransform(BodyHandle body, const float position[3], const float rotation[4]);
    // Drives an anchored (kinematic) body so it reaches the target after dt,
    // which gives it a velocity and lets it push dynamic bodies.
    void MoveKinematic(BodyHandle body, const float position[3], const float rotation[4], float dt);
    void StopKinematic(BodyHandle body);
    void SetAnchored(BodyHandle body, bool anchored);
    void SetCanCollide(BodyHandle body, bool canCollide);
    void SetShape(BodyHandle body, const float halfExtents[3], ShapeKind shape);
    void SetLinearVelocity(BodyHandle body, const float velocity[3]);

    void GetTransform(BodyHandle body, float position[3], float rotation[4]) const;
    void GetLinearVelocity(BodyHandle body, float velocity[3]) const;
    bool IsActive(BodyHandle body) const;

    void Step(float dt);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace physics

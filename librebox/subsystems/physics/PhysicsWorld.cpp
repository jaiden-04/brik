#include "subsystems/physics/PhysicsWorld.h"

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <algorithm>
#include <thread>

namespace physics {

namespace {

// Anchored parts live in NON_MOVING, simulated parts in MOVING.
namespace Layers {
constexpr JPH::ObjectLayer NON_MOVING = 0;
constexpr JPH::ObjectLayer MOVING = 1;
constexpr JPH::ObjectLayer NUM_LAYERS = 2;
} // namespace Layers

namespace BroadPhaseLayers {
constexpr JPH::BroadPhaseLayer NON_MOVING(0);
constexpr JPH::BroadPhaseLayer MOVING(1);
constexpr JPH::uint NUM_LAYERS = 2;
} // namespace BroadPhaseLayers

class ObjectLayerPairFilterImpl final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        // Two anchored parts never need contacts; everything else does.
        return !(a == Layers::NON_MOVING && b == Layers::NON_MOVING);
    }
};

class BroadPhaseLayerInterfaceImpl final : public JPH::BroadPhaseLayerInterface {
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return BroadPhaseLayers::NUM_LAYERS; }

    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
        return layer == Layers::NON_MOVING ? BroadPhaseLayers::NON_MOVING : BroadPhaseLayers::MOVING;
    }

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override {
        return layer == BroadPhaseLayers::NON_MOVING ? "NON_MOVING" : "MOVING";
    }
#endif
};

class ObjectVsBroadPhaseLayerFilterImpl final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer broadPhase) const override {
        if (layer == Layers::NON_MOVING) return broadPhase == BroadPhaseLayers::MOVING;
        return true;
    }
};

constexpr float GRAVITY = 196.2f; // studs/s^2, matches the default Workspace.Gravity
constexpr JPH::uint MAX_BODIES = 65536;
constexpr JPH::uint MAX_BODY_PAIRS = 65536;
constexpr JPH::uint MAX_CONTACT_CONSTRAINTS = 10240;

JPH::BodyID ToId(BodyHandle body) {
    return JPH::BodyID(body);
}

JPH::Vec3 ToVec3(const float v[3]) {
    return JPH::Vec3(v[0], v[1], v[2]);
}

JPH::Quat ToQuat(const float q[4]) {
    return JPH::Quat(q[0], q[1], q[2], q[3]).Normalized();
}

JPH::Ref<JPH::Shape> MakeShape(const float halfExtents[3], ShapeKind kind) {
    JPH::Vec3 half(
        std::max(halfExtents[0], 0.005f),
        std::max(halfExtents[1], 0.005f),
        std::max(halfExtents[2], 0.005f));
    // The convex radius may not exceed the smallest half extent.
    float radius = std::min(JPH::cDefaultConvexRadius, 0.5f * half.ReduceMin());

    switch (kind) {
    case ShapeKind::Sphere:
        return new JPH::SphereShape(half.ReduceMin());
    case ShapeKind::Cylinder: {
        // Jolt's cylinder runs along Y; turn it onto X.
        float cylinderRadius = std::min(half.GetY(), half.GetZ());
        float convex = std::min(radius, 0.5f * std::min(cylinderRadius, half.GetX()));
        JPH::Ref<JPH::Shape> cylinder = new JPH::CylinderShape(half.GetX(), cylinderRadius, convex);
        return new JPH::RotatedTranslatedShape(
            JPH::Vec3::sZero(), JPH::Quat::sRotation(JPH::Vec3::sAxisZ(), -0.5f * JPH::JPH_PI), cylinder);
    }
    case ShapeKind::Wedge: {
        float x = half.GetX(), y = half.GetY(), z = half.GetZ();
        JPH::Array<JPH::Vec3> points = {
            {-x, -y, -z}, {x, -y, -z}, {-x, -y, z}, {x, -y, z},
            {-x, y, z}, {x, y, z},
        };
        JPH::ConvexHullShapeSettings settings(points, radius);
        auto result = settings.Create();
        if (result.IsValid()) return result.Get();
        break; // degenerate: fall back to a box
    }
    default:
        break;
    }
    JPH::BoxShapeSettings settings(half, radius);
    return settings.Create().Get();
}

int instanceCount = 0;

} // namespace

struct PhysicsWorld::Impl {
    std::unique_ptr<JPH::TempAllocatorImpl> tempAllocator;
    std::unique_ptr<JPH::JobSystemThreadPool> jobSystem;
    BroadPhaseLayerInterfaceImpl broadPhaseLayers;
    ObjectVsBroadPhaseLayerFilterImpl objectVsBroadPhaseFilter;
    ObjectLayerPairFilterImpl objectPairFilter;
    // Created in Init: Jolt allocates through hooks that only exist after
    // RegisterDefaultAllocator, so it must not outlive Shutdown either.
    std::unique_ptr<JPH::PhysicsSystem> system;
    bool ready = false;

    JPH::BodyInterface& Bodies() { return system->GetBodyInterface(); }
};

PhysicsWorld::PhysicsWorld() : impl_(std::make_unique<Impl>()) {}

PhysicsWorld::~PhysicsWorld() {
    Shutdown();
}

bool PhysicsWorld::Init(int workerThreads) {
    if (impl_->ready) return true;

    if (instanceCount++ == 0) {
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
    }

    impl_->tempAllocator = std::make_unique<JPH::TempAllocatorImpl>(32 * 1024 * 1024);
    // The calling thread always runs jobs too, so 0 workers is single-threaded.
    int workers = workerThreads;
    if (workers < 0) workers = std::max(0, static_cast<int>(std::thread::hardware_concurrency()) - 1);
    impl_->jobSystem = std::make_unique<JPH::JobSystemThreadPool>(
        JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, workers);

    impl_->system = std::make_unique<JPH::PhysicsSystem>();
    impl_->system->Init(
        MAX_BODIES, 0, MAX_BODY_PAIRS, MAX_CONTACT_CONSTRAINTS,
        impl_->broadPhaseLayers, impl_->objectVsBroadPhaseFilter, impl_->objectPairFilter);
    impl_->system->SetGravity(JPH::Vec3(0.0f, -GRAVITY, 0.0f));
    impl_->ready = true;
    return true;
}

void PhysicsWorld::Shutdown() {
    if (!impl_ || !impl_->ready) return;
    impl_->ready = false;
    impl_->system.reset();
    impl_->jobSystem.reset();
    impl_->tempAllocator.reset();

    if (--instanceCount == 0) {
        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
    }
}

bool PhysicsWorld::IsReady() const {
    return impl_->ready;
}

BodyHandle PhysicsWorld::AddBody(const BodyDesc& desc) {
    if (!impl_->ready) return kInvalidBody;

    JPH::BodyCreationSettings settings(
        MakeShape(desc.halfExtents, desc.shape),
        JPH::RVec3(desc.position[0], desc.position[1], desc.position[2]),
        ToQuat(desc.rotation),
        desc.anchored ? JPH::EMotionType::Kinematic : JPH::EMotionType::Dynamic,
        desc.anchored ? Layers::NON_MOVING : Layers::MOVING);
    settings.mFriction = desc.friction;
    settings.mRestitution = desc.restitution;
    settings.mIsSensor = !desc.canCollide;
    settings.mMaxLinearVelocity = 2000.0f;

    JPH::BodyID id = impl_->Bodies().CreateAndAddBody(
        settings, desc.anchored ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
    if (id.IsInvalid()) return kInvalidBody;
    return id.GetIndexAndSequenceNumber();
}

void PhysicsWorld::Remove(BodyHandle body) {
    if (!impl_->ready || body == kInvalidBody) return;
    impl_->Bodies().RemoveBody(ToId(body));
    impl_->Bodies().DestroyBody(ToId(body));
}

void PhysicsWorld::SetTransform(BodyHandle body, const float position[3], const float rotation[4]) {
    impl_->Bodies().SetPositionAndRotation(
        ToId(body), JPH::RVec3(ToVec3(position)), ToQuat(rotation), JPH::EActivation::Activate);
}

void PhysicsWorld::MoveKinematic(
    BodyHandle body, const float position[3], const float rotation[4], float dt) {
    impl_->Bodies().MoveKinematic(ToId(body), JPH::RVec3(ToVec3(position)), ToQuat(rotation), dt);
}

void PhysicsWorld::StopKinematic(BodyHandle body) {
    impl_->Bodies().SetLinearAndAngularVelocity(ToId(body), JPH::Vec3::sZero(), JPH::Vec3::sZero());
}

void PhysicsWorld::SetAnchored(BodyHandle body, bool anchored) {
    auto& bodies = impl_->Bodies();
    JPH::BodyID id = ToId(body);
    bodies.SetMotionType(
        id,
        anchored ? JPH::EMotionType::Kinematic : JPH::EMotionType::Dynamic,
        JPH::EActivation::Activate);
    bodies.SetObjectLayer(id, anchored ? Layers::NON_MOVING : Layers::MOVING);
    if (anchored) StopKinematic(body);
}

void PhysicsWorld::SetCanCollide(BodyHandle body, bool canCollide) {
    JPH::BodyLockWrite lock(impl_->system->GetBodyLockInterface(), ToId(body));
    if (lock.Succeeded()) lock.GetBody().SetIsSensor(!canCollide);
}

void PhysicsWorld::SetShape(BodyHandle body, const float halfExtents[3], ShapeKind shape) {
    impl_->Bodies().SetShape(
        ToId(body), MakeShape(halfExtents, shape), true, JPH::EActivation::Activate);
}

void PhysicsWorld::SetLinearVelocity(BodyHandle body, const float velocity[3]) {
    auto& bodies = impl_->Bodies();
    bodies.SetLinearVelocity(ToId(body), ToVec3(velocity));
    bodies.ActivateBody(ToId(body));
}

void PhysicsWorld::GetTransform(BodyHandle body, float position[3], float rotation[4]) const {
    JPH::RVec3 p;
    JPH::Quat q;
    impl_->Bodies().GetPositionAndRotation(ToId(body), p, q);
    position[0] = static_cast<float>(p.GetX());
    position[1] = static_cast<float>(p.GetY());
    position[2] = static_cast<float>(p.GetZ());
    rotation[0] = q.GetX();
    rotation[1] = q.GetY();
    rotation[2] = q.GetZ();
    rotation[3] = q.GetW();
}

void PhysicsWorld::GetLinearVelocity(BodyHandle body, float velocity[3]) const {
    JPH::Vec3 v = impl_->Bodies().GetLinearVelocity(ToId(body));
    velocity[0] = v.GetX();
    velocity[1] = v.GetY();
    velocity[2] = v.GetZ();
}

bool PhysicsWorld::IsActive(BodyHandle body) const {
    return impl_->Bodies().IsActive(ToId(body));
}

void PhysicsWorld::Step(float dt) {
    if (!impl_->ready || dt <= 0.0f) return;
    impl_->system->Update(dt, 1, impl_->tempAllocator.get(), impl_->jobSystem.get());
}

} // namespace physics

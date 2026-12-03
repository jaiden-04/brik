#include "subsystems/physics/PhysicsSync.h"

#include "bootstrap/instances/Part.h"
#include "bootstrap/instances/Workspace.h"
#include "subsystems/physics/PhysicsWorld.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

namespace physics {

namespace {

constexpr double FIXED_STEP = 1.0 / 60.0;
constexpr int MAX_STEPS_PER_FRAME = 4;

void MatrixToQuat(const float r[9], float q[4]) {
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

void QuatToMatrix(const float q[4], float r[9]) {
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

bool SameCFrame(const CFrame& a, const CFrame& b) {
    return std::memcmp(a.R, b.R, sizeof(a.R)) == 0
        && a.p.x == b.p.x && a.p.y == b.p.y && a.p.z == b.p.z;
}

bool SameSize(const ::Vector3& a, const ::Vector3& b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

ShapeKind KindOf(PartShape shape) {
    switch (shape) {
    case PartShape::Ball: return ShapeKind::Sphere;
    case PartShape::Cylinder: return ShapeKind::Cylinder;
    case PartShape::Wedge: return ShapeKind::Wedge;
    default: return ShapeKind::Box;
    }
}

struct Pose {
    float position[3];
    float rotation[4];
};

Pose PoseOf(const CFrame& cf) {
    Pose pose{{cf.p.x, cf.p.y, cf.p.z}, {0, 0, 0, 1}};
    MatrixToQuat(cf.R, pose.rotation);
    return pose;
}

void HalfExtentsOf(const ::Vector3& size, float out[3]) {
    out[0] = size.x * 0.5f;
    out[1] = size.y * 0.5f;
    out[2] = size.z * 0.5f;
}

struct Tracked {
    std::shared_ptr<Part> part;
    BodyHandle body{kInvalidBody};
    CFrame lastCFrame;
    ::Vector3 lastSize{};
    PartShape lastShape{PartShape::Block};
    bool anchored{false};
    bool canCollide{true};
    bool kinematicMoving{false};
};

} // namespace

struct PhysicsSync::Impl {
    PhysicsWorld world;
    std::unordered_map<Part*, Tracked> tracked;
    double accumulator = 0.0;

    void Track(const std::shared_ptr<Part>& part) {
        BodyDesc desc;
        Pose pose = PoseOf(part->CF);
        std::copy(pose.position, pose.position + 3, desc.position);
        std::copy(pose.rotation, pose.rotation + 4, desc.rotation);
        HalfExtentsOf(part->Size, desc.halfExtents);
        desc.shape = KindOf(part->Shape);
        desc.anchored = part->Anchored;
        desc.canCollide = part->CanCollide;
        desc.friction = part->Friction;
        desc.restitution = 0.1f;

        Tracked entry;
        entry.part = part;
        entry.body = world.AddBody(desc);
        entry.lastCFrame = part->CF;
        entry.lastSize = part->Size;
        entry.lastShape = part->Shape;
        entry.anchored = part->Anchored;
        entry.canCollide = part->CanCollide;

        if (entry.body != kInvalidBody && !part->Anchored && part->VelocityDirty) {
            float velocity[3] = {part->Velocity.x, part->Velocity.y, part->Velocity.z};
            world.SetLinearVelocity(entry.body, velocity);
        }
        part->VelocityDirty = false;
        tracked.emplace(part.get(), entry);
    }

    // Pushes anything a script changed since the last step into the body.
    void PushScriptChanges(Tracked& entry, float stepTime) {
        Part& part = *entry.part;

        if (!SameSize(part.Size, entry.lastSize) || part.Shape != entry.lastShape) {
            float half[3];
            HalfExtentsOf(part.Size, half);
            world.SetShape(entry.body, half, KindOf(part.Shape));
            entry.lastSize = part.Size;
            entry.lastShape = part.Shape;
        }
        if (part.Anchored != entry.anchored) {
            world.SetAnchored(entry.body, part.Anchored);
            entry.anchored = part.Anchored;
            entry.kinematicMoving = false;
        }
        if (part.CanCollide != entry.canCollide) {
            world.SetCanCollide(entry.body, part.CanCollide);
            entry.canCollide = part.CanCollide;
        }

        bool moved = !SameCFrame(part.CF, entry.lastCFrame);
        Pose pose = PoseOf(part.CF);
        if (entry.anchored) {
            if (moved) {
                world.MoveKinematic(entry.body, pose.position, pose.rotation, stepTime);
                entry.kinematicMoving = true;
            } else if (entry.kinematicMoving) {
                world.StopKinematic(entry.body);
                entry.kinematicMoving = false;
            }
        } else if (moved) {
            world.SetTransform(entry.body, pose.position, pose.rotation);
        }
        entry.lastCFrame = part.CF;

        if (part.VelocityDirty) {
            if (!entry.anchored) {
                float velocity[3] = {part.Velocity.x, part.Velocity.y, part.Velocity.z};
                world.SetLinearVelocity(entry.body, velocity);
            }
            part.VelocityDirty = false;
        }
    }

    void PullSimulatedState(Tracked& entry) {
        if (entry.anchored || !world.IsActive(entry.body)) return;

        Pose pose{};
        world.GetTransform(entry.body, pose.position, pose.rotation);
        Part& part = *entry.part;
        part.CF.p = Vector3Game{pose.position[0], pose.position[1], pose.position[2]};
        QuatToMatrix(pose.rotation, part.CF.R);
        part.MarkChanged(Prop::CFrame);
        entry.lastCFrame = part.CF;

        float velocity[3];
        world.GetLinearVelocity(entry.body, velocity);
        part.Velocity = Vector3Game{velocity[0], velocity[1], velocity[2]};
    }
};

PhysicsSync::PhysicsSync() : impl_(std::make_unique<Impl>()) {}

PhysicsSync::~PhysicsSync() {
    if (!impl_) return;
    for (auto& [_, entry] : impl_->tracked) impl_->world.Remove(entry.body);
    impl_->tracked.clear();
    impl_->world.Shutdown();
}

bool PhysicsSync::Init(int workerThreads) {
    return impl_->world.Init(workerThreads);
}

void PhysicsSync::Step(Workspace& workspace, double dt) {
    if (!impl_->world.IsReady()) return;

    impl_->accumulator += std::min(dt, 0.25);
    int steps = static_cast<int>(impl_->accumulator / FIXED_STEP);
    if (steps == 0) return;
    if (steps > MAX_STEPS_PER_FRAME) {
        // Falling behind: simulate a bounded amount and drop the rest.
        steps = MAX_STEPS_PER_FRAME;
        impl_->accumulator = 0.0;
    } else {
        impl_->accumulator -= steps * FIXED_STEP;
    }
    float stepTime = static_cast<float>(steps * FIXED_STEP);

    std::unordered_set<Part*> present;
    present.reserve(workspace.parts.size());
    for (const auto& part : workspace.parts) {
        if (!part || !part->Alive) continue;
        present.insert(part.get());

        auto it = impl_->tracked.find(part.get());
        if (it == impl_->tracked.end()) {
            impl_->Track(part);
        } else if (it->second.body != kInvalidBody) {
            impl_->PushScriptChanges(it->second, stepTime);
        }
    }

    for (auto it = impl_->tracked.begin(); it != impl_->tracked.end();) {
        if (present.count(it->first) == 0) {
            impl_->world.Remove(it->second.body);
            it = impl_->tracked.erase(it);
        } else {
            ++it;
        }
    }

    for (int i = 0; i < steps; ++i) impl_->world.Step(static_cast<float>(FIXED_STEP));

    for (auto& [_, entry] : impl_->tracked) {
        if (entry.body != kInvalidBody) impl_->PullSimulatedState(entry);
    }
}

} // namespace physics

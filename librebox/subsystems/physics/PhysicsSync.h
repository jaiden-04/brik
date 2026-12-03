#pragma once
// Keeps a PhysicsWorld body for every Part under Workspace and copies state
// both ways: script-made changes go into the bodies, simulated motion of
// unanchored parts comes back into Part::CF and Part::Velocity.
#include <memory>

struct Workspace;

namespace physics {

class PhysicsSync {
public:
    PhysicsSync();
    ~PhysicsSync();

    bool Init(int workerThreads = -1); // see PhysicsWorld::Init
    void Step(Workspace& workspace, double dt);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace physics

#pragma once
// Instances whose only job is to hold others: Folder and Model, and the
// storage services. A Model will grow PrimaryPart/pivot support later.
#include "bootstrap/Instance.h"
#include "bootstrap/services/Service.h"

struct Folder : Instance {
    explicit Folder(std::string name = "Folder") : Instance(std::move(name), InstanceClass::Folder) {}
};

// Not "Model": raylib already has a global type by that name.
struct ModelInstance : Instance {
    explicit ModelInstance(std::string name = "Model") : Instance(std::move(name), InstanceClass::Model) {}
};

// Replicated to every client; for shared assets and (later) RemoteEvents.
struct ReplicatedStorage : Service {
    ReplicatedStorage() : Service("ReplicatedStorage", InstanceClass::ReplicatedStorage) {}
};

// Server only: never replicated.
struct ServerStorage : Service {
    ServerStorage() : Service("ServerStorage", InstanceClass::ServerStorage) {}
};

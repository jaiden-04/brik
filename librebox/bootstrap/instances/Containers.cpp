#include "bootstrap/instances/Containers.h"

static Instance::Registrar registerFolder("Folder", [] { return std::make_shared<Folder>(); });
static Instance::Registrar registerModel("Model", [] { return std::make_shared<ModelInstance>(); });
static Instance::Registrar registerReplicatedStorage("ReplicatedStorage", [] {
    return std::make_shared<ReplicatedStorage>();
});
static Instance::Registrar registerServerStorage("ServerStorage", [] {
    return std::make_shared<ServerStorage>();
});

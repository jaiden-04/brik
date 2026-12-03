#pragma once
// Reads and writes replicated properties (see Prop in Instance.h). Each Prop
// has one fixed value type, so values travel without type tags.
#include "bootstrap/Instance.h"
#include "subsystems/networking/Protocol.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace net {

// Classes the server sends to clients. Anything else (scripts, cameras) and
// everything under it stays on the server.
bool IsReplicable(InstanceClass cls);

// The properties sent when an instance is created, beyond Name and Parent
// (which Create carries itself) and Attributes (sent as their own block).
const std::vector<Prop>& CreationProps(InstanceClass cls);

// Writes [u8 prop][value]. Parent writes the parent's NetId.
void WriteProp(ByteWriter& out, const Instance& instance, Prop prop);

// Reads one [u8 prop][value] and applies it. Parent is resolved through
// findById; returns false if the data is malformed.
bool ReadProp(ByteReader& in, Instance& instance, const std::function<Instance*(uint32_t)>& findById);

void WriteAttributes(ByteWriter& out, const Instance& instance);
// Replaces instance's attributes with the ones read.
bool ReadAttributes(ByteReader& in, Instance& instance);

} // namespace net

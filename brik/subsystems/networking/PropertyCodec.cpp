#include "subsystems/networking/PropertyCodec.h"

#include "bootstrap/instances/BasePart.h"
#include "bootstrap/services/Lighting.h"

namespace net {

namespace {

const BasePart* AsPart(const Instance& instance) {
    return instance.Class == InstanceClass::Part ? static_cast<const BasePart*>(&instance) : nullptr;
}

BasePart* AsPart(Instance& instance) {
    return instance.Class == InstanceClass::Part ? static_cast<BasePart*>(&instance) : nullptr;
}

const Lighting* AsLighting(const Instance& instance) {
    return instance.Class == InstanceClass::Lighting ? static_cast<const Lighting*>(&instance) : nullptr;
}

Lighting* AsLighting(Instance& instance) {
    return instance.Class == InstanceClass::Lighting ? static_cast<Lighting*>(&instance) : nullptr;
}

void PutColor(ByteWriter& out, const Color3& color) {
    out.PutVector3(color.r, color.g, color.b);
}

bool GetColor(ByteReader& in, Color3& color) {
    return in.GetVector3(color.r, color.g, color.b);
}

bool GetBool(ByteReader& in, bool& value) {
    uint8_t byte = 0;
    if (!in.Get(byte)) return false;
    value = byte != 0;
    return true;
}

bool GetFinite(ByteReader& in, float& value) {
    return in.Get(value) && std::isfinite(value);
}

} // namespace

bool IsReplicable(InstanceClass cls) {
    switch (cls) {
    case InstanceClass::Part:
    case InstanceClass::Folder:
    case InstanceClass::Model:
        return true;
    default:
        return false;
    }
}

const std::vector<Prop>& CreationProps(InstanceClass cls) {
    static const std::vector<Prop> none;
    static const std::vector<Prop> part = {
        Prop::CFrame, Prop::Size, Prop::Color, Prop::Transparency, Prop::Anchored,
        Prop::CanCollide, Prop::Shape, Prop::CastShadow, Prop::Reflectance,
    };
    static const std::vector<Prop> lighting = {Prop::ClockTime, Prop::Brightness, Prop::Ambient};
    switch (cls) {
    case InstanceClass::Part: return part;
    case InstanceClass::Lighting: return lighting;
    default: return none;
    }
}

void WriteProp(ByteWriter& out, const Instance& instance, Prop prop) {
    out.Put(static_cast<uint8_t>(prop));
    const BasePart* part = AsPart(instance);
    const Lighting* lighting = AsLighting(instance);

    switch (prop) {
    case Prop::Name:
        out.PutString(instance.Name);
        return;
    case Prop::Parent: {
        auto parent = instance.Parent.lock();
        out.PutVar(parent ? parent->NetId : 0);
        return;
    }
    case Prop::CFrame:
        if (part) out.PutCFrame(part->CF.R, part->CF.p.x, part->CF.p.y, part->CF.p.z);
        return;
    case Prop::Size:
        if (part) out.PutVector3(part->Size.x, part->Size.y, part->Size.z);
        return;
    case Prop::Color:
        if (part) PutColor(out, part->Color);
        return;
    case Prop::Transparency:
        if (part) out.Put(part->Transparency);
        return;
    case Prop::Reflectance:
        if (part) out.Put(part->Reflectance);
        return;
    case Prop::Anchored:
        if (part) out.Put(static_cast<uint8_t>(part->Anchored));
        return;
    case Prop::CanCollide:
        if (part) out.Put(static_cast<uint8_t>(part->CanCollide));
        return;
    case Prop::CastShadow:
        if (part) out.Put(static_cast<uint8_t>(part->CastShadow));
        return;
    case Prop::Shape:
        if (part) out.Put(static_cast<uint8_t>(part->Shape));
        return;
    case Prop::ClockTime:
        if (lighting) out.Put(static_cast<float>(lighting->ClockTime));
        return;
    case Prop::Brightness:
        if (lighting) out.Put(static_cast<float>(lighting->Brightness));
        return;
    case Prop::Ambient:
        if (lighting) PutColor(out, lighting->Ambient);
        return;
    case Prop::Attributes:
        // Attributes travel in their own message.
        return;
    }
}

bool ReadProp(ByteReader& in, Instance& instance, const std::function<Instance*(uint32_t)>& findById) {
    uint8_t raw = 0;
    if (!in.Get(raw)) return false;
    auto prop = static_cast<Prop>(raw);
    BasePart* part = AsPart(instance);
    Lighting* lighting = AsLighting(instance);

    // A property that doesn't belong to this class means the two ends
    // disagree about the protocol: stop rather than misread what follows.
    auto needPart = [&]() { return part != nullptr; };
    auto needLighting = [&]() { return lighting != nullptr; };

    switch (prop) {
    case Prop::Name: {
        std::string name;
        if (!in.GetString(name)) return false;
        instance.SetName(name);
        return true;
    }
    case Prop::Parent: {
        uint32_t parentId = 0;
        if (!in.GetVar(parentId)) return false;
        Instance* parent = parentId ? findById(parentId) : nullptr;
        instance.SetParent(parent ? parent->shared_from_this() : nullptr);
        return true;
    }
    case Prop::CFrame: {
        CFrame cframe;
        if (!needPart() || !in.GetCFrame(cframe.R, cframe.p.x, cframe.p.y, cframe.p.z)) return false;
        part->CF = cframe;
        return true;
    }
    case Prop::Size: {
        float x, y, z;
        if (!needPart() || !in.GetVector3(x, y, z)) return false;
        part->Size = ::Vector3{x, y, z};
        return true;
    }
    case Prop::Color:
        return needPart() && GetColor(in, part->Color);
    case Prop::Transparency:
        return needPart() && GetFinite(in, part->Transparency);
    case Prop::Reflectance:
        return needPart() && GetFinite(in, part->Reflectance);
    case Prop::Anchored:
        return needPart() && GetBool(in, part->Anchored);
    case Prop::CanCollide:
        return needPart() && GetBool(in, part->CanCollide);
    case Prop::CastShadow:
        return needPart() && GetBool(in, part->CastShadow);
    case Prop::Shape: {
        uint8_t shape = 0;
        if (!needPart() || !in.Get(shape) || shape > static_cast<uint8_t>(PartShape::Wedge)) return false;
        part->Shape = static_cast<PartShape>(shape);
        return true;
    }
    case Prop::ClockTime: {
        float value = 0;
        if (!needLighting() || !GetFinite(in, value)) return false;
        lighting->ClockTime = value;
        return true;
    }
    case Prop::Brightness: {
        float value = 0;
        if (!needLighting() || !GetFinite(in, value)) return false;
        lighting->Brightness = value;
        return true;
    }
    case Prop::Ambient:
        return needLighting() && GetColor(in, lighting->Ambient);
    case Prop::Attributes:
        return false;
    }
    return false;
}

void WriteAttributes(ByteWriter& out, const Instance& instance) {
    out.PutVar(static_cast<uint32_t>(instance.Attributes.size()));
    for (const auto& [name, value] : instance.Attributes) {
        out.PutString(name);
        if (const bool* flag = std::get_if<bool>(&value)) {
            out.Put(AttributeType::Bool);
            out.Put(static_cast<uint8_t>(*flag));
        } else if (const double* number = std::get_if<double>(&value)) {
            out.Put(AttributeType::Number);
            out.Put(*number);
        } else if (const std::string* text = std::get_if<std::string>(&value)) {
            out.Put(AttributeType::String);
            out.PutString(*text);
        } else if (const ::Vector3* vector = std::get_if<::Vector3>(&value)) {
            out.Put(AttributeType::Vector3);
            out.PutVector3(vector->x, vector->y, vector->z);
        } else if (const ::Color* color = std::get_if<::Color>(&value)) {
            out.Put(AttributeType::Color);
            out.Put(*color);
        }
    }
}

bool ReadAttributes(ByteReader& in, Instance& instance) {
    uint32_t count = 0;
    if (!in.GetVar(count)) return false;
    std::unordered_map<std::string, Attribute> attributes;
    for (uint32_t i = 0; i < count; ++i) {
        std::string name;
        AttributeType type{};
        if (!in.GetString(name) || !in.Get(type)) return false;
        switch (type) {
        case AttributeType::Bool: {
            bool value = false;
            if (!GetBool(in, value)) return false;
            attributes[name] = value;
            break;
        }
        case AttributeType::Number: {
            double value = 0;
            if (!in.Get(value)) return false;
            attributes[name] = value;
            break;
        }
        case AttributeType::String: {
            std::string value;
            if (!in.GetString(value)) return false;
            attributes[name] = std::move(value);
            break;
        }
        case AttributeType::Vector3: {
            ::Vector3 value{};
            if (!in.GetVector3(value.x, value.y, value.z)) return false;
            attributes[name] = value;
            break;
        }
        case AttributeType::Color: {
            ::Color value{};
            if (!in.Get(value)) return false;
            attributes[name] = value;
            break;
        }
        default:
            return false;
        }
    }
    instance.Attributes = std::move(attributes);
    return true;
}

} // namespace net

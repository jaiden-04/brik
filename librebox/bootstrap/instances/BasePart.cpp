#include "bootstrap/instances/BasePart.h"
#include "core/logging/Logging.h"
#include <cstring>
#include <cmath>

const char* PartShapeName(PartShape shape) {
    switch (shape) {
    case PartShape::Ball: return "Ball";
    case PartShape::Cylinder: return "Cylinder";
    case PartShape::Wedge: return "Wedge";
    default: return "Block";
    }
}

bool PartShapeFromName(const char* name, PartShape& out) {
    // Accept "Ball" as well as "Enum.PartType.Ball" until there is an Enum library.
    if (const char* dot = std::strrchr(name, '.')) name = dot + 1;
    static const PartShape all[] = {PartShape::Ball, PartShape::Block, PartShape::Cylinder, PartShape::Wedge};
    for (PartShape shape : all) {
        if (std::strcmp(name, PartShapeName(shape)) == 0) { out = shape; return true; }
    }
    return false;
}

static inline float rad2deg(float r){ return r * 57.29577951308232f; }
static inline float deg2rad(float d){ return d * 0.017453292519943295f; }

BasePart::BasePart(std::string name, InstanceClass cls)
    : Instance(std::move(name), cls), CF{} {
    LOGD("BasePart created '%s' (Transparency=%.2f, Color=%.2f,%.2f,%.2f)", 
         Name.c_str(), Transparency, Color.r, Color.g, Color.b);
}

BasePart::~BasePart() = default;

bool BasePart::LuaGet(lua_State* L, const char* key) const {
    if (std::strcmp(key, "CFrame") == 0) {
        lb::push(L, CF);
        return true;
    }
    if (std::strcmp(key, "Position") == 0) {
        lb::push(L, CF.p);
        return true;
    }
    if (std::strcmp(key, "Orientation") == 0) {
        float rx, ry, rz;
        CF.toEulerAnglesXYZ(rx, ry, rz);
        lb::push(L, Vector3Game{ rad2deg(rx), rad2deg(ry), rad2deg(rz) });
        return true;
    }
    if (std::strcmp(key, "Size") == 0) {
        lb::push(L, Vector3Game::fromRay(Size));
        return true;
    }
    if (std::strcmp(key, "Transparency") == 0) {
        lua_pushnumber(L, Transparency);
        return true;
    }
    if (std::strcmp(key, "Color") == 0) {
        lb::push(L, Color3{ Color.r, Color.g, Color.b });
        return true;
    }
    if (std::strcmp(key, "Shape") == 0) {
        lua_pushstring(L, PartShapeName(Shape));
        return true;
    }
    if (std::strcmp(key, "Anchored") == 0) {
        lua_pushboolean(L, Anchored);
        return true;
    }
    if (std::strcmp(key, "CanCollide") == 0) {
        lua_pushboolean(L, CanCollide);
        return true;
    }
    if (std::strcmp(key, "AssemblyLinearVelocity") == 0 || std::strcmp(key, "Velocity") == 0) {
        lb::push(L, Velocity);
        return true;
    }
    return false;
}

bool BasePart::LuaSet(lua_State* L, const char* key, int valueIndex) {
    if (std::strcmp(key, "CFrame") == 0) {
        const auto* cf = lb::check<CFrame>(L, valueIndex);
        SetCFrame(*cf);
        return true;
    }
    if (std::strcmp(key, "Position") == 0) {
        const auto* v = lb::check<Vector3Game>(L, valueIndex);
        CFrame moved = CF;
        moved.p = *v;
        SetCFrame(moved);
        return true;
    }
    if (std::strcmp(key, "Orientation") == 0) {
        const auto* vdeg = lb::check<Vector3Game>(L, valueIndex);
        CFrame rot = CFrame::fromEulerAnglesXYZ(
            deg2rad(vdeg->x), deg2rad(vdeg->y), deg2rad(vdeg->z));
        // replace rotation, keep translation
        CFrame turned = CF;
        for(int i=0;i<9;i++) turned.R[i] = rot.R[i];
        SetCFrame(turned);
        return true;
    }
    if (std::strcmp(key, "Size") == 0) {
        const auto* v = lb::check<Vector3Game>(L, valueIndex);
        Size = v->toRay();
        MarkChanged(Prop::Size);
        return true;
    }
    if (std::strcmp(key, "Transparency") == 0) {
        Transparency = (float)luaL_checknumber(L, valueIndex);
        MarkChanged(Prop::Transparency);
        return true;
    }
    if (std::strcmp(key, "Color") == 0) {
        const auto* c = lb::check<Color3>(L, valueIndex);
        Color = { c->r, c->g, c->b };
        MarkChanged(Prop::Color);
        return true;
    }
    if (std::strcmp(key, "Shape") == 0) {
        // No Enum library yet, so Shape takes the enum item's name.
        const char* name = luaL_checkstring(L, valueIndex);
        if (!PartShapeFromName(name, Shape))
            luaL_error(L, "'%s' is not a valid Shape (expected \"Block\", \"Ball\", \"Cylinder\" or \"Wedge\")", name);
        MarkChanged(Prop::Shape);
        return true;
    }
    if (std::strcmp(key, "Anchored") == 0) {
        Anchored = lua_toboolean(L, valueIndex) != 0;
        MarkChanged(Prop::Anchored);
        return true;
    }
    if (std::strcmp(key, "CanCollide") == 0) {
        CanCollide = lua_toboolean(L, valueIndex) != 0;
        MarkChanged(Prop::CanCollide);
        return true;
    }
    if (std::strcmp(key, "AssemblyLinearVelocity") == 0 || std::strcmp(key, "Velocity") == 0) {
        Velocity = *lb::check<Vector3Game>(L, valueIndex);
        VelocityDirty = true;
        return true;
    }
    return false;
}

#pragma once
#include "bootstrap/Instance.h"
#include "core/datatypes/Vector3Game.h"
#include "core/datatypes/CFrame.h"
#include "core/datatypes/Color3.h"

// Forward declare Lua
struct lua_State;

// Values match the order of the Enum.PartType items.
enum class PartShape : uint8_t { Ball = 0, Block = 1, Cylinder = 2, Wedge = 3 };

const char* PartShapeName(PartShape shape);
bool PartShapeFromName(const char* name, PartShape& out);

struct BasePart : Instance {
    PartShape Shape{PartShape::Block};
    // Skipped by this process's renderer only; never replicated. Used so a
    // player doesn't see their own avatar from inside it.
    bool HiddenLocally{false};

    ::Vector3 Size{1.0f,1.0f,1.0f};

    // Store transform internally as a CFrame (position + rotation)
    CFrame CF; 

    float Transparency{0.0f};
    float Reflectance{0.0f};

    bool Anchored{false};
    bool CanCollide{true};
    bool CanTouch{true};
    bool CastShadow{true};

    float Density{1.0f};
    float Friction{0.3f};
    float Elasticity{0.5f};

    Color3 Color{0.63f, 0.63f, 0.63f}; // default white

    // Physics state. Velocity is written back by the physics step; scripts
    // set VelocityDirty so the next step pushes their value into the body.
    Vector3Game Velocity{0.0f, 0.0f, 0.0f};
    bool VelocityDirty{false};

    BasePart(std::string name, InstanceClass cls);

    // Moves the part and records the change for replication. Engine code
    // should use this rather than writing CF directly.
    void SetCFrame(const CFrame& cframe) {
        CF = cframe;
        MarkChanged(Prop::CFrame);
    }

    ~BasePart() override;

    bool LuaGet(lua_State* L, const char* key) const override;
    bool LuaSet(lua_State* L, const char* key, int valueIndex) override;
};

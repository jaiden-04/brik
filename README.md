# Librebox Engine (demo)
<div style="display:flex; align-items:center; gap:20px; margin:10px 0;">
  <a href="https://discord.gg/N66awhg7" style="text-decoration:none;">
    <img src="https://img.shields.io/badge/Discord-5865F2?logo=discord&logoColor=white&style=for-the-badge" alt="Discord"/>
  </a>
  <a href="https://github.com/librebox-devs/librebox-demo/releases" style="text-decoration:none;">
    <img src="https://img.shields.io/badge/Download_Releases-000000?logo=github&logoColor=white&style=for-the-badge" alt="Download Releases"/>
  </a>
</div>

<br/>
<p>
  <img src="repo/LibreboxLogo.png" alt="Alt text" width="350"/>
</p>

## Open-source Luau 3D engine (API-compatible)

<div style="display:flex; flex-wrap:wrap; align-items:flex-start; gap:10px;">
  <img src="repo/example2.gif" alt="Demo gif" width="256"/>
  <img src="repo/example3.gif" alt="Demo gif" width="256"/>
  <div style="flex-basis:100%; height:0;"></div> <!-- forces new row -->
  <img src="repo/example4.gif" alt="Demo gif" style="height:256px; width:auto;">
</div>
<img src="repo/example6.gif" alt="Demo gif" width="256"/>

### What is Librebox?
Librebox is an open-source game engine powered by Luau. It delivers a sandbox-style API and development model inspired by popular sandbox engines, so existing Luau code runs with minimal changes.

### Why Librebox?
Librebox gives developers full agency over their games - from the code to the engine. Build immersive experiences with a familiar interface while maintaining complete ownership of your platform.

### Example

Create a part in the Workspace, while rotating and cycling its color.
```lua
-- examples/part_example.lua
local part = Instance.new("Part") -- Create a part
part.Anchored = true -- compat
part.Color = Color3.new(1,0,0) -- Make the part red
part.Position = Vector3.new(0,2.5,0) -- Position it
part.Parent = workspace -- Put it into workspace

local rs = game:GetService("RunService")
local t = 0

rs.RenderStepped:Connect(function(dt)
	t += dt
	part.CFrame = CFrame.new(part.Position) * CFrame.Angles(0, t, 0) -- rotate in place with CFrame
	part.Color = Color3.fromHSV((t*0.2 % 1), 1, 1) -- set part color
end)
```
```
> ./LibreboxPlayer.exe examples/part_example.lua
```
<img src="repo/example3.gif" alt="Demo gif" width="256"/>

### Compatibility

Librebox is currently in demo stage (it implements a limited subset of its planned API), but here is what is supported:

- Basic scene rendering
  - Lighting, shadows, ambient, skybox
    - Parts render within `game.Workspace`
  - Basic camera movement
  - Based on 'Libre-1' (to change in the future)
- Standard data types
  - `CFrame`, `Vector3`, `Color3`, `Random`
  - `game`, `script`, `workspace`
- Instance System
  - Nearly complete Instance API (missing `:WaitForChild()`)
  - `<instance>.Parent`
  - `:Destroy()`, `:Clone()`
- Parts
  - Implements `BasePart`
  - `Instance.new("Part")`
  - `Part.Color`, `Part.Transparency`, `Part.Size`
  - `Part.Position`, `Part.CFrame`
  - More support in the future
- Client-sided services
  - `Workspace`
    - `workspace.CurrentCamera`
    - Default rendering stage
  - `RunService`
    - All five standard stages, including `RenderStep` and `HeartBeat`
    - `game.RunService.RenderStepped:Wait()`, `:Connect()`
  - `Lighting`
    - `game.Lighting.Ambient`
    - `game.Lighting.ShadowSoftness`
    - `game.Lighting.ClockTime`
    - `game.Lighting.Brightness`
  - `game:GetService()`
- Luau script support
  - Highly capable 'Hyperball' task scheduler
  - `RBXScriptSignal`, Event binding, connections
  - Coroutines, Scripts, LocalScripts
  - `task.spawn`, `task.wait`, `task.delay`
  - Luau optimization enabled by default
- Window handling and fullscreen optimization
---

### Download
[Download releases here.](https://github.com/librebox-devs/librebox-demo/releases)

### To Be Added

Of course, this is just a rendering demo. Librebox is extensible and easily supports the additions of new services and features. 

In the next release, we will incorporate `UserInputService` and `StarterPlayer`, turning Librebox into an actual interactive engine.

### Platforms
Librebox currently supports Windows, but **can easily be ported anywhere**. The only dependencies are 'raylib' -- and raylib is already cross-platform.

* Windows 7+ (`.exe`)
  * Standalone executable (LibreboxPlayer.exe)
  
### Future Support

Right now, Librebox compatibility is limited. This is currently a demo (not even a release!). In future releases, you can expect the following:

* Physics
  * Collision events, aspects
* Mesh support
* game.Players, Player
* UserInputService, ContextActionService
* Image rendering, decals
* Onscreen GUIs
* Materials, stronger rendering

And, in the future.
* Replication support (and Servers)

Librebox is on its way to becoming a fully fledged engine -- just like Godot, or Unity, you can transfer your current Lua skills into Librebox, and create **games you own.**

### The future of Librebox

In future releases, it could be entirely possible to:

* Create a game within the Librebox Editor (assets and scripts)
* Deploy a Librebox server (just like a Minecraft server)
* Implement your own monetization
* Get the full user experience, and professional game development
  * No platform dependency
* Use your own APIs or rewrite the source code

This is entirely feasible, and, in fact, a good point for the existence of Librebox. However, what we'd like to implement first is full client compatiblity (proper rendering, APIs). Then, this makes it easier to move on to servers.

And best of all, it is copyright free and open source (Librebox is just an environment.) 

### Usage and Documentation

I'll add this ASAP. For building dependencies, use the 'build_dependencies.bat' script, and for building the engine, `build_engine.bat`
For the .exe, you can specify a path either as the first argument (lua script only), or as ``--path`` (script or folder). 
LibreboxPlayer.exe includes three arguments: ``--no-place``, ``--target-fps``, and ``--path``.

``--no-place``: (FLAG) Does not execute the default place initialization script (this includes the Baseplate.)
``--target-fps``: Strict the FPS to a certain value (default monitor refresh rate)
``--path``: Path to script

### Multiplayer and physics

Librebox builds three programs:

| Program | What it is |
| --- | --- |
| `LibreboxPlayer` | The game window. Plays alone, hosts a game you also play in, or joins one. |
| `LibreboxServer` | A dedicated server with no window or GPU needs. Builds on Windows and Linux. |
| `LibreboxBot` | A headless test player for checking and load-testing servers. |

```
> ./LibreboxServer --path mygame/ --zone central          # dedicated server
> ./LibreboxPlayer --server --path mygame/                # host with a window (you play too)
> ./LibreboxPlayer --connect 192.168.1.20                 # join (default port 53640)
> ./LibreboxBot --connect 192.168.1.20 --orbit 500        # a test player that flies in circles
```

Server options (`--help` lists them all): `--port`, `--max-players`,
`--stream-radius <studs>` (default 1024; 0 sends everything), `--tick-rate`,
`--physics-threads` (the server defaults to 0: everything on one core) and
`--log-level`. Linux builds and Proxmox LXC deployment are covered in
[librebox/deploy/linux](librebox/deploy/linux/README.md).

The server runs every script and the physics. It replicates the instance tree
under `Workspace`, `Lighting` and `ReplicatedStorage` (parts, folders, models
and attributes; scripts and `ServerStorage` stay on the server):

- Only changes are sent, as they happen, so a large still map costs nothing per tick.
- Each player is sent the parts within the stream radius of their camera; a
  part and everything inside it arrive and leave together.
- Moving parts are sent unreliably at 30 Hz (about 22 bytes each); the first
  and last move of each burst go reliably. Players render 0.1 s behind the
  server and interpolate, so motion is smooth.
- Joining players are sent the map at up to ~720 KB/s rather than all at once.
- Clients announce their protocol version and get a clear message if it doesn't
  match; stopping a server (Ctrl+C, SIGTERM) tells everyone it is shutting down.

Physics uses [Jolt Physics](https://github.com/jrouwe/JoltPhysics). Unanchored
parts fall and collide; `Anchored`, `CanCollide`, `Shape` and
`AssemblyLinearVelocity` (alias `Velocity`) can be set from scripts. Gravity is
196.2 studs/s². `Part.Shape` takes `"Block"`, `"Ball"`, `"Cylinder"` (along X)
or `"Wedge"` (slope falling towards -Z); `Enum.PartType.<Shape>` written as a
string is accepted too. See `examples/shapes.lua` and `examples/replication-test.lua`.

Not there yet: clients don't run scripts, so there are no `LocalScript`s or
`RemoteEvent`s, and no `Players` service. There is no authentication: run
servers only for players you trust.

### Licenses
This project uses:

- Luau, licensed under the MIT License.  
  Copyright (c) 2025 Roblox Corporation.  
- raylib, licensed under the zlib/libpng License.  
  Copyright (c) 2013-2025 Ramon Santamaria and contributors.
- Jolt Physics, licensed under the MIT License.  
  Copyright (c) 2021 Jorrit Rouwe.
- ENet, licensed under the MIT License.  
  Copyright (c) 2002-2024 Lee Salzman.

### Legal Notice
> Librebox is an independent open-source project. It is not affiliated with or sponsored by any commercial platform. All names and references are for interoperability only. Librebox uses no third-party source code, assets, or proprietary materials.

### Contact
You can send requests or questions at ``librebox.developers@gmail.com``.

---
##### "LIBREBOX IS JUST AN ENVIRONMENT"

# Brik

Brik is a 3D game engine scripted in [Luau](https://luau.org), with an API
modelled on Roblox so existing Luau code ports with few changes. It runs
games on your own infrastructure: a dedicated server simulates the world
and players join it with a lightweight client.

Brik is in early development. It runs scenes of parts with physics and
multiplayer; much of the wider Roblox API is still missing (see
[Not yet supported](#not-yet-supported)).

## Programs

| Program | Purpose |
| --- | --- |
| `BrikPlayer` | The game window. Plays a game alone, hosts one you also play in, or joins a server. Windows. |
| `BrikServer` | Dedicated server with no window or GPU. Windows and Linux. |
| `BrikBot` | Headless test player for checking and load-testing servers. Windows and Linux. |

```
BrikPlayer game.lua                           # play a script on its own
BrikServer --path game/ --zone central        # dedicated server, every .lua in game/
BrikPlayer --server --path game/              # host a game with a window and play in it
BrikPlayer --connect 192.168.1.20             # join a server (default port 53640)
BrikPlayer --connect 192.168.1.20:4000        # join on another port
BrikBot --connect 192.168.1.20 --orbit 500    # test player flying a 500-stud circle
```

Every program lists its options with `--help`.

### Common options

| Option | Meaning |
| --- | --- |
| `--path <file or folder>` | Run a script, or every `.lua` file in a folder (alphabetical). Repeatable. |
| `--no-place` | Skip the default baseplate. |
| `--port <n>` | UDP port (default 53640). |
| `--max-players <n>` | Player limit when hosting (default 32). |
| `--stream-radius <studs>` | Players receive parts within this distance of their camera (default 1024; 0 sends everything). |
| `--physics-threads <n>` | Extra physics threads: 0 keeps physics on the main thread, -1 uses one per spare core. `BrikServer` defaults to 0. |
| `--tick-rate <n>` | Server simulation frames per second (default 60). |
| `--zone <name>` | Name shown in log lines, for telling servers apart. |
| `--log-level <level>` | `debug`, `info`, `warning` or `error` (default `info`). |

`BrikPlayer` also takes `--target-fps <n>`, and `BrikServer` takes
`--no-timestamps`.

### Controls in BrikPlayer

WASD moves the camera, E and Q move up and down, and holding the right mouse
button looks around. In multiplayer, F or a left click throws a block.

## Scripting

Scripts are Luau and run on the server (or in `BrikPlayer` when playing
alone). Supported so far:

- **Globals:** `game`, `workspace`, `script`, `Instance.new`, `print`,
  `task.spawn`, `task.wait`, `task.delay`
- **Data types:** `Vector3`, `CFrame`, `Color3`, `Random`
- **Services:** `Workspace` (with `CurrentCamera`), `RunService`, `Lighting`
  (`ClockTime`, `Brightness`, `Ambient`), `ReplicatedStorage` and
  `ServerStorage`, through `game:GetService` and `game:FindService`
- **Classes:** `Part`, `Folder`, `Model`, `Script`, `LocalScript`, `Camera`
- **Instances:** `Name`, `Parent`, `ClassName`, `Destroy`, `Clone`,
  `ClearAllChildren`, `GetChildren`, `GetDescendants`, `GetFullName`, `IsA`,
  `IsAncestorOf`, `IsDescendantOf`, `FindFirstChild`, `FindFirstChildOfClass`,
  `FindFirstChildWhichIsA`, `FindFirstAncestor` (and its `OfClass` and
  `WhichIsA` forms), `SetAttribute`, `GetAttribute` and `GetAttributes`
- **Parts:** `CFrame`, `Position`, `Orientation`, `Size`, `Color`,
  `Transparency`, `Anchored`, `CanCollide`, `AssemblyLinearVelocity` (alias
  `Velocity`) and `Shape`: `"Block"`, `"Ball"`, `"Cylinder"` (along X) or
  `"Wedge"` (sloping down towards -Z). There is no `Enum` library yet, so
  `Shape` takes the item name as a string.
- **RunService events:** `PreRender` (`RenderStepped`), `PreAnimation`,
  `PreSimulation` (`Stepped`), `PostSimulation` and `Heartbeat`, with
  `Connect`, `Once` and `Wait`

`examples/` has working scripts, including `shapes.lua` and
`replication-test.lua`.

## Physics

Physics uses [Jolt](https://github.com/jrouwe/JoltPhysics). Unanchored parts
fall, collide and come to rest; anchored parts stay put, and push other
parts aside when a script moves them. Gravity is 196.2 studs/s², as in
Roblox. Only the server (or a player running alone) simulates; clients show
the result.

## Multiplayer

The server runs every script and the physics, and replicates the instance
tree under `Workspace`, `Lighting` and `ReplicatedStorage`: parts, folders,
models and attributes. Scripts and everything in `ServerStorage` stay on the
server.

It is built for large maps and slow connections:

- **Changes only.** Each change is recorded as it happens, so a large map
  that isn't moving costs nothing per tick.
- **Streaming.** Each player receives the parts within the stream radius of
  their camera. A part and everything inside it arrive and leave together.
- **Compact motion.** Moving parts are sent 30 times a second over UDP at
  about 22 bytes each. The first and last move of each burst are sent
  reliably, so nothing comes to rest out of place.
- **Smooth clients.** Players render 0.1 s behind the server and
  interpolate between updates.
- **Paced joins.** A new player receives the map at up to about 720 KB/s
  rather than all at once.
- **Clean handshakes.** A client on a different protocol version is told to
  update, and stopping a server (Ctrl+C or SIGTERM) tells every player it is
  shutting down.

Players currently appear as a sphere with an arrow showing where they look.
There is no authentication: only run servers for players you trust.

In testing, one server with about 1,000 parts and 30 `BrikBot` players used
3% of one desktop CPU core and 10 MB of memory. The server logs its player
count, instance count and bandwidth every minute.

## Building

### Windows (all three programs)

Needs Visual Studio 2022 with the C++ workload, and CMake.

```
brik\build_dependencies.bat     # once: builds Luau into third_party\vendor
brik\build_engine.bat           # builds and installs to brik\dist
brik\build_engine.bat -no-clean # rebuilds without starting over
```

`BrikPlayer.exe` needs the Visual C++ 2015-2022 runtime. Ship
`vcruntime140.dll`, `vcruntime140_1.dll` and `msvcp140.dll` next to it, or
have players install the Microsoft Visual C++ Redistributable.

### Linux (BrikServer and BrikBot)

Needs `build-essential` and `cmake` (`ninja-build` optional).

```
brik/build_server_linux.sh      # -> brik/dist-linux/BrikServer and BrikBot
```

The result is a single static executable that runs on any x86-64
distribution.

### CPU support

Builds target SSE4.2 and avoid AVX and AVX2, so they run on processors from
about 2009 onwards, including Sandy Bridge-era Xeons and low-end PCs.
Configure with `-DBRIK_PORTABLE_CPU=OFF` to allow newer instructions.

## Running servers

[brik/deploy/linux](brik/deploy/linux/README.md) covers running one server
per zone under systemd, for example in Proxmox LXC containers: an install
script, a `brik-zone@` service, per-zone settings and sizing notes.

Players must be able to reach each server's UDP port. On a home connection
that means forwarding UDP 53640 (or your `--port`) on the router to the
server's machine.

## Not yet supported

- Client-side scripting: `LocalScript`s don't run on clients yet, and there
  are no `ModuleScript`s, `RemoteEvent`s or `RemoteFunction`s
- `Players`, characters, `UserInputService`, `TweenService`, `Sound`,
  `ClickDetector`, `ProximityPrompt` and GUIs
- `MeshPart`, materials, textures and decals
- `Enum`, `WaitForChild` and `Changed` events
- Moving players between servers
- Authentication

## Repository layout

| Path | Contents |
| --- | --- |
| `brik/bootstrap` | Engine core: instances, services, the Luau scheduler and API, the renderer and the entry points |
| `brik/core` | Data types and logging |
| `brik/subsystems/physics` | Jolt integration |
| `brik/subsystems/networking` | Transport, wire protocol and replication |
| `brik/deploy/linux` | systemd and LXC deployment files |
| `brik/luau`, `brik/third_party` | Luau, raylib, Jolt and ENet |
| `examples` | Example scripts |

## Licences

Brik is released under the MIT License; see [LICENSE](LICENSE). It includes:

- Luau, MIT License. Copyright (c) 2025 Roblox Corporation.
- raylib, zlib/libpng License. Copyright (c) 2013-2025 Ramon Santamaria and contributors.
- Jolt Physics, MIT License. Copyright (c) 2021 Jorrit Rouwe.
- ENet, MIT License. Copyright (c) 2002-2024 Lee Salzman.

Brik is an independent project, not affiliated with or endorsed by Roblox
Corporation. Roblox API names are used only for compatibility.

#pragma once
// The part of a running engine that LibreboxPlayer (windowed) and
// LibreboxServer (headless) share: the game tree, scripts, physics and
// networking, and the order they run in each frame. Neither rendering nor
// window code lives here, so the server links without raylib.
#include "subsystems/networking/Protocol.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace net {
class ReplicationServer;
class ReplicationClient;
} // namespace net

namespace engine {

enum class RunMode { Standalone, Server, Client };

struct Options {
    RunMode mode{RunMode::Standalone};
    bool headless{false};
    std::vector<std::string> paths; // scripts, or folders of .lua files
    bool noPlace{false};            // skip the default baseplate
    uint16_t port{net::DEFAULT_PORT};
    size_t maxPlayers{32};
    std::string connectHost;
    // Extra physics solver threads: -1 = cores - 1, 0 = main thread only.
    int physicsThreads{-1};
    // Players receive parts within this many studs of their camera; 0 sends everything.
    float streamRadius{1024.0f};
    // Simulation frames per second when headless.
    int tickRate{60};
    // Shown in logs so many zone servers can share one log collector.
    std::string zone;
};

// Reads one option both executables accept at argv[i], moving i past its value.
// Returns false if argv[i] isn't one; sets error if its value is malformed.
bool ParseSharedOption(int argc, char** argv, int& i, Options& options, std::string& error);
void PrintSharedUsage();

// Checks --path entries before any window opens. Logs what is missing.
bool ValidatePaths(const Options& options);

// Creates the game, physics and place, schedules --path scripts and starts
// networking. Returns false if the game cannot run (for example the port is taken).
bool Start(const Options& options);
void RunScriptSource(const std::string& name, const std::string& source);

// One frame: network receive, RunService stages, physics, scripts, network send.
void Tick(double now, double dt);

// Runs Tick at options.tickRate until a quit is requested. Used when headless.
void RunFixedRate();

// Disconnects players and tears the game down. Safe to call more than once.
void Stop();

void RequestQuit();
bool QuitRequested();

const Options& CurrentOptions();
net::ReplicationServer& Server();
net::ReplicationClient& Client();

} // namespace engine

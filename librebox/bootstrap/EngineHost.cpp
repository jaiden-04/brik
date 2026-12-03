#include "bootstrap/EngineHost.h"

#include "bootstrap/Game.h"
#include "bootstrap/instances/InstanceTypes.h"
#include "bootstrap/instances/Script.h"
#include "bootstrap/place_file.h"
#include "bootstrap/services/RunService.h"
#include "core/logging/Logging.h"
#include "core/runtime/Clock.h"
#include "subsystems/filesystem/FileSystem.h"
#include "subsystems/networking/Replication.h"
#include "subsystems/physics/PhysicsSync.h"

#include "lua.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <thread>

namespace engine {

namespace {

constexpr uint32_t CONNECT_TIMEOUT_MS = 15000;

Options options;
std::atomic<bool> quitRequested{false};
bool started = false;

physics::PhysicsSync physicsSync;
net::ReplicationServer server;
net::ReplicationClient client;

bool OwnsSimulation() {
    return options.mode != RunMode::Client;
}

bool ParsePort(const char* text, uint16_t& out) {
    char* end = nullptr;
    long value = std::strtol(text, &end, 10);
    if (end == text || *end != '\0' || value <= 0 || value > 65535) return false;
    out = static_cast<uint16_t>(value);
    return true;
}

bool ParseInt(const char* text, int minimum, int maximum, int& out) {
    char* end = nullptr;
    long value = std::strtol(text, &end, 10);
    if (end == text || *end != '\0' || value < minimum || value > maximum) return false;
    out = static_cast<int>(value);
    return true;
}

void LoadScriptFile(const std::string& name, const std::string& path) {
    RunScriptSource(name, fsys::ReadFileToString(path));
    LOGI("Scheduled script: %s", path.c_str());
}

void LoadPaths() {
    namespace fs = std::filesystem;
    for (const auto& text : options.paths) {
        fs::path path(text);
        if (fs::is_regular_file(path)) {
            LoadScriptFile(path.stem().string(), path.string());
        } else if (fs::is_directory(path)) {
            // Sorted so every server of a zone starts its scripts in the same order.
            std::vector<fs::path> scripts;
            for (const auto& entry : fs::directory_iterator(path)) {
                if (entry.is_regular_file() && entry.path().extension() == ".lua") {
                    scripts.push_back(entry.path());
                }
            }
            std::sort(scripts.begin(), scripts.end());
            for (const auto& script : scripts) LoadScriptFile(script.stem().string(), script.string());
        }
    }
}

template <class... Args>
void FireSignal(const std::shared_ptr<RTScriptSignal>& signal, lua_State* L, Args... values) {
    if (!signal || signal->IsClosed()) return;
    constexpr int count = sizeof...(Args);
    (lua_pushnumber(L, values), ...);
    signal->Fire(L, lua_gettop(L) - count + 1, count);
    lua_pop(L, count);
}

} // namespace

bool ParseSharedOption(int argc, char** argv, int& i, Options& out, std::string& error) {
    const char* flag = argv[i];
    const bool hasValue = i + 1 < argc;
    auto needsValue = [&]() {
        if (!hasValue) error = std::string(flag) + " needs a value";
        return hasValue;
    };

    if (std::strcmp(flag, "--path") == 0) {
        if (needsValue()) out.paths.push_back(argv[++i]);
    } else if (std::strcmp(flag, "--no-place") == 0) {
        out.noPlace = true;
    } else if (std::strcmp(flag, "--port") == 0) {
        if (needsValue() && !ParsePort(argv[++i], out.port)) error = "invalid --port value";
    } else if (std::strcmp(flag, "--max-players") == 0) {
        int value = 0;
        if (needsValue() && !ParseInt(argv[++i], 1, 4096, value)) error = "invalid --max-players value";
        out.maxPlayers = static_cast<size_t>(std::max(1, value));
    } else if (std::strcmp(flag, "--physics-threads") == 0) {
        if (needsValue() && !ParseInt(argv[++i], -1, 256, out.physicsThreads)) {
            error = "invalid --physics-threads value";
        }
    } else if (std::strcmp(flag, "--tick-rate") == 0) {
        if (needsValue() && !ParseInt(argv[++i], 1, 240, out.tickRate)) error = "invalid --tick-rate value";
    } else if (std::strcmp(flag, "--stream-radius") == 0) {
        int value = 0;
        if (needsValue() && !ParseInt(argv[++i], 0, 100000, value)) error = "invalid --stream-radius value";
        out.streamRadius = static_cast<float>(value);
    } else if (std::strcmp(flag, "--zone") == 0) {
        if (needsValue()) out.zone = argv[++i];
    } else if (std::strcmp(flag, "--log-level") == 0) {
        if (!needsValue()) return true;
        const char* level = argv[++i];
        if (std::strcmp(level, "debug") == 0) logging::SetMinimumLevel(logging::Level::Debug);
        else if (std::strcmp(level, "info") == 0) logging::SetMinimumLevel(logging::Level::Info);
        else if (std::strcmp(level, "warning") == 0) logging::SetMinimumLevel(logging::Level::Warning);
        else if (std::strcmp(level, "error") == 0) logging::SetMinimumLevel(logging::Level::Error);
        else error = "--log-level must be debug, info, warning or error";
    } else {
        return false;
    }
    return true;
}

void PrintSharedUsage() {
    LOGI("  --path <file|dir>       run a script, or every .lua in a folder (repeatable)");
    LOGI("  --no-place              skip the default baseplate");
    LOGI("  --port <n>              UDP port (default %u)", static_cast<unsigned>(net::DEFAULT_PORT));
    LOGI("  --max-players <n>       player limit when hosting (default 32)");
    LOGI("  --physics-threads <n>   extra physics threads; 0 = main thread only, -1 = auto");
    LOGI("  --tick-rate <n>         headless frames per second (default 60)");
    LOGI("  --stream-radius <studs> send players parts within this distance (default 1024, 0 = all)");
    LOGI("  --zone <name>           name shown in logs");
    LOGI("  --log-level <level>     debug, info, warning or error (default info)");
}

bool ValidatePaths(const Options& candidate) {
    namespace fs = std::filesystem;
    bool valid = true;
    for (const auto& text : candidate.paths) {
        if (!fs::exists(fs::path(text))) {
            LOGE("Path not found: %s", text.c_str());
            valid = false;
        }
    }
    return valid;
}

bool Start(const Options& startOptions) {
    options = startOptions;
    started = true;
    if (!options.zone.empty()) LOGI("Zone: %s", options.zone.c_str());

    g_game = std::make_shared<Game>();
    g_game->Init();

    if (OwnsSimulation() && !physicsSync.Init(options.physicsThreads)) {
        LOGE("Physics failed to initialise; parts will not simulate");
    }

    // Clients get the place from the server instead of building it themselves.
    if (!options.noPlace && OwnsSimulation()) {
        RunScriptSource("place", std::string(place_script, place_script_len));
    }
    LoadPaths();

    if (options.mode == RunMode::Server) {
        net::ServerConfig config;
        config.port = options.port;
        config.maxPlayers = options.maxPlayers;
        config.streamRadius = options.streamRadius;
        if (!server.Start(config)) return false;
    }
    if (options.mode == RunMode::Client && !client.Connect(options.connectHost, options.port, CONNECT_TIMEOUT_MS)) {
        return false;
    }
    return true;
}

void RunScriptSource(const std::string& name, const std::string& source) {
    if (!g_game) return;
    auto script = std::make_shared<Script>(name, source);
    if (g_game->workspace) script->SetParent(g_game->workspace);
    script->Schedule();
}

void Tick(double now, double dt) {
    Workspace* workspace = g_game ? g_game->workspace.get() : nullptr;
    if (options.mode == RunMode::Server && workspace) server.ReceiveAndApply(*workspace);

    auto runService = std::dynamic_pointer_cast<RunService>(Service::Get("RunService"));
    lua_State* L = (g_game && g_game->luaScheduler) ? g_game->luaScheduler->GetMainState() : nullptr;
    if (runService && L) {
        runService->EnsureSignals();
        FireSignal(runService->PreRender, L, dt);
        FireSignal(runService->PreAnimation, L, dt);
        FireSignal(runService->PreSimulation, L, now, dt);
    }

    // Clients only mirror what the server simulates.
    if (OwnsSimulation() && workspace) physicsSync.Step(*workspace, dt);

    if (runService && L) {
        FireSignal(runService->PostSimulation, L, dt);
        FireSignal(runService->Heartbeat, L, dt);
    }
    if (g_game && g_game->luaScheduler) g_game->luaScheduler->Step(now, dt);

    if (options.mode == RunMode::Server && workspace) server.SendUpdates(*workspace, now);
}

void RunFixedRate() {
    using clock = std::chrono::steady_clock;
    const auto frame = std::chrono::nanoseconds(1000000000LL / options.tickRate);
    LOGI("Running at %d ticks/s (Ctrl+C or SIGTERM to stop)", options.tickRate);

    auto nextFrame = clock::now();
    double last = Now();
    while (!quitRequested) {
        double now = Now();
        Tick(now, now - last);
        last = now;

        nextFrame += frame;
        auto current = clock::now();
        if (nextFrame < current) nextFrame = current; // fell behind: don't try to catch up
        std::this_thread::sleep_until(nextFrame);
    }
}

void Stop() {
    if (!started) return;
    started = false;
    LOGI("Stopping");
    if (options.mode == RunMode::Server) server.Stop();
    if (g_game) {
        g_game->Shutdown();
        g_game.reset();
    }
}

void RequestQuit() {
    quitRequested = true;
}

bool QuitRequested() {
    return quitRequested;
}

const Options& CurrentOptions() {
    return options;
}

net::ReplicationServer& Server() {
    return server;
}

net::ReplicationClient& Client() {
    return client;
}

} // namespace engine

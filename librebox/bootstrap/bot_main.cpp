// LibreboxBot: a headless player for testing servers. It joins, flies its
// camera around a circle (so streaming has something to do) and reports what
// it has received. Run many at once to load-test a zone:
//
//   LibreboxBot --connect 10.0.0.5:53640 --orbit 600 --duration 120
#include "bootstrap/CrashHandler.h"
#include "bootstrap/EngineHost.h"
#include "bootstrap/Game.h"
#include "bootstrap/instances/InstanceTypes.h"
#include "core/logging/Logging.h"
#include "core/runtime/Clock.h"
#include "subsystems/networking/Replication.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>

namespace {

struct BotOptions {
    float orbitRadius{0.0f};  // studs; 0 = stay at the centre
    float orbitSeconds{60.0f};
    float height{20.0f};
    double duration{0.0};     // seconds; 0 = until stopped
    double reportSeconds{5.0};
    bool dumpTree{false};     // print the replicated tree when finishing
};

void PrintUsage() {
    LOGI("Usage: LibreboxBot --connect <host[:port]> [options]");
    LOGI("  --orbit <studs>       fly a circle of this radius around the origin (default 0)");
    LOGI("  --orbit-seconds <s>   time for one lap (default 60)");
    LOGI("  --height <studs>      camera height (default 20)");
    LOGI("  --duration <s>        leave after this long (default: run until stopped)");
    LOGI("  --report <s>          seconds between reports (default 5)");
    LOGI("  --dump                print the replicated instance tree before leaving");
}

void CountTree(const Instance& instance, std::map<std::string, size_t>& counts) {
    for (const auto& child : instance.Children) {
        if (!child || !child->Alive) continue;
        ++counts[child->GetClassName()];
        CountTree(*child, counts);
    }
}

void DumpTree(const Instance& instance, int depth) {
    for (const auto& child : instance.Children) {
        if (!child || !child->Alive) continue;
        std::string line(static_cast<size_t>(depth) * 2, ' ');
        line += child->GetClassName() + " \"" + child->Name + "\"";
        if (child->Class == InstanceClass::Part) {
            const auto& part = static_cast<const BasePart&>(*child);
            char position[96];
            std::snprintf(position, sizeof(position), " at (%.1f, %.1f, %.1f)", part.CF.p.x, part.CF.p.y, part.CF.p.z);
            line += position;
        }
        for (const auto& [name, value] : child->Attributes) {
            line += " @" + name;
            if (const double* number = std::get_if<double>(&value)) line += "=" + std::to_string(*number);
        }
        LOGI("%s", line.c_str());
        DumpTree(*child, depth + 1);
    }
}

void Report(double elapsed) {
    if (!g_game || !g_game->workspace) return;
    std::map<std::string, size_t> counts;
    CountTree(*g_game->workspace, counts);
    if (auto storage = Service::Get("ReplicatedStorage")) CountTree(*storage, counts);
    std::string summary;
    for (const auto& [className, count] : counts) {
        if (!summary.empty()) summary += ", ";
        summary += std::to_string(count) + " " + className;
    }
    LOGI("[%.0fs] have %s", elapsed, summary.empty() ? "nothing" : summary.c_str());
}

} // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);

    engine::Options options;
    options.mode = engine::RunMode::Client;
    options.headless = true;
    options.noPlace = true;
    BotOptions bot;

    for (int i = 1; i < argc; i++) {
        const char* flag = argv[i];
        const bool hasValue = i + 1 < argc;
        if (std::strcmp(flag, "--connect") == 0 && hasValue) {
            std::string target = argv[++i];
            auto colon = target.rfind(':');
            if (colon != std::string::npos) {
                options.port = static_cast<uint16_t>(std::atoi(target.c_str() + colon + 1));
                target.resize(colon);
            }
            options.connectHost = target;
        } else if (std::strcmp(flag, "--orbit") == 0 && hasValue) {
            bot.orbitRadius = static_cast<float>(std::atof(argv[++i]));
        } else if (std::strcmp(flag, "--orbit-seconds") == 0 && hasValue) {
            bot.orbitSeconds = std::max(1.0f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(flag, "--height") == 0 && hasValue) {
            bot.height = static_cast<float>(std::atof(argv[++i]));
        } else if (std::strcmp(flag, "--duration") == 0 && hasValue) {
            bot.duration = std::atof(argv[++i]);
        } else if (std::strcmp(flag, "--report") == 0 && hasValue) {
            bot.reportSeconds = std::max(0.5, std::atof(argv[++i]));
        } else if (std::strcmp(flag, "--dump") == 0) {
            bot.dumpTree = true;
        } else if (std::strcmp(flag, "--help") == 0 || std::strcmp(flag, "-h") == 0) {
            PrintUsage();
            return 0;
        } else {
            LOGE("Unknown option '%s' (see --help)", flag);
            return EXIT_FAILURE;
        }
    }
    if (options.connectHost.empty()) {
        PrintUsage();
        return EXIT_FAILURE;
    }

    engine::InstallQuitHandlers(engine::RequestQuit);
    engine::InstallCrashHandlers();
    if (!engine::Start(options)) {
        engine::Stop();
        return EXIT_FAILURE;
    }

    const double start = engine::Now();
    double last = start;
    double nextReport = start + bot.reportSeconds;
    while (!engine::QuitRequested()) {
        double now = engine::Now();
        double elapsed = now - start;
        if (bot.duration > 0.0 && elapsed >= bot.duration) break;

        float angle = static_cast<float>(elapsed / bot.orbitSeconds) * 6.2831853f;
        Vector3Game position{bot.orbitRadius * std::cos(angle), bot.height, bot.orbitRadius * std::sin(angle)};
        Vector3Game look{-std::sin(angle), 0.0f, std::cos(angle)};
        engine::Tick(now, now - last);
        if (g_game && g_game->workspace) engine::Client().Update(*g_game->workspace, now, now - last, position, look);
        last = now;

        if (now >= nextReport) {
            nextReport = now + bot.reportSeconds;
            Report(elapsed);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    Report(engine::Now() - start);
    if (bot.dumpTree && g_game && g_game->workspace) {
        LOGI("Workspace:");
        DumpTree(*g_game->workspace, 1);
        if (auto storage = Service::Get("ReplicatedStorage")) {
            LOGI("ReplicatedStorage:");
            DumpTree(*storage, 1);
        }
    }
    engine::Stop();
    return 0;
}

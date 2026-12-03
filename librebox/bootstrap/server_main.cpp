// LibreboxServer: the dedicated, headless server. No window, renderer or
// raylib library, so it runs on machines without a GPU (Proxmox LXC
// containers, for instance) and builds on Linux.
//
// Defaults suit packing many zone servers onto one host: physics stays on the
// main thread, and logs carry UTC timestamps.
#include "bootstrap/CrashHandler.h"
#include "bootstrap/EngineHost.h"
#include "core/logging/Logging.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

void PrintUsage() {
    LOGI("Usage: LibreboxServer [options]");
    engine::PrintSharedUsage();
    LOGI("  --no-timestamps         leave times off log lines (e.g. when journald adds them)");
    LOGI("Server defaults: --physics-threads 0. SIGTERM or Ctrl+C stops the server cleanly.");
}

} // namespace

int main(int argc, char** argv) {
    // Unbuffered so logs survive the process being killed or piped to a file.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    logging::SetTimestamps(true);

    engine::Options options;
    options.mode = engine::RunMode::Server;
    options.headless = true;
    options.physicsThreads = 0;

    for (int i = 1; i < argc; i++) {
        std::string error;
        if (engine::ParseSharedOption(argc, argv, i, options, error)) {
            if (!error.empty()) {
                LOGE("%s", error.c_str());
                return EXIT_FAILURE;
            }
        } else if (std::strcmp(argv[i], "--no-timestamps") == 0) {
            logging::SetTimestamps(false);
        } else if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            PrintUsage();
            return 0;
        } else {
            LOGE("Unknown option '%s' (see --help)", argv[i]);
            return EXIT_FAILURE;
        }
    }

    if (!engine::ValidatePaths(options)) return EXIT_FAILURE;

    engine::InstallQuitHandlers(engine::RequestQuit);
    engine::InstallCrashHandlers();

    LOGI("Librebox Server (port %u, up to %zu players, %d physics threads)",
         static_cast<unsigned>(options.port), options.maxPlayers, options.physicsThreads);

    if (!engine::Start(options)) {
        engine::Stop();
        return EXIT_FAILURE;
    }
    engine::RunFixedRate();
    engine::Stop();
    LOGI("Server stopped");
    return 0;
}

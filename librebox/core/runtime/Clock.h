#pragma once
#include <chrono>

namespace engine {

// Seconds since the engine started. Independent of raylib, so it also runs
// in a headless server where no window (and no raylib clock) exists.
inline double Now() {
    using clock = std::chrono::steady_clock;
    static const clock::time_point start = clock::now();
    return std::chrono::duration<double>(clock::now() - start).count();
}

} // namespace engine

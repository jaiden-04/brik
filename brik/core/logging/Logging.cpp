#include "core/logging/Logging.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>

namespace logging {

namespace {

std::atomic<int> minimumLevel{static_cast<int>(Level::Info)};
std::atomic<bool> timestamps{false};
std::mutex writeMutex;

const char* LevelName(Level level) {
    switch (level) {
    case Level::Debug: return "DEBUG";
    case Level::Warning: return "WARNING";
    case Level::Error: return "ERROR";
    default: return "INFO";
    }
}

void FormatTimestamp(char* out, size_t size) {
    using namespace std::chrono;
    auto now = system_clock::now();
    std::time_t seconds = system_clock::to_time_t(now);
    int millis = static_cast<int>(duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &seconds);
#else
    gmtime_r(&seconds, &utc);
#endif
    size_t length = std::strftime(out, size, "%Y-%m-%dT%H:%M:%S", &utc);
    std::snprintf(out + length, size - length, ".%03dZ ", millis);
}

} // namespace

void VLog(Level level, const char* fmt, va_list args) {
    if (static_cast<int>(level) < minimumLevel.load(std::memory_order_relaxed)) return;

    char body[2048];
    std::vsnprintf(body, sizeof(body), fmt, args);
    char stamp[40] = "";
    if (timestamps.load(std::memory_order_relaxed)) FormatTimestamp(stamp, sizeof(stamp));

    // Warnings and errors go to stderr so a supervisor can tell them apart.
    std::FILE* stream = level >= Level::Warning ? stderr : stdout;
    std::lock_guard<std::mutex> lock(writeMutex);
    std::fprintf(stream, "%s%s: %s\n", stamp, LevelName(level), body);
}

void Log(Level level, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    VLog(level, fmt, args);
    va_end(args);
}

void SetMinimumLevel(Level level) {
    minimumLevel.store(static_cast<int>(level), std::memory_order_relaxed);
}

void SetTimestamps(bool enabled) {
    timestamps.store(enabled, std::memory_order_relaxed);
}

} // namespace logging

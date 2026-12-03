#pragma once
// Engine logging. Free of raylib so the dedicated server links without it; the
// player routes raylib's own messages through here (see main.cpp).
#include <cstdarg>

namespace logging {

enum class Level { Debug = 0, Info = 1, Warning = 2, Error = 3 };

void VLog(Level level, const char* fmt, va_list args);
void Log(Level level, const char* fmt, ...);

// Messages below this level are dropped (default Info).
void SetMinimumLevel(Level level);
// Prefix lines with a UTC timestamp. Off by default; servers turn it on because
// their logs end up in files rather than a console someone is watching.
void SetTimestamps(bool enabled);

} // namespace logging

#define LOGD(...) logging::Log(logging::Level::Debug, __VA_ARGS__)
#define LOGI(...) logging::Log(logging::Level::Info, __VA_ARGS__)
#define LOGW(...) logging::Log(logging::Level::Warning, __VA_ARGS__)
#define LOGE(...) logging::Log(logging::Level::Error, __VA_ARGS__)

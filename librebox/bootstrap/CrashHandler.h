#pragma once
// Process-level hooks shared by LibreboxPlayer and LibreboxServer: readable
// crash reports, and a clean stop on Ctrl+C or a supervisor's SIGTERM.

namespace engine {

// Prints a symbolised stack trace to stderr on a crash, abort or uncaught
// exception, then exits. On Windows this needs the .pdb next to the exe.
void InstallCrashHandlers();

// Calls onQuit (from a signal handler: it may only set a flag) on Ctrl+C,
// SIGTERM, or the console window closing.
void InstallQuitHandlers(void (*onQuit)());

} // namespace engine

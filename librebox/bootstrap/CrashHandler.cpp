#include "bootstrap/CrashHandler.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <initializer_list>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#else
#include <execinfo.h>
#include <unistd.h>
#endif

namespace engine {

namespace {

void (*quitCallback)() = nullptr;

#if defined(_WIN32)

void PrintStackTrace(CONTEXT context) {
    HANDLE process = GetCurrentProcess();
    if (context.Rip == 0 && context.Rsp != 0) {
        // Called through a null function pointer: resume the walk from the
        // return address the call left on the stack.
        context.Rip = *reinterpret_cast<DWORD64*>(context.Rsp);
        context.Rsp += sizeof(DWORD64);
    }
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
    SymInitialize(process, nullptr, TRUE);

    STACKFRAME64 frame{};
    frame.AddrPC.Offset = context.Rip;
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = context.Rbp;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = context.Rsp;
    frame.AddrStack.Mode = AddrModeFlat;

    alignas(SYMBOL_INFO) char symbolBuffer[sizeof(SYMBOL_INFO) + 256];
    auto* symbol = reinterpret_cast<SYMBOL_INFO*>(symbolBuffer);
    for (int depth = 0; depth < 48; ++depth) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, GetCurrentThread(), &frame, &context,
                         nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr)
            || frame.AddrPC.Offset == 0) {
            break;
        }
        std::memset(symbolBuffer, 0, sizeof(symbolBuffer));
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 255;
        DWORD64 displacement = 0;
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD lineDisplacement = 0;
        const char* name = SymFromAddr(process, frame.AddrPC.Offset, &displacement, symbol)
            ? symbol->Name : "?";
        if (SymGetLineFromAddr64(process, frame.AddrPC.Offset, &lineDisplacement, &line)) {
            std::fprintf(stderr, "  #%d %s  %s:%lu\n", depth, name, line.FileName, line.LineNumber);
        } else {
            std::fprintf(stderr, "  #%d %s\n", depth, name);
        }
    }
    std::fflush(stderr);
}

LONG WINAPI UnhandledException(EXCEPTION_POINTERS* info) {
    const auto* record = info->ExceptionRecord;
    std::fprintf(stderr, "FATAL: unhandled exception 0x%08lX at %p\n",
                 record->ExceptionCode, record->ExceptionAddress);
    if (record->ExceptionCode == EXCEPTION_ILLEGAL_INSTRUCTION) {
        std::fprintf(stderr, "This CPU lacks an instruction set the build uses; "
                             "rebuild with LIBREBOX_PORTABLE_CPU=ON.\n");
    }
    PrintStackTrace(*info->ContextRecord);
    return EXCEPTION_EXECUTE_HANDLER;
}

void OnAbort(int) {
    std::fprintf(stderr, "FATAL: abort() called\n");
    CONTEXT context{};
    RtlCaptureContext(&context);
    PrintStackTrace(context);
    std::_Exit(3);
}

BOOL WINAPI OnConsoleEvent(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT
        || type == CTRL_SHUTDOWN_EVENT) {
        if (quitCallback) quitCallback();
        return TRUE;
    }
    return FALSE;
}

#else

void OnFatalSignal(int signal) {
    // Only async-signal-safe calls from here on.
    const char* name = strsignal(signal);
    dprintf(STDERR_FILENO, "FATAL: signal %d (%s)\n", signal, name ? name : "?");
    if (signal == SIGILL) {
        dprintf(STDERR_FILENO, "This CPU lacks an instruction set the build uses; "
                               "rebuild with LIBREBOX_PORTABLE_CPU=ON.\n");
    }
    void* frames[64];
    int count = backtrace(frames, 64);
    backtrace_symbols_fd(frames, count, STDERR_FILENO);
    // Re-raise with the default action so the exit status and core dump are right.
    std::signal(signal, SIG_DFL);
    raise(signal);
}

void OnQuitSignal(int) {
    if (quitCallback) quitCallback();
}

#endif

void OnTerminate() {
    std::fprintf(stderr, "FATAL: std::terminate (uncaught exception)\n");
    std::abort();
}

} // namespace

void InstallCrashHandlers() {
    std::set_terminate(OnTerminate);
#if defined(_WIN32)
    SetUnhandledExceptionFilter(UnhandledException);
    std::signal(SIGABRT, OnAbort);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#else
    // Load libgcc's unwinder now: backtrace() may otherwise allocate inside the handler.
    void* warmUp[1];
    backtrace(warmUp, 1);
    for (int signal : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT}) std::signal(signal, OnFatalSignal);
#endif
}

void InstallQuitHandlers(void (*onQuit)()) {
    quitCallback = onQuit;
#if defined(_WIN32)
    SetConsoleCtrlHandler(OnConsoleEvent, TRUE);
#else
    struct sigaction action{};
    action.sa_handler = OnQuitSignal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);
    sigaction(SIGHUP, &action, nullptr);
    // A client vanishing mid-send must not kill the server.
    std::signal(SIGPIPE, SIG_IGN);
#endif
}

} // namespace engine

#include "engine/core/Log.hpp"
#include "engine/core/Platform.hpp"

#include <array>
#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>

#include <fcntl.h>
#if defined(_WIN32)
#include <io.h>
#include <sys/stat.h>
// <windows.h> clashes with raylib (CloseWindow, Rectangle...): just the functions and structs the crash
// handler needs, declared as kernel32 has them (layouts of EXCEPTION_RECORD / EXCEPTION_POINTERS).
extern "C" __declspec(dllimport) unsigned short __stdcall RtlCaptureStackBackTrace(unsigned long, unsigned long, void**, unsigned long*);
extern "C" __declspec(dllimport) int __stdcall GetModuleHandleExA(unsigned long flags, const char* address, void** module);
extern "C" __declspec(dllimport) unsigned long __stdcall GetModuleFileNameA(void* module, char* path, unsigned long size);
struct WinExceptionRecord {
    unsigned long code;
    unsigned long flags;
    WinExceptionRecord* next;
    void* address;
    unsigned long parameterCount;
    uintptr_t parameters[15];
};
struct WinExceptionPointers {
    WinExceptionRecord* record;
    void* context;
};
using WinExceptionFilter = long(__stdcall*)(WinExceptionPointers*);
extern "C" __declspec(dllimport) WinExceptionFilter __stdcall SetUnhandledExceptionFilter(WinExceptionFilter filter);
#else
#include <execinfo.h>
#include <unistd.h>
#endif

#include <raylib.h>

#include "engine/core/Profiler.hpp"
#include "engine/physics/PhysicsWorld.hpp"

namespace eng::log {

struct CaptureSink {
    static void push(const char* text);
};

namespace {

constexpr size_t kMaxEntries = 2000;

std::mutex g_mutex;
std::deque<Entry> g_entries;
std::atomic<uint64_t> g_revision{0};
std::array<std::atomic<uint64_t>, 4> g_counts{}; // entries per Level since start
std::filesystem::path g_file;
int g_fd = -1; // raw fd: written with ::write so nothing sits in a buffer when we crash

Level fromRaylib(int level) {
    if (level >= LOG_ERROR) return Level::Error;
    if (level == LOG_WARNING) return Level::Warning;
    if (level <= LOG_DEBUG) return Level::Debug;
    return Level::Info;
}

const char* tag(Level l) {
    switch (l) {
    case Level::Debug: return "DEBUG";
    case Level::Info: return "INFO ";
    case Level::Warning: return "WARN ";
    case Level::Error: return "ERROR";
    }
    return "";
}

// Raw file descriptors and stack walks, per platform (the crash handler may only use these).
#if defined(_WIN32)
constexpr int kStderr = 2;
long rawWrite(int fd, const char* data, size_t n) { return _write(fd, data, static_cast<unsigned>(n)); }
int openLog(const std::filesystem::path& p) {
    return _wopen(p.c_str(), _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY | _O_NOINHERIT, _S_IREAD | _S_IWRITE);
}
int stack(void** frames, int max) { return RtlCaptureStackBackTrace(0, static_cast<unsigned long>(max), frames, nullptr); }
#else
constexpr int kStderr = STDERR_FILENO;
long rawWrite(int fd, const char* data, size_t n) { return ::write(fd, data, n); }
int openLog(const std::filesystem::path& p) { return ::open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644); }
int stack(void** frames, int max) { return backtrace(frames, max); }
#endif

void writeAll(int fd, const char* data, size_t n) {
    while (fd >= 0 && n > 0) {
        const long w = rawWrite(fd, data, n);
        if (w <= 0) return;
        data += w;
        n -= static_cast<size_t>(w);
    }
}

#if defined(_WIN32)
/// "ig9icd64.dll+0x1a2b3": the module an address is in (a graphics driver, the engine...) and where.
void moduleOf(const void* address, char* out, size_t size) {
    void* module = nullptr;
    char path[260];
    constexpr unsigned long kFromAddress = 0x4, kKeepRefCount = 0x2;
    if (GetModuleHandleExA(kFromAddress | kKeepRefCount, static_cast<const char*>(address), &module) && module &&
        GetModuleFileNameA(module, path, sizeof path)) {
        const char* name = path;
        for (const char* c = path; *c; ++c)
            if (*c == '\\' || *c == '/') name = c + 1;
        std::snprintf(out, size, "%s+0x%llx", name, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(address) - reinterpret_cast<uintptr_t>(module)));
    } else {
        std::snprintf(out, size, "%p", address);
    }
}
#endif

/// Frames as text: symbols where the platform can (glibc), else module+offset (Windows).
void writeStack(int fd, void* const* frames, int count) {
#if defined(_WIN32)
    for (int i = 0; i < count; ++i) {
        char where[320], line[360];
        moduleOf(frames[i], where, sizeof where);
        const int n = std::snprintf(line, sizeof line, "  #%-2d %s\n", i, where);
        writeAll(fd, line, static_cast<size_t>(std::max(n, 0)));
    }
#else
    backtrace_symbols_fd(frames, count, fd);
#endif
}

void add(Level level, std::string text) {
    char line[2048];
    const int n = std::snprintf(line, sizeof line, "[%s] %s\n", tag(level), text.c_str());
    const size_t len = n < 0 ? 0 : std::min(static_cast<size_t>(n), sizeof line - 1);
    writeAll(kStderr, line, len);
    {
        const std::lock_guard lock(g_mutex);
        writeAll(g_fd, line, len);
        g_counts[static_cast<size_t>(level)].fetch_add(1, std::memory_order_relaxed);
        g_entries.push_back({level, std::move(text)});
        if (g_entries.size() > kMaxEntries) g_entries.pop_front();
    }
    ++g_revision;
}

thread_local Capture* t_capture = nullptr;

void onTraceLog(int level, const char* fmt, va_list args) {
    char buf[8192]; // shader compile logs arrive as one message
    std::vsnprintf(buf, sizeof buf, fmt, args);
    CaptureSink::push(buf);
    add(fromRaylib(level), buf);
}

// --- crash handler: only async-signal-safe calls from here on ---------------------------------
void onCrash(int sig) {
    const char* name = sig == SIGSEGV ? "segmentation fault (bad memory access)"
                       : sig == SIGABRT ? "abort (failed assert or std::terminate)"
                       : sig == SIGFPE  ? "floating point exception"
                       : sig == SIGILL  ? "illegal instruction (failed Box3D assert: see the ERROR line above)"
#ifdef SIGTRAP
                       : sig == SIGTRAP ? "trap / breakpoint"
#endif
#ifdef SIGBUS
                       : sig == SIGBUS  ? "bus error"
#endif
                                        : "fatal signal";
    char zones[512];
    Profiler::get().liveStackRaw(zones, sizeof zones);
    char head[900];
    const int n = std::snprintf(head, sizeof head, "\n*** CRASH: %s ***\nMain thread in: %s\nStack (newest first):\n", name, zones);
    void* frames[64];
    const int count = stack(frames, 64);
    for (const int fd : {kStderr, g_fd}) {
        if (fd < 0) continue;
        writeAll(fd, head, static_cast<size_t>(n));
        writeStack(fd, frames, count);
        static const char tail[] =
            "Tip: run under the debugger (Rider: Shift+F9) to stop right here with variables, or turn a\n"
            "frame like exe(+0x1045f) into file:line with: addr2line -f -C -e <exe> 0x1045f\n";
        writeAll(fd, tail, sizeof tail - 1);
    }
    std::signal(sig, SIG_DFL); // let the OS finish (core dump, debugger, exit code)
    std::raise(sig);
}

#if defined(_WIN32)
/// Windows: a crash on any thread (a graphics driver's own threads included, which signal() never
/// sees), with the exception code and the module it happened in.
long __stdcall onWindowsCrash(WinExceptionPointers* info) {
    static std::atomic<bool> once{false};
    if (once.exchange(true) || !info || !info->record) return 0;
    const WinExceptionRecord& r = *info->record;
    const char* what = r.code == 0xC0000005 ? "access violation" : r.code == 0xC00000FD ? "stack overflow" : r.code == 0xE06D7363 ? "uncaught C++ exception"
                       : r.code == 0xC0000409 ? "fast fail (stack buffer overrun or abort)" : r.code == 0x80000003 ? "breakpoint" : "exception";
    char where[320], zones[512], head[1400];
    moduleOf(r.address, where, sizeof where);
    Profiler::get().liveStackRaw(zones, sizeof zones);
    const char* access = r.code == 0xC0000005 && r.parameterCount >= 2 ? (r.parameters[0] == 1 ? "writing" : r.parameters[0] == 8 ? "executing" : "reading") : nullptr;
    int n = std::snprintf(head, sizeof head, "\n*** CRASH: %s (0x%08lX) in %s ***\n", what, r.code, where);
    if (access) n += std::snprintf(head + n, sizeof head - static_cast<size_t>(n), "While %s address 0x%llx\n", access, static_cast<unsigned long long>(r.parameters[1]));
    n += std::snprintf(head + n, sizeof head - static_cast<size_t>(n),
                       "Main thread in: %s\n(A graphics driver's DLL above - ig*icd*.dll Intel, nvoglv*.dll NVIDIA, atio*.dll AMD - means the crash is in the driver.)\nStack (newest first):\n",
                       zones);
    void* frames[64];
    const int count = stack(frames, 64);
    for (const int fd : {kStderr, g_fd}) {
        if (fd < 0) continue;
        writeAll(fd, head, static_cast<size_t>(std::max(n, 0)));
        writeStack(fd, frames, count);
    }
    return 0; // EXCEPTION_CONTINUE_SEARCH: Windows ends the process as usual (exit code, error reporting)
}
#endif

} // namespace

void CaptureSink::push(const char* text) {
    for (Capture* c = t_capture; c; c = c->outer_) c->messages_.emplace_back(text);
}

Capture::Capture() : outer_(t_capture) {
    SetTraceLogCallback(onTraceLog); // works before init() too (tools, tests)
    t_capture = this;
}

Capture::~Capture() { t_capture = outer_; }

std::filesystem::path defaultFile(std::string_view app) {
    return platform::stateDir() / std::string(app) / (std::string(app) + ".log");
}

void init(const std::filesystem::path& path) {
    g_file = path;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    auto prev = path;
    prev.replace_extension(".prev.log");
    std::filesystem::rename(path, prev, ec); // keep the last run (often the one that crashed)
    g_fd = openLog(path);

    SetTraceLogCallback(onTraceLog);
    PhysicsWorld::setAssertHandler([](const char* message) { add(Level::Error, message); });
    for (const int sig : {SIGSEGV, SIGABRT, SIGFPE, SIGILL,
#ifdef SIGTRAP
                          SIGTRAP,
#endif
#ifdef SIGBUS
                          SIGBUS
#endif
         })
        std::signal(sig, onCrash);
#if defined(_WIN32)
    SetUnhandledExceptionFilter(onWindowsCrash);
#endif
    void* warm[1];
    stack(warm, 1); // load libgcc now: the first backtrace() may allocate, unsafe inside a signal

    TraceLog(LOG_INFO, "LOG: writing to %s (previous run: %s)", utf8(path).c_str(), utf8(prev.filename()).c_str());
}

const std::filesystem::path& file() { return g_file; }

std::vector<Entry> recent() {
    const std::lock_guard lock(g_mutex);
    return {g_entries.begin(), g_entries.end()};
}

uint64_t revision() { return g_revision.load(std::memory_order_relaxed); }
uint64_t count(Level level) { return g_counts[static_cast<size_t>(level)].load(std::memory_order_relaxed); }

} // namespace eng::log

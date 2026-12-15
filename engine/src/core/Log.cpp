#include "engine/core/Log.hpp"
#include "engine/core/Platform.hpp"

#include <atomic>
#include <csignal>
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
// <windows.h> clashes with raylib (CloseWindow, Rectangle...): just the one function the crash handler needs.
extern "C" __declspec(dllimport) unsigned short __stdcall RtlCaptureStackBackTrace(unsigned long, unsigned long, void**, unsigned long*);
#else
#include <execinfo.h>
#include <unistd.h>
#endif

#include <raylib.h>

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

/// Frames as text: symbols where the platform can (glibc), else raw addresses (Windows: use the debugger).
void writeStack(int fd, void* const* frames, int count) {
#if defined(_WIN32)
    for (int i = 0; i < count; ++i) {
        char line[40];
        const int n = std::snprintf(line, sizeof line, "  #%-2d %p\n", i, frames[i]);
        writeAll(fd, line, static_cast<size_t>(n));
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
    char head[256];
    const int n = std::snprintf(head, sizeof head, "\n*** CRASH: %s ***\nStack (newest first):\n", name);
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

} // namespace eng::log

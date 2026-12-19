// Built without the editor's precompiled header: <windows.h> and raylib don't mix.
#include "Process.hpp"

#include <cerrno>
#include <chrono>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

#ifdef _WIN32
std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

/// One argument quoted the way CommandLineToArgvW reads it back.
std::wstring quote(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (const wchar_t c : a) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, L'\\');
    return out + L"\"";
}
#endif

} // namespace

Process::~Process() { kill(); }

bool Process::start(const std::vector<std::string>& args, const std::filesystem::path& cwd, std::string* error) {
    const auto fail = [&](std::string why) {
        if (error) *error = std::move(why);
        return false;
    };
    if (args.empty()) return fail("nothing to run");
    kill();
    {
        const std::lock_guard lock(mutex_);
        pending_.clear();
        lines_.clear();
    }
    done_ = false;
    exit_ = -1;
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE readEnd = nullptr, writeEnd = nullptr;
    if (!CreatePipe(&readEnd, &writeEnd, &sa, 0)) return fail("couldn't create a pipe");
    SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = writeEnd;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    std::wstring cmd;
    for (const std::string& a : args) cmd += (cmd.empty() ? L"" : L" ") + quote(widen(a));
    PROCESS_INFORMATION pi{};
    const std::wstring dir = cwd.empty() ? std::wstring() : cwd.wstring();
    // In a job: stopping it stops the compilers it started too.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job) SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                                   dir.empty() ? nullptr : dir.c_str(), &si, &pi);
    CloseHandle(writeEnd);
    if (!ok) {
        CloseHandle(readEnd);
        if (job) CloseHandle(job);
        return fail("couldn't start " + args[0] + " (error " + std::to_string(GetLastError()) + ")");
    }
    if (job) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    process_ = pi.hProcess, job_ = job, pipe_ = readEnd;
#else
    int fds[2];
    if (pipe(fds) != 0) return fail("couldn't create a pipe");
    const pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]), close(fds[1]);
        return fail("couldn't start " + args[0]);
    }
    if (pid == 0) { // the child: its own process group (so kill() reaches what it starts), output into the pipe
        setpgid(0, 0);
        dup2(fds[1], STDOUT_FILENO);
        dup2(fds[1], STDERR_FILENO);
        close(fds[0]), close(fds[1]);
        if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(127);
        std::vector<char*> argv;
        for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        const std::string msg = "couldn't run " + args[0] + "\n";
        (void)!write(STDERR_FILENO, msg.data(), msg.size());
        _exit(127);
    }
    close(fds[1]);
    pid_ = pid, pipe_ = fds[0];
#endif
    started_ = true;
    reader_ = std::thread([this] { read(); });
    return true;
}

void Process::read() {
    char buf[4096];
    for (;;) {
#ifdef _WIN32
        DWORD n = 0;
        if (!ReadFile(static_cast<HANDLE>(pipe_), buf, sizeof buf, &n, nullptr) || n == 0) break;
#else
        const ssize_t n = ::read(pipe_, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
#endif
        const std::lock_guard lock(mutex_);
        pending_.append(buf, static_cast<size_t>(n));
        for (size_t nl; (nl = pending_.find('\n')) != std::string::npos; pending_.erase(0, nl + 1)) {
            std::string line = pending_.substr(0, nl);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines_.push_back(std::move(line));
        }
    }
#ifdef _WIN32
    WaitForSingleObject(static_cast<HANDLE>(process_), INFINITE);
    DWORD code = 0;
    exit_ = GetExitCodeProcess(static_cast<HANDLE>(process_), &code) ? static_cast<int>(code) : -1;
#else
    int status = 0;
    while (waitpid(pid_, &status, 0) < 0 && errno == EINTR) {}
    exit_ = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
    {
        const std::lock_guard lock(mutex_);
        if (!pending_.empty()) lines_.push_back(std::exchange(pending_, {}));
    }
    done_ = true;
}

std::vector<std::string> Process::takeLines() {
    const std::lock_guard lock(mutex_);
    return std::exchange(lines_, {});
}

std::optional<int> Process::exitCode() const noexcept {
    if (!started_ || !done_) return std::nullopt;
    return exit_.load();
}

void Process::kill() {
    if (!started_) return;
    if (!done_) {
#ifdef _WIN32
        if (job_) TerminateJobObject(static_cast<HANDLE>(job_), 1);
        else TerminateProcess(static_cast<HANDLE>(process_), 1);
#else
        ::kill(-pid_, SIGTERM); // the whole group: cmake and what it started
        for (int i = 0; i < 50 && !done_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        if (!done_) ::kill(-pid_, SIGKILL);
#endif
    }
    if (reader_.joinable()) reader_.join();
#ifdef _WIN32
    if (pipe_) CloseHandle(static_cast<HANDLE>(pipe_));
    if (process_) CloseHandle(static_cast<HANDLE>(process_));
    if (job_) CloseHandle(static_cast<HANDLE>(job_));
    pipe_ = process_ = job_ = nullptr;
#else
    if (pipe_ >= 0) close(pipe_);
    pipe_ = pid_ = -1;
#endif
    started_ = false;
}

std::optional<std::pair<int, std::string>> Process::run(const std::vector<std::string>& args, double timeoutSeconds) {
    Process p;
    if (!p.start(args)) return std::nullopt;
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    while (p.running() && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (p.running()) return std::nullopt; // the destructor stops it
    std::string out;
    for (const std::string& l : p.takeLines()) out += l + '\n';
    const auto code = p.exitCode();
    if (!code || (*code == 127 && out.starts_with("couldn't run"))) return std::nullopt;
    return std::pair{*code, out};
}

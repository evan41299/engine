#pragma once
// Running a command line tool from the editor (CMake for Package Game): its output read as it
// comes, and a way to stop it with everything it started (compilers, linkers).
#include <atomic>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

class Process {
public:
    Process() = default;
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;
    ~Process(); // stops it if it's still running

    /// Starts args[0] (a path, or a name found on PATH) with the rest as its arguments, in `cwd`,
    /// without a console window. stdout and stderr both come out of takeLines(). False (with
    /// `error`) if it couldn't start.
    bool start(const std::vector<std::string>& args, const std::filesystem::path& cwd = {}, std::string* error = nullptr);
    /// The output lines that arrived since the last call (the last, unfinished one once it's done).
    [[nodiscard]] std::vector<std::string> takeLines();
    [[nodiscard]] bool running() const noexcept { return started_ && !done_; }
    /// Its exit code once it's done (-1 if it was stopped or couldn't be waited for).
    [[nodiscard]] std::optional<int> exitCode() const noexcept;
    /// Stops it and everything it started; returns once it's gone.
    void kill();

    /// Runs to the end and returns (exit code, all output); nullopt if it couldn't start or took
    /// longer than `timeoutSeconds` (then it's stopped). For quick checks like `cmake --version`.
    static std::optional<std::pair<int, std::string>> run(const std::vector<std::string>& args, double timeoutSeconds = 10.0);

private:
    void read(); // the reader thread: output until the pipe closes, then the exit code
    std::thread reader_;
    std::mutex mutex_;
    std::string pending_;            // output not yet split into lines
    std::vector<std::string> lines_; // complete lines not yet taken
    std::atomic<bool> started_ = false, done_ = false;
    std::atomic<int> exit_ = -1;
#ifdef _WIN32
    void* process_ = nullptr, *job_ = nullptr, *pipe_ = nullptr;
#else
    int pid_ = -1, pipe_ = -1;
#endif
};

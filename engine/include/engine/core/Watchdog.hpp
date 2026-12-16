#pragma once
#include <thread>

namespace eng {

/// Notices when the main thread stops finishing frames and logs where it is (the profiler's open
/// zones), so a frozen window says why in the log: "SLOW: no frame for 3.0 s; main thread in:
/// Viewport > Render View > Lighting Passes > Global Illumination". Reports again at 10, 30 and 60 s
/// (then every minute), and once more when frames resume. Application runs one.
class Watchdog {
public:
    explicit Watchdog(double firstReportSeconds = 3.0);
    ~Watchdog() = default; // the jthread stops and joins itself

    Watchdog(const Watchdog&) = delete;
    Watchdog& operator=(const Watchdog&) = delete;

private:
    void watch(std::stop_token stop) const;

    double first_;
    std::jthread thread_;
};

} // namespace eng

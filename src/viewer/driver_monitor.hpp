#ifndef GD_VIEWER_DRIVER_MONITOR_HPP
#define GD_VIEWER_DRIVER_MONITOR_HPP

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <stop_token>
#include <thread>

#include "device_client.hpp"
#include "device_status.hpp"

namespace gd::viewer {

inline constexpr UINT kDriverUpdatedMessage = WM_APP + 1;

struct DriverSnapshot {
    DriverDiagnostics diagnostics;
    std::chrono::steady_clock::time_point probed_at{};
};

// Probes the optional driver on a worker thread, outside the render loop.
// Each probe opens and closes its own handle, so the driver can be stopped
// at any time. Posts kDriverUpdatedMessage to the window after every probe.
// Destruction requests stop and joins; a probe is a few bounded system calls,
// so shutdown never waits longer than one probe.
class DriverMonitor {
public:
    explicit DriverMonitor(HWND notify_window, std::chrono::milliseconds interval = std::chrono::seconds(1))
        : notify_window_(notify_window), interval_(interval), worker_([this](std::stop_token stop) { run(stop); }) {}

    DriverMonitor(const DriverMonitor&) = delete;
    DriverMonitor& operator=(const DriverMonitor&) = delete;

    [[nodiscard]] DriverSnapshot snapshot() const {
        std::lock_guard lock(mutex_);
        return latest_;
    }

    void probe_now() {
        {
            std::lock_guard lock(mutex_);
            probe_requested_ = true;
        }
        wake_.notify_all();
    }

private:
    void run(std::stop_token stop) {
        std::uint64_t nonce = GetTickCount64() * 0x9E3779B97F4A7C15ull;
        std::unique_lock lock(mutex_);
        while (!stop.stop_requested()) {
            lock.unlock();
            DriverDiagnostics result = probe_driver(++nonce);
            const auto now = std::chrono::steady_clock::now();
            lock.lock();

            result.probe_count = latest_.diagnostics.probe_count + 1;
            latest_.diagnostics = result;
            latest_.probed_at = now;
            PostMessageW(notify_window_, kDriverUpdatedMessage, 0, 0);

            wake_.wait_for(lock, stop, interval_, [this] { return probe_requested_; });
            probe_requested_ = false;
        }
    }

    HWND notify_window_;
    std::chrono::milliseconds interval_;
    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    DriverSnapshot latest_;
    bool probe_requested_ = false;
    std::jthread worker_;  // last: starts after the members above exist, joins before they are destroyed
};

}  // namespace gd::viewer

#endif

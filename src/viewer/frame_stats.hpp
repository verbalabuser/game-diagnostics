#ifndef GD_VIEWER_FRAME_STATS_HPP
#define GD_VIEWER_FRAME_STATS_HPP

// Writes one CSV row per second of viewer runtime (--stats PATH): frame and
// render-time percentiles plus process resources and telemetry counters, for
// Phase 8 profiling and soak runs. Sample buffers are reused (no growth past
// the busiest second).

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>

#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#include "perf_stats.hpp"
#include "telemetry_monitor.hpp"

namespace gd::viewer {

class FrameStats {
public:
    bool open(const std::wstring& path) {
        if (_wfopen_s(&file_, path.c_str(), L"w") != 0 || file_ == nullptr) return false;
        std::fprintf(file_,
                     "t_s,frames,fps,render_p50_ms,render_p95_ms,render_max_ms,interval_p95_ms,interval_max_ms,"
                     "handles,gdi,user,working_set_kb,private_kb,snapshots,dropped,malformed,age_ms,entities\n");
        start_ = window_start_ = std::chrono::steady_clock::now();
        render_ms_.reserve(512);
        interval_ms_.reserve(512);
        return true;
    }

    ~FrameStats() {
        if (file_ != nullptr) std::fclose(file_);
    }

    [[nodiscard]] bool active() const noexcept { return file_ != nullptr; }

    void add_frame(double render_ms, double interval_ms) {
        if (file_ == nullptr) return;
        render_ms_.push_back(render_ms);
        if (interval_ms > 0.0) interval_ms_.push_back(interval_ms);
    }

    // Emits a row when a full second has passed since the previous row.
    void maybe_flush(const telemetry::TelemetryStatus& link, std::size_t entities) {
        if (file_ == nullptr) return;
        const auto now = std::chrono::steady_clock::now();
        const double window_s = std::chrono::duration<double>(now - window_start_).count();
        if (window_s < 1.0) return;

        const std::size_t frames = render_ms_.size();
        const double p50 = perf::percentile(render_ms_, 50.0);
        const double p95 = perf::percentile(render_ms_, 95.0);
        const double rmax = perf::percentile(render_ms_, 100.0);
        const double i95 = perf::percentile(interval_ms_, 95.0);
        const double imax = perf::percentile(interval_ms_, 100.0);

        HANDLE process = GetCurrentProcess();
        DWORD handles = 0;
        GetProcessHandleCount(process, &handles);
        PROCESS_MEMORY_COUNTERS_EX memory{};
        memory.cb = sizeof(memory);
        K32GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
        const double age_ms =
            link.received == 0 ? -1.0 : std::chrono::duration<double, std::milli>(now - link.last_received).count();

        std::fprintf(file_, "%.1f,%zu,%.1f,%.3f,%.3f,%.3f,%.3f,%.3f,%lu,%lu,%lu,%zu,%zu,%llu,%llu,%llu,%.1f,%zu\n",
                     std::chrono::duration<double>(now - start_).count(), frames,
                     static_cast<double>(frames) / window_s, p50, p95, rmax, i95, imax, handles,
                     GetGuiResources(process, GR_GDIOBJECTS), GetGuiResources(process, GR_USEROBJECTS),
                     memory.WorkingSetSize / 1024, memory.PrivateUsage / 1024,
                     static_cast<unsigned long long>(link.received), static_cast<unsigned long long>(link.dropped),
                     static_cast<unsigned long long>(link.malformed), age_ms, entities);
        std::fflush(file_);
        render_ms_.clear();
        interval_ms_.clear();
        window_start_ = now;
    }

private:
    std::FILE* file_ = nullptr;
    std::chrono::steady_clock::time_point start_{};
    std::chrono::steady_clock::time_point window_start_{};
    std::vector<double> render_ms_;
    std::vector<double> interval_ms_;
};

}  // namespace gd::viewer

#endif

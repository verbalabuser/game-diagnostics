// SimHost: deterministic fixed-step simulation and the telemetry pipe server.
//
//   SimHost.exe [--seed N] [--entities N] [--rate HZ] [--pipe NAME] [--duration SECONDS]
//   SimHost.exe --headless-ticks N [--seed N] [--entities N]
//
// The simulation thread advances exactly 60 ticks per second of wall time.
// The publisher thread serves one viewer at a time and sends the newest
// snapshot at --rate (default 30, max 60). Ctrl+C or --duration stop cleanly.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "device_client.hpp"  // UniqueHandle
#include "perf_stats.hpp"
#include "simulation.hpp"
#include "telemetry_codec.hpp"
#include "telemetry_pipe.hpp"

namespace {

using Clock = std::chrono::steady_clock;
using gd::UniqueHandle;

struct Options {
    gd::sim::Config sim;
    std::uint32_t rate_hz = 30;
    std::wstring pipe_path = GD_TELEMETRY_PIPE_PATH;
    std::uint64_t headless_ticks = 0;
    std::uint32_t duration_s = 0;  // 0 = until Ctrl+C
};

HANDLE g_stop = nullptr;

BOOL WINAPI on_console_ctrl(DWORD) {
    if (g_stop != nullptr) SetEvent(g_stop);
    return TRUE;
}

void log(const char* format, ...) {
    SYSTEMTIME now;
    GetLocalTime(&now);
    std::printf("[%02u:%02u:%02u.%03u] ", now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
    va_list args;
    va_start(args, format);
    std::vprintf(format, args);
    va_end(args);
    std::printf("\n");
    std::fflush(stdout);
}

bool parse_u64(const wchar_t* text, std::uint64_t min, std::uint64_t max, std::uint64_t& out) {
    wchar_t* end = nullptr;
    const unsigned long long value = std::wcstoull(text, &end, 10);
    if (end == text || *end != L'\0' || value < min || value > max) return false;
    out = value;
    return true;
}

bool parse_options(int argc, wchar_t** argv, Options& options) {
    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        const bool has_value = i + 1 < argc;
        std::uint64_t value = 0;
        if (arg == L"--seed" && has_value && parse_u64(argv[++i], 0, UINT64_MAX, value)) {
            options.sim.seed = value;
        } else if (arg == L"--entities" && has_value && parse_u64(argv[++i], 0, GD_TELEMETRY_MAX_ENTITIES, value)) {
            options.sim.entity_count = static_cast<std::uint32_t>(value);
        } else if (arg == L"--rate" && has_value && parse_u64(argv[++i], 1, 60, value)) {
            options.rate_hz = static_cast<std::uint32_t>(value);
        } else if (arg == L"--pipe" && has_value) {
            const std::wstring name = argv[++i];
            if (name.empty() || name.size() > 200 || name.find_first_of(L"\\/") != std::wstring::npos) return false;
            options.pipe_path = L"\\\\.\\pipe\\" + name;
        } else if (arg == L"--headless-ticks" && has_value && parse_u64(argv[++i], 1, 100000000, value)) {
            options.headless_ticks = value;
        } else if (arg == L"--duration" && has_value && parse_u64(argv[++i], 1, 86400, value)) {
            options.duration_s = static_cast<std::uint32_t>(value);
        } else {
            return false;
        }
    }
    return true;
}

// Sleeps until `deadline` or until the stop event is set. Returns false on stop.
bool wait_until(HANDLE timer, Clock::time_point deadline) {
    const auto remaining = deadline - Clock::now();
    if (remaining > Clock::duration::zero()) {
        LARGE_INTEGER due{};
        due.QuadPart = -std::max<long long>(
            1, std::chrono::duration_cast<std::chrono::nanoseconds>(remaining).count() / 100);
        SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
        HANDLE waits[2] = {g_stop, timer};
        return WaitForMultipleObjects(2, waits, FALSE, INFINITE) != WAIT_OBJECT_0;
    }
    return WaitForSingleObject(g_stop, 0) != WAIT_OBJECT_0;
}

HANDLE make_timer() {
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (timer == nullptr) timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    return timer;
}

// Latest simulation state, handed from the simulation thread to the publisher.
class SnapshotSlot {
public:
    void publish(std::shared_ptr<const gd::telemetry::Snapshot> snapshot) {
        std::lock_guard lock(mutex_);
        latest_ = std::move(snapshot);
    }
    std::shared_ptr<const gd::telemetry::Snapshot> latest() const {
        std::lock_guard lock(mutex_);
        return latest_;
    }

private:
    mutable std::mutex mutex_;
    std::shared_ptr<const gd::telemetry::Snapshot> latest_;
};

struct Counters {
    std::atomic<std::uint64_t> ticks{0};
    std::atomic<std::uint64_t> skipped_ticks{0};
    std::atomic<std::uint64_t> sent{0};
    std::atomic<std::uint64_t> clients{0};
    // Each written by one thread and read only after both threads joined.
    gd::perf::LatencyHistogram tick_lateness;  // wake time minus tick deadline
    gd::perf::LatencyHistogram send_time;      // time inside PipeServer::send
};

void print_histogram(const char* name, const gd::perf::LatencyHistogram& h) {
    std::printf("  %-13s n=%llu mean=%.3f ms max=%.3f ms |", name, static_cast<unsigned long long>(h.total()),
                h.mean(), h.max());
    const char* labels[gd::perf::LatencyHistogram::kBuckets] = {"<0.5", "<1", "<2", "<4", "<8", "<16", "<32", ">=32"};
    for (std::size_t i = 0; i < gd::perf::LatencyHistogram::kBuckets; ++i) {
        std::printf(" %s:%llu", labels[i], static_cast<unsigned long long>(h.count(i)));
    }
    std::printf("\n");
}

void simulation_thread(const Options& options, SnapshotSlot& slot, Counters& counters) {
    gd::sim::Simulation sim(options.sim);
    UniqueHandle timer(make_timer());
    const auto tick = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(gd::sim::kTickSeconds));
    const auto start = Clock::now();
    std::uint64_t scheduled = 0;  // ticks whose deadline has been processed

    slot.publish(std::make_shared<const gd::telemetry::Snapshot>(sim.snapshot(0)));
    while (wait_until(static_cast<HANDLE>(timer.get()), start + tick * static_cast<long long>(scheduled + 1))) {
        const auto woke = Clock::now();
        const auto deadline = start + tick * static_cast<long long>(scheduled + 1);
        if (woke >= deadline) {
            counters.tick_lateness.add(std::chrono::duration<double, std::milli>(woke - deadline).count());
        }
        const auto due = static_cast<std::uint64_t>((woke - start) / tick);
        if (due <= scheduled) continue;  // woke marginally early; wait again
        // Catch up at most 5 ticks per wake; beyond that, skip and count.
        const std::uint64_t behind = due - scheduled;
        const std::uint64_t run = std::min<std::uint64_t>(behind, 5);
        for (std::uint64_t i = 0; i < run; ++i) sim.step();
        counters.skipped_ticks += behind - run;
        scheduled += behind;
        counters.ticks = sim.ticks();
        slot.publish(std::make_shared<const gd::telemetry::Snapshot>(sim.snapshot(0)));
    }
}

void publisher_thread(const Options& options, gd::telemetry::PipeServer& server, SnapshotSlot& slot,
                      Counters& counters) {
    UniqueHandle timer(make_timer());
    const auto period =
        std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / options.rate_hz));
    std::uint64_t sequence = 0;
    std::vector<std::uint8_t> message;

    while (WaitForSingleObject(g_stop, 0) != WAIT_OBJECT_0) {
        const auto accepted = server.accept(g_stop, options.sim.entity_count);
        if (accepted.status == gd::telemetry::IoStatus::stopped) break;
        if (accepted.hello_status != GD_TELEMETRY_HELLO_OK) {
            log("viewer rejected: %s", accepted.detail.c_str());
            continue;
        }
        ++counters.clients;
        log("viewer connected (accepts up to %u entities)", accepted.max_entities);

        auto next = Clock::now();
        std::uint64_t sent_here = 0;
        while (wait_until(static_cast<HANDLE>(timer.get()), next)) {
            next += period;
            if (Clock::now() > next + period * 4) next = Clock::now();  // fell far behind: resync

            const auto latest = slot.latest();
            gd::telemetry::Snapshot snapshot = *latest;
            snapshot.sequence = ++sequence;
            gd::telemetry::encode_snapshot(snapshot, message);
            const auto send_start = Clock::now();
            const auto sent = server.send(message, g_stop, 1000);
            counters.send_time.add(std::chrono::duration<double, std::milli>(Clock::now() - send_start).count());
            if (sent.status != gd::telemetry::IoStatus::ok) {
                if (sent.status != gd::telemetry::IoStatus::stopped) {
                    log("viewer disconnected (%s) after %llu snapshots", gd::telemetry::to_string(sent.status),
                        static_cast<unsigned long long>(sent_here));
                }
                break;
            }
            ++sent_here;
            ++counters.sent;
        }
        server.disconnect();
    }
}

int run_headless(const Options& options) {
    gd::sim::Simulation sim(options.sim);
    for (std::uint64_t i = 0; i < options.headless_ticks; ++i) sim.step();
    std::printf("seed=%llu entities=%u ticks=%llu checksum=%016llx\n",
                static_cast<unsigned long long>(options.sim.seed), options.sim.entity_count,
                static_cast<unsigned long long>(sim.ticks()), static_cast<unsigned long long>(sim.checksum()));
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    Options options;
    if (!parse_options(argc, argv, options)) {
        std::fprintf(stderr,
                     "usage: SimHost [--seed N] [--entities 0..256] [--rate 1..60] [--pipe NAME] [--duration S]\n"
                     "       SimHost --headless-ticks N [--seed N] [--entities 0..256]\n");
        return 64;
    }
    if (options.headless_ticks != 0) return run_headless(options);

    UniqueHandle stop(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    g_stop = static_cast<HANDLE>(stop.get());
    SetConsoleCtrlHandler(on_console_ctrl, TRUE);

    gd::telemetry::PipeServer server;
    if (const std::uint32_t error = server.create(options.pipe_path); error != 0) {
        std::fprintf(stderr, "SimHost: cannot create %ls (Win32 error %u)%s\n", options.pipe_path.c_str(), error,
                     error == ERROR_ACCESS_DENIED || error == ERROR_PIPE_BUSY
                         ? ": another SimHost is already running"
                         : "");
        return 2;
    }

    log("SimHost: seed %llu, %u entities, %u snapshots/s, telemetry %u.%u on %ls",
        static_cast<unsigned long long>(options.sim.seed), options.sim.entity_count, options.rate_hz,
        GD_TELEMETRY_VERSION_MAJOR, GD_TELEMETRY_VERSION_MINOR, options.pipe_path.c_str());

    SnapshotSlot slot;
    Counters counters;
    {
        std::jthread sim([&] { simulation_thread(options, slot, counters); });
        std::jthread publisher([&] { publisher_thread(options, server, slot, counters); });
        WaitForSingleObject(g_stop, options.duration_s != 0 ? options.duration_s * 1000 : INFINITE);
        SetEvent(g_stop);
    }  // both threads observe g_stop and are joined here

    log("SimHost stopped: %llu ticks (%llu skipped), %llu snapshots sent, %llu viewer connections",
        static_cast<unsigned long long>(counters.ticks.load()),
        static_cast<unsigned long long>(counters.skipped_ticks.load()),
        static_cast<unsigned long long>(counters.sent.load()), static_cast<unsigned long long>(counters.clients.load()));
    print_histogram("tick lateness", counters.tick_lateness);
    print_histogram("send time", counters.send_time);
    std::fflush(stdout);
    g_stop = nullptr;
    return 0;
}

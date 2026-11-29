// TelemetryBench: Phase 8 micro- and transport benchmarks. Prints one line per
// measurement; exit code 0 unless a pipe step fails. Run the Release build.
//
//   simulation step / snapshot build (256 entities)
//   encode / decode of a 256-entity snapshot (22 736 bytes)
//   pipe delivery latency (write start -> decoded on the reader), unpaced and
//   paced at 30 and 60 messages per second

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "device_client.hpp"
#include "perf_stats.hpp"
#include "simulation.hpp"
#include "telemetry_codec.hpp"
#include "telemetry_pipe.hpp"

namespace {

using Clock = std::chrono::steady_clock;
namespace t = gd::telemetry;

double elapsed_ns(Clock::time_point start) {
    return std::chrono::duration<double, std::nano>(Clock::now() - start).count();
}

void report(const char* name, std::vector<double>& samples_us) {
    const double p50 = gd::perf::percentile(samples_us, 50);
    const double p95 = gd::perf::percentile(samples_us, 95);
    const double p99 = gd::perf::percentile(samples_us, 99);
    const double max = gd::perf::percentile(samples_us, 100);
    std::printf("%-34s n=%-6zu p50=%8.1f us  p95=%8.1f us  p99=%8.1f us  max=%8.1f us\n", name, samples_us.size(),
                p50, p95, p99, max);
}

void bench_cpu() {
    gd::sim::Config config;
    config.entity_count = 256;
    gd::sim::Simulation sim(config);

    constexpr int kSteps = 60 * 600;  // ten simulated minutes
    auto start = Clock::now();
    for (int i = 0; i < kSteps; ++i) sim.step();
    std::printf("%-34s %.2f us per tick (%d ticks)\n", "simulation step, 256 entities", elapsed_ns(start) / kSteps / 1000.0,
                kSteps);

    constexpr int kOps = 20000;
    start = Clock::now();
    std::size_t sink = 0;
    for (int i = 0; i < kOps; ++i) sink += sim.snapshot(static_cast<std::uint64_t>(i)).entities.size();
    std::printf("%-34s %.2f us per snapshot\n", "snapshot build, 256 entities", elapsed_ns(start) / kOps / 1000.0);

    const t::Snapshot snapshot = sim.snapshot(1);
    std::vector<std::uint8_t> bytes;
    start = Clock::now();
    for (int i = 0; i < kOps; ++i) t::encode_snapshot(snapshot, bytes);
    const double encode_ns = elapsed_ns(start) / kOps;
    std::printf("%-34s %.2f us per message, %.0f MB/s (%zu bytes)\n", "encode, 256 entities", encode_ns / 1000.0,
                static_cast<double>(bytes.size()) / encode_ns * 1000.0, bytes.size());

    t::Snapshot decoded;
    start = Clock::now();
    for (int i = 0; i < kOps; ++i) {
        if (t::decode_snapshot(bytes, 256, decoded) != t::DecodeError::ok) std::abort();
    }
    const double decode_ns = elapsed_ns(start) / kOps;
    std::printf("%-34s %.2f us per message, %.0f MB/s\n", "decode + validate, 256 entities", decode_ns / 1000.0,
                static_cast<double>(bytes.size()) / decode_ns * 1000.0);
    if (sink == 0) std::printf("(unreachable)\n");
}

// Sends `count` snapshots over a real pipe, `rate_hz` = 0 for back-to-back.
// Latency = reader's decode completion minus the writer's time just before
// WriteFile, both from the same steady clock.
bool bench_pipe(const char* name, int count, int rate_hz) {
    const std::wstring path =
        L"\\\\.\\pipe\\GdDiagLab.Bench." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(rate_hz);
    gd::UniqueHandle stop(CreateEventW(nullptr, TRUE, FALSE, nullptr));

    t::PipeServer server;
    if (server.create(path) != 0) return false;

    gd::sim::Config config;
    config.entity_count = 256;
    gd::sim::Simulation sim(config);
    auto send_ns = std::make_unique<std::atomic<std::int64_t>[]>(static_cast<std::size_t>(count) + 1);
    const auto origin = Clock::now();
    std::atomic<bool> server_ok{true};

    std::thread writer([&] {
        const auto accepted = server.accept(stop.get(), 256);
        if (accepted.hello_status != GD_TELEMETRY_HELLO_OK) {
            server_ok = false;
            return;
        }
        std::vector<std::uint8_t> message;
        auto next = Clock::now();
        for (int i = 1; i <= count; ++i) {
            if (rate_hz > 0) {
                next += std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / rate_hz));
                std::this_thread::sleep_until(next);
            }
            sim.step();
            t::encode_snapshot(sim.snapshot(static_cast<std::uint64_t>(i)), message);
            send_ns[static_cast<std::size_t>(i)].store(
                std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - origin).count(),
                std::memory_order_release);
            if (server.send(message, stop.get(), 2000).status != t::IoStatus::ok) {
                server_ok = false;
                return;
            }
        }
    });

    t::PipeClient client;
    const auto connected = client.connect(path, stop.get(), 256, 2000);
    if (!connected.ready()) {
        SetEvent(stop.get());
        writer.join();
        return false;
    }

    std::vector<double> latency_us;
    latency_us.reserve(static_cast<std::size_t>(count));
    const auto first = Clock::now();
    t::Snapshot snapshot;
    bool ok = true;
    for (int i = 0; i < count && ok; ++i) {
        std::span<const std::uint8_t> message;
        ok = client.read_message(stop.get(), 3000, message).status == t::IoStatus::ok &&
             t::decode_snapshot(message, 256, snapshot) == t::DecodeError::ok;
        if (!ok) break;
        const auto now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - origin).count();
        const auto sent = send_ns[static_cast<std::size_t>(snapshot.sequence)].load(std::memory_order_acquire);
        latency_us.push_back(static_cast<double>(now_ns - sent) / 1000.0);
    }
    const double seconds = std::chrono::duration<double>(Clock::now() - first).count();
    client.close();
    writer.join();
    if (!ok || !server_ok) return false;

    report(name, latency_us);
    if (rate_hz == 0) {
        std::printf("%-34s %.0f messages/s, %.0f MB/s\n", "  unpaced throughput", count / seconds,
                    count * 22736.0 / seconds / 1e6);
    }
    return true;
}

}  // namespace

int main() {
    std::printf("TelemetryBench (build %s %s)\n", __DATE__, __TIME__);
    bench_cpu();
    bool ok = bench_pipe("pipe latency, unpaced", 5000, 0);
    ok = bench_pipe("pipe latency, 30 msg/s", 150, 30) && ok;
    ok = bench_pipe("pipe latency, 60 msg/s", 300, 60) && ok;
    if (!ok) {
        std::fprintf(stderr, "TelemetryBench: a pipe benchmark failed\n");
        return 1;
    }
    return 0;
}

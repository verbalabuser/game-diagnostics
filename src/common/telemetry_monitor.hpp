#ifndef GD_COMMON_TELEMETRY_MONITOR_HPP
#define GD_COMMON_TELEMETRY_MONITOR_HPP

// Windows-only. Reads telemetry on a worker thread with automatic reconnect.
// Only the newest two validated snapshots are kept (bounded handoff); the UI
// thread takes shared, immutable references. Destruction stops and joins the
// worker; every blocking call inside is bounded by the stop event.

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "device_client.hpp"  // UniqueHandle
#include "telemetry_codec.hpp"

namespace gd::telemetry {

enum class LinkState {
    starting,
    waiting_for_server,  // SimHost not running, disconnected, or silent
    server_busy,         // another viewer holds the single pipe instance
    connected,
    version_mismatch,
    rejected,            // capacity, bad request, or access denied
    protocol_error,      // malformed or oversize message; reconnecting
};
[[nodiscard]] const char* to_string(LinkState state) noexcept;

struct MonitorConfig {
    std::wstring pipe_path = GD_TELEMETRY_PIPE_PATH;
    std::uint32_t max_entities = GD_TELEMETRY_MAX_ENTITIES;
    std::uint32_t retry_ms = 1000;             // delay before reconnecting
    std::uint32_t stale_disconnect_ms = 5000;  // reconnect if no snapshot for this long
    std::uint32_t handshake_timeout_ms = 2000;
};

struct TelemetryStatus {
    LinkState state = LinkState::starting;
    std::string detail;
    std::string last_problem;       // why the most recent connection ended abnormally; kept across reconnects
    std::uint64_t received = 0;     // valid snapshots, all connections
    std::uint64_t dropped = 0;      // sequence gaps within a connection
    std::uint64_t malformed = 0;    // rejected messages (each ends a connection)
    std::uint64_t connections = 0;  // successful handshakes
    std::uint16_t server_major = 0;
    std::uint16_t server_minor = 0;
    std::uint32_t negotiated_max = 0;
    std::chrono::steady_clock::time_point last_received{};
};

struct SnapshotPair {
    std::shared_ptr<const Snapshot> previous;
    std::shared_ptr<const Snapshot> latest;
};

class TelemetryMonitor {
public:
    // `on_update` runs on the worker thread after each state change or
    // snapshot; keep it cheap (e.g. PostMessage).
    explicit TelemetryMonitor(MonitorConfig config, std::function<void()> on_update = {});
    ~TelemetryMonitor();

    TelemetryMonitor(const TelemetryMonitor&) = delete;
    TelemetryMonitor& operator=(const TelemetryMonitor&) = delete;

    [[nodiscard]] TelemetryStatus status() const;
    [[nodiscard]] SnapshotPair snapshots() const;

private:
    void run(std::stop_token stop);
    void set_state(LinkState state, std::string detail);
    void end_connection(LinkState state, std::string problem, bool malformed);
    void notify() const;

    MonitorConfig config_;
    std::function<void()> on_update_;
    UniqueHandle stop_event_;
    mutable std::mutex mutex_;
    TelemetryStatus status_;
    SnapshotPair snapshots_;
    std::jthread worker_;  // last: joins before the members above are destroyed
};

// Panel lines (ASCII) for the viewer's diagnostics view.
[[nodiscard]] std::vector<std::string> describe(const TelemetryStatus& status, const SnapshotPair& snapshots,
                                                std::chrono::steady_clock::time_point now);

}  // namespace gd::telemetry

#endif

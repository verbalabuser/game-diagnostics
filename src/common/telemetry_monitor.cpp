#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "telemetry_monitor.hpp"

#include <cstdio>

#include "telemetry_pipe.hpp"

namespace gd::telemetry {

namespace {

constexpr std::uint32_t kReadSliceMs = 250;  // re-check staleness this often

using Clock = std::chrono::steady_clock;

}  // namespace

const char* to_string(LinkState state) noexcept {
    switch (state) {
    case LinkState::starting: return "starting";
    case LinkState::waiting_for_server: return "waiting for SimHost";
    case LinkState::server_busy: return "SimHost busy";
    case LinkState::connected: return "connected";
    case LinkState::version_mismatch: return "version mismatch";
    case LinkState::rejected: return "rejected";
    case LinkState::protocol_error: return "protocol error";
    }
    return "unknown";
}

TelemetryMonitor::TelemetryMonitor(MonitorConfig config, std::function<void()> on_update)
    : config_(std::move(config)),
      on_update_(std::move(on_update)),
      stop_event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)),
      worker_([this](std::stop_token stop) { run(stop); }) {}

TelemetryMonitor::~TelemetryMonitor() {
    worker_.request_stop();  // the stop_callback in run() sets stop_event_
    if (worker_.joinable()) worker_.join();
}

TelemetryStatus TelemetryMonitor::status() const {
    std::lock_guard lock(mutex_);
    return status_;
}

SnapshotPair TelemetryMonitor::snapshots() const {
    std::lock_guard lock(mutex_);
    return snapshots_;
}

void TelemetryMonitor::set_state(LinkState state, std::string detail) {
    {
        std::lock_guard lock(mutex_);
        status_.state = state;
        status_.detail = std::move(detail);
    }
    notify();
}

void TelemetryMonitor::end_connection(LinkState state, std::string problem, bool malformed) {
    {
        std::lock_guard lock(mutex_);
        if (malformed) ++status_.malformed;
        status_.state = state;
        status_.detail = problem;
        status_.last_problem = std::move(problem);
    }
    notify();
}

void TelemetryMonitor::notify() const {
    if (on_update_) on_update_();
}

void TelemetryMonitor::run(std::stop_token stop) {
    HANDLE stop_event = static_cast<HANDLE>(stop_event_.get());
    if (stop_event == nullptr) return;
    std::stop_callback wake(stop, [stop_event] { SetEvent(stop_event); });

    PipeClient client;
    while (!stop.stop_requested()) {
        const PipeClient::Connected connected =
            client.connect(config_.pipe_path, stop_event, config_.max_entities, config_.handshake_timeout_ms);
        if (stop.stop_requested()) break;

        if (!connected.ready()) {
            char detail[160];
            LinkState state = LinkState::waiting_for_server;
            if (connected.status == IoStatus::failed && connected.error == ERROR_FILE_NOT_FOUND) {
                std::snprintf(detail, sizeof(detail), "SimHost is not running");
            } else if (connected.status == IoStatus::failed && connected.error == ERROR_PIPE_BUSY) {
                state = LinkState::server_busy;
                std::snprintf(detail, sizeof(detail), "another viewer is connected");
            } else if (connected.status == IoStatus::failed && connected.error == ERROR_ACCESS_DENIED) {
                state = LinkState::rejected;
                std::snprintf(detail, sizeof(detail), "access denied (SimHost runs as another user?)");
            } else if (connected.status != IoStatus::ok) {
                std::snprintf(detail, sizeof(detail), "handshake %s (Win32 error %u)", to_string(connected.status),
                              static_cast<unsigned>(connected.error));
            } else if (connected.decode == DecodeError::version_mismatch ||
                       connected.hello_status == GD_TELEMETRY_HELLO_VERSION_MISMATCH) {
                state = LinkState::version_mismatch;
                std::snprintf(detail, sizeof(detail), "SimHost protocol %u.%u, viewer %u.%u",
                              static_cast<unsigned>(connected.server_major),
                              static_cast<unsigned>(connected.server_minor), GD_TELEMETRY_VERSION_MAJOR,
                              GD_TELEMETRY_VERSION_MINOR);
            } else if (connected.decode != DecodeError::ok) {
                state = LinkState::protocol_error;
                std::snprintf(detail, sizeof(detail), "bad HELLO_ACK: %s", to_string(connected.decode));
            } else if (connected.hello_status == GD_TELEMETRY_HELLO_CAPACITY) {
                state = LinkState::rejected;
                std::snprintf(detail, sizeof(detail), "SimHost has more entities than the viewer accepts (%u)",
                              config_.max_entities);
            } else {
                state = LinkState::rejected;
                std::snprintf(detail, sizeof(detail), "SimHost rejected the handshake (status %u)",
                              connected.hello_status);
            }
            set_state(state, detail);
            WaitForSingleObject(stop_event, config_.retry_ms);
            continue;
        }

        {
            std::lock_guard lock(mutex_);
            ++status_.connections;
            status_.server_major = connected.server_major;
            status_.server_minor = connected.server_minor;
            status_.negotiated_max = connected.max_entities;
        }
        set_state(LinkState::connected, "");

        bool have_sequence = false;
        std::uint64_t last_sequence = 0;
        auto last_received = Clock::now();
        while (!stop.stop_requested()) {
            std::span<const std::uint8_t> message;
            const IoResult read = client.read_message(stop_event, kReadSliceMs, message);
            if (read.status == IoStatus::stopped) break;
            if (read.status == IoStatus::timed_out) {
                const auto silent_ms =
                    std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - last_received).count();
                if (silent_ms >= static_cast<long long>(config_.stale_disconnect_ms)) {
                    end_connection(LinkState::waiting_for_server,
                                   "no snapshot for " + std::to_string(silent_ms) + " ms; reconnecting", false);
                    break;
                }
                continue;
            }
            if (read.status == IoStatus::too_large) {
                end_connection(LinkState::protocol_error, "message too large", true);
                break;
            }
            if (read.status != IoStatus::ok) {
                end_connection(LinkState::waiting_for_server,
                               std::string("SimHost disconnected (") + to_string(read.status) + ")", false);
                break;
            }

            auto snapshot = std::make_shared<Snapshot>();
            const DecodeError decoded = decode_snapshot(message, connected.max_entities, *snapshot);
            if (decoded != DecodeError::ok) {
                end_connection(LinkState::protocol_error, to_string(decoded), true);
                break;
            }

            last_received = Clock::now();
            {
                std::lock_guard lock(mutex_);
                if (have_sequence && snapshot->sequence > last_sequence + 1) {
                    status_.dropped += snapshot->sequence - last_sequence - 1;
                }
                have_sequence = true;
                last_sequence = snapshot->sequence;
                ++status_.received;
                status_.last_received = last_received;
                snapshots_.previous = std::move(snapshots_.latest);
                snapshots_.latest = std::move(snapshot);
            }
            notify();
        }

        client.close();
        if (!stop.stop_requested()) WaitForSingleObject(stop_event, config_.retry_ms);
    }
}

std::vector<std::string> describe(const TelemetryStatus& status, const SnapshotPair& snapshots,
                                  std::chrono::steady_clock::time_point now) {
    std::vector<std::string> lines;
    char buffer[200];

    if (status.state == LinkState::connected) {
        std::snprintf(buffer, sizeof(buffer), "Telemetry: connected (SimHost %u.%u)",
                      static_cast<unsigned>(status.server_major), static_cast<unsigned>(status.server_minor));
    } else if (status.detail.empty()) {
        std::snprintf(buffer, sizeof(buffer), "Telemetry: %s", to_string(status.state));
    } else {
        std::snprintf(buffer, sizeof(buffer), "Telemetry: %s - %s", to_string(status.state), status.detail.c_str());
    }
    lines.emplace_back(buffer);

    std::snprintf(buffer, sizeof(buffer), "Snapshots: %llu received, %llu dropped, %llu malformed",
                  static_cast<unsigned long long>(status.received), static_cast<unsigned long long>(status.dropped),
                  static_cast<unsigned long long>(status.malformed));
    lines.emplace_back(buffer);

    if (snapshots.latest) {
        const double age_ms =
            std::chrono::duration<double, std::milli>(now - status.last_received).count();
        std::snprintf(buffer, sizeof(buffer), "Entities: %zu   Tick: %llu   Age: %.0f ms%s",
                      snapshots.latest->entities.size(), static_cast<unsigned long long>(snapshots.latest->ticks),
                      age_ms, age_ms > 500.0 ? "  (stale)" : "");
        lines.emplace_back(buffer);
    }
    if (!status.last_problem.empty() && status.state == LinkState::connected) {
        lines.emplace_back("Last problem: " + status.last_problem);
    }
    return lines;
}

}  // namespace gd::telemetry

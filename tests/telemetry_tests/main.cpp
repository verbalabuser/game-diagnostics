// TelemetryTests: headless Phase 5 integration tests. Runs on any Windows
// machine (no driver, no VM). Uses the real SimHost.exe from the same folder
// for the happy path, busy/reject/reconnect cases, and determinism, and
// in-process hostile servers for malformed, oversize, and silent peers.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include "device_client.hpp"
#include "simulation.hpp"
#include "telemetry_codec.hpp"
#include "telemetry_monitor.hpp"
#include "telemetry_pipe.hpp"

namespace {

using namespace std::chrono_literals;
using gd::UniqueHandle;
namespace t = gd::telemetry;

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const char* what, const std::string& detail = {}) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s%s%s\n", what, detail.empty() ? "" : " -- ", detail.c_str());
    }
}

std::wstring unique_pipe_name(const wchar_t* tag) {
    static int counter = 0;
    return L"GdDiagLab.Test." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(++counter) + L"." +
           tag;
}

std::wstring pipe_path(const std::wstring& name) { return L"\\\\.\\pipe\\" + name; }

std::wstring sim_host_path() {
    wchar_t self[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring path(self, length);
    return path.substr(0, path.find_last_of(L'\\') + 1) + L"SimHost.exe";
}

// Polls `predicate` until true or the timeout elapses.
bool wait_for(const std::function<bool()>& predicate, std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) return true;
        std::this_thread::sleep_for(20ms);
    }
    return predicate();
}

class ChildProcess {
public:
    // Starts SimHost with `arguments`; stdout/stderr captured if `capture`.
    bool start(const std::wstring& arguments, bool capture = false) {
        std::wstring command = L"\"" + sim_host_path() + L"\" " + arguments;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        HANDLE write_end = nullptr;
        if (capture) {
            SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
            HANDLE read_end = nullptr;
            if (!CreatePipe(&read_end, &write_end, &inherit, 0)) return false;
            SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
            output_.reset(read_end);
            startup.dwFlags = STARTF_USESTDHANDLES;
            startup.hStdOutput = write_end;
            startup.hStdError = write_end;
            startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        } else {
            startup.dwFlags = STARTF_USESTDHANDLES;
            startup.hStdOutput = nullptr;  // quiet
            startup.hStdError = nullptr;
        }
        PROCESS_INFORMATION info{};
        const BOOL created = CreateProcessW(nullptr, command.data(), nullptr, nullptr, capture ? TRUE : FALSE,
                                            CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info);
        if (write_end != nullptr) CloseHandle(write_end);
        if (!created) return false;
        CloseHandle(info.hThread);
        process_.reset(info.hProcess);
        return true;
    }

    // Waits for exit; returns the exit code or -1 on timeout.
    int wait(DWORD timeout_ms) {
        if (WaitForSingleObject(process_.get(), timeout_ms) != WAIT_OBJECT_0) return -1;
        DWORD code = 0;
        GetExitCodeProcess(process_.get(), &code);
        return static_cast<int>(code);
    }

    std::string read_output() {
        std::string text;
        char buffer[512];
        DWORD bytes = 0;
        while (output_.valid() && ReadFile(output_.get(), buffer, sizeof(buffer), &bytes, nullptr) && bytes > 0) {
            text.append(buffer, bytes);
        }
        return text;
    }

    void kill() {
        if (process_.valid()) {
            TerminateProcess(process_.get(), 99);
            WaitForSingleObject(process_.get(), 5000);
        }
    }

    ~ChildProcess() {
        if (process_.valid() && WaitForSingleObject(process_.get(), 0) == WAIT_TIMEOUT) kill();
    }

private:
    UniqueHandle process_;
    UniqueHandle output_;
};

// Waits until a pipe with this path exists (SimHost finished starting).
bool wait_for_pipe(const std::wstring& path) {
    return wait_for([&] { return WaitNamedPipeW(path.c_str(), 0) || GetLastError() == ERROR_SEM_TIMEOUT; }, 5s);
}

t::MonitorConfig fast_config(const std::wstring& path) {
    t::MonitorConfig config;
    config.pipe_path = path;
    config.retry_ms = 100;
    config.stale_disconnect_ms = 1500;
    config.handshake_timeout_ms = 1000;
    return config;
}

// --------------------------------------------------------------- tests

void test_headless_determinism() {
    const auto run = [](const wchar_t* args) {
        ChildProcess child;
        if (!child.start(args, true)) return std::string("<start failed>");
        std::string out = child.read_output();
        child.wait(10000);
        return out;
    };
    const std::string a = run(L"--headless-ticks 3600 --seed 7");
    const std::string b = run(L"--headless-ticks 3600 --seed 7");
    const std::string c = run(L"--headless-ticks 3600 --seed 8");
    check(a.find("ticks=3600 checksum=") != std::string::npos, "headless run reports ticks and checksum", a);
    check(a == b, "same seed gives identical checksum", a + " vs " + b);
    check(a != c, "different seed gives a different checksum");

    ChildProcess bad;
    check(bad.start(L"--entities 999") && bad.wait(5000) == 64, "invalid arguments exit with 64");
}

void test_live_session() {
    const std::wstring name = unique_pipe_name(L"live");
    const std::wstring path = pipe_path(name);
    ChildProcess sim;
    check(sim.start(L"--pipe " + name + L" --entities 64 --rate 60"), "SimHost starts");
    check(wait_for_pipe(path), "SimHost creates its pipe");

    // Rejections first, while no viewer holds the single instance.
    {
        UniqueHandle stop(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        t::PipeClient raw;
        auto c = raw.connect(path, stop.get(), 256, 2000, 2);
        check(c.status == t::IoStatus::ok && c.hello_status == GD_TELEMETRY_HELLO_VERSION_MISMATCH,
              "version 2 client gets VERSION_MISMATCH", std::to_string(c.hello_status));
        check(c.server_major == GD_TELEMETRY_VERSION_MAJOR, "ACK carries the server's version");
        check(!raw.is_open(), "client closes after a rejected handshake");

        c = raw.connect(path, stop.get(), 8, 2000);
        check(c.status == t::IoStatus::ok && c.hello_status == GD_TELEMETRY_HELLO_CAPACITY,
              "client accepting 8 entities gets CAPACITY for 64", std::to_string(c.hello_status));

        c = raw.connect(path, stop.get(), 0, 2000);
        check(c.status == t::IoStatus::ok && c.hello_status == GD_TELEMETRY_HELLO_BAD_REQUEST,
              "max_entities 0 gets BAD_REQUEST");
    }

    t::TelemetryMonitor monitor(fast_config(path));
    const bool got = wait_for([&] { return monitor.status().received >= 60; }, 6s);
    const t::TelemetryStatus status = monitor.status();
    check(got, "viewer receives 60 snapshots", std::to_string(status.received));
    check(status.state == t::LinkState::connected, "link state connected", t::to_string(status.state));
    check(status.malformed == 0 && status.dropped == 0, "no malformed or dropped snapshots",
          std::to_string(status.malformed) + "/" + std::to_string(status.dropped));
    check(status.connections == 1, "one connection");
    check(status.negotiated_max == GD_TELEMETRY_MAX_ENTITIES, "negotiated max is 256");

    const t::SnapshotPair pair = monitor.snapshots();
    check(pair.latest && pair.previous, "two newest snapshots available");
    if (pair.latest && pair.previous) {
        check(pair.latest->entities.size() == 64, "64 entities per snapshot");
        check(pair.latest->sequence == pair.previous->sequence + 1, "consecutive sequence numbers");
        check(pair.latest->ticks >= pair.previous->ticks, "ticks never go backwards");
        check(pair.latest->viewport_width == 1920 && pair.latest->viewport_height == 1080, "viewport 1920x1080");
    }

    // Single instance: a second viewer is told the simulator is busy.
    {
        UniqueHandle stop(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        t::PipeClient second;
        const auto c = second.connect(path, stop.get(), 256, 1000);
        check(c.status == t::IoStatus::failed && c.error == ERROR_PIPE_BUSY, "second viewer gets ERROR_PIPE_BUSY",
              std::to_string(c.error));
    }

    // Single instance: a second SimHost on the same name refuses to start.
    ChildProcess duplicate;
    check(duplicate.start(L"--pipe " + name + L" --duration 5") && duplicate.wait(5000) == 2,
          "second SimHost on the same pipe exits with 2");

    // Crash and restart: the viewer notices and reconnects on its own.
    sim.kill();
    check(wait_for([&] { return monitor.status().state != t::LinkState::connected; }, 3s),
          "viewer notices SimHost exit", t::to_string(monitor.status().state));
    const std::uint64_t before = monitor.status().received;
    ChildProcess restarted;
    check(restarted.start(L"--pipe " + name + L" --entities 64 --rate 60"), "SimHost restarts");
    check(wait_for([&] { return monitor.status().connections == 2 && monitor.status().received > before + 10; }, 8s),
          "viewer reconnects and resumes", std::to_string(monitor.status().connections));

    // Viewer goes away, SimHost keeps serving the next one.
}

void test_server_survives_viewer_restarts() {
    const std::wstring name = unique_pipe_name(L"cycle");
    const std::wstring path = pipe_path(name);
    ChildProcess sim;
    check(sim.start(L"--pipe " + name + L" --entities 16 --rate 60"), "SimHost starts (cycle)");
    check(wait_for_pipe(path), "SimHost pipe ready (cycle)");

    bool all = true;
    for (int i = 0; i < 10; ++i) {
        t::TelemetryMonitor monitor(fast_config(path));
        all = all && wait_for([&] { return monitor.status().received >= 3; }, 5s);
    }  // each monitor is destroyed (stop + join) while connected
    check(all, "10 consecutive viewers connect and receive");

    // Clean, bounded shutdown on --duration.
    ChildProcess timed;
    const std::wstring other = unique_pipe_name(L"timed");
    check(timed.start(L"--pipe " + other + L" --duration 1") && timed.wait(5000) == 0,
          "SimHost --duration 1 exits cleanly with 0");
}

// In-process hostile server: completes the handshake, then runs `behaviour`.
class FakeServer {
public:
    FakeServer(const std::wstring& path, std::function<void(t::PipeServer&, HANDLE)> behaviour)
        : stop_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
        created_ = server_.create(path);
        thread_ = std::thread([this, behaviour] {
            while (WaitForSingleObject(stop_.get(), 0) != WAIT_OBJECT_0) {
                const auto accepted = server_.accept(stop_.get(), 4);
                if (accepted.status == t::IoStatus::stopped) break;
                if (accepted.hello_status != GD_TELEMETRY_HELLO_OK) continue;
                ++accepted_;
                behaviour(server_, stop_.get());
                server_.disconnect();
            }
        });
    }
    ~FakeServer() {
        SetEvent(stop_.get());
        thread_.join();
    }
    std::uint32_t created() const { return created_; }
    int accepted() const { return accepted_; }

private:
    UniqueHandle stop_;
    t::PipeServer server_;
    std::uint32_t created_ = 0;
    std::atomic<int> accepted_{0};
    std::thread thread_;
};

std::vector<std::uint8_t> valid_message(std::uint64_t sequence) {
    gd::sim::Config config;
    config.entity_count = 4;
    gd::sim::Simulation sim(config);
    sim.step();
    std::vector<std::uint8_t> bytes;
    t::encode_snapshot(sim.snapshot(sequence), bytes);
    return bytes;
}

void test_hostile_servers() {
    // Malformed snapshot (NaN in the camera): counted, connection dropped, reconnect.
    {
        const std::wstring path = pipe_path(unique_pipe_name(L"nan"));
        FakeServer server(path, [](t::PipeServer& s, HANDLE stop) {
            auto bytes = valid_message(1);
            (void)s.send(bytes, stop, 1000);
            const float nan = std::numeric_limits<float>::quiet_NaN();
            std::memcpy(bytes.data() + sizeof(gd_telemetry_header) + offsetof(gd_telemetry_snapshot, fov_y), &nan,
                        sizeof(nan));
            (void)s.send(bytes, stop, 1000);
            WaitForSingleObject(stop, 3000);
        });
        check(server.created() == 0, "fake server created");
        t::TelemetryMonitor monitor(fast_config(path));
        check(wait_for([&] { return monitor.status().malformed >= 1; }, 5s), "NaN snapshot counted as malformed");
        const auto status = monitor.status();
        check(status.received >= 1, "valid snapshot before it was accepted");
        check(status.last_problem == "non-finite value", "last problem names the defect", status.last_problem);
        check(wait_for([&] { return server.accepted() >= 2; }, 5s), "viewer reconnects after a malformed snapshot");
        check(monitor.snapshots().latest != nullptr, "last good snapshot is kept");
    }

    // Oversize message (70 000 bytes): rejected without reading it into a snapshot.
    {
        const std::wstring path = pipe_path(unique_pipe_name(L"big"));
        FakeServer server(path, [](t::PipeServer& s, HANDLE stop) {
            const std::vector<std::uint8_t> huge(70000, 0xAB);
            (void)s.send(huge, stop, 1000);
            WaitForSingleObject(stop, 3000);
        });
        t::TelemetryMonitor monitor(fast_config(path));
        check(wait_for([&] { return monitor.status().malformed >= 1; }, 5s), "oversize message counted as malformed");
        check(monitor.status().received == 0, "nothing accepted from the oversize peer");
        check(monitor.status().last_problem == "message too large", "oversize reported",
              monitor.status().last_problem);
    }

    // Silent server: the viewer marks the link stale and reconnects.
    {
        const std::wstring path = pipe_path(unique_pipe_name(L"silent"));
        FakeServer server(path, [](t::PipeServer&, HANDLE stop) { WaitForSingleObject(stop, 10000); });
        t::MonitorConfig config = fast_config(path);
        config.stale_disconnect_ms = 400;
        t::TelemetryMonitor monitor(config);
        check(wait_for([&] { return monitor.status().last_problem.find("no snapshot") != std::string::npos; }, 5s),
              "silent server detected as stale", monitor.status().last_problem);
        check(monitor.status().malformed == 0, "staleness is not counted as malformed");
    }

    // Sequence gaps are reported as dropped snapshots.
    {
        const std::wstring path = pipe_path(unique_pipe_name(L"gap"));
        FakeServer server(path, [](t::PipeServer& s, HANDLE stop) {
            for (std::uint64_t sequence : {1ull, 2ull, 5ull, 6ull}) (void)s.send(valid_message(sequence), stop, 1000);
            WaitForSingleObject(stop, 3000);
        });
        t::TelemetryMonitor monitor(fast_config(path));
        check(wait_for([&] { return monitor.status().received >= 4; }, 5s), "gap stream received");
        check(monitor.status().dropped == 2, "sequence gap 2 -> 5 counts 2 dropped",
              std::to_string(monitor.status().dropped));
    }

    // Nothing listening: the viewer waits without error and stops promptly.
    {
        t::TelemetryMonitor monitor(fast_config(pipe_path(unique_pipe_name(L"none"))));
        check(wait_for([&] { return monitor.status().state == t::LinkState::waiting_for_server; }, 3s),
              "no SimHost: waiting for server");
        const auto start = std::chrono::steady_clock::now();
        {
            t::TelemetryMonitor quick(fast_config(pipe_path(unique_pipe_name(L"none2"))));
            std::this_thread::sleep_for(50ms);
        }
        check(std::chrono::steady_clock::now() - start < 1500ms, "monitor shuts down within 1.5 s");
    }

    // Name squatting: a second server on an existing name fails.
    {
        const std::wstring path = pipe_path(unique_pipe_name(L"dup"));
        FakeServer first(path, [](t::PipeServer&, HANDLE stop) { WaitForSingleObject(stop, 1000); });
        t::PipeServer second;
        const std::uint32_t error = second.create(path);
        check(error == ERROR_ACCESS_DENIED || error == ERROR_PIPE_BUSY, "second server on the same name is refused",
              std::to_string(error));
    }
}

}  // namespace

int main() {
    test_headless_determinism();
    test_live_session();
    test_server_survives_viewer_restarts();
    test_hostile_servers();

    if (g_failures != 0) {
        std::fprintf(stderr, "TelemetryTests: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("TelemetryTests: %d checks passed\n", g_checks);
    return 0;
}

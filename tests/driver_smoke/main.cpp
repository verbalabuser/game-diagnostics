// DriverSmoke: Phase 3 VM test client for GdDiag.sys.
//
//   DriverSmoke.exe                  elevated, driver loaded: positive + negative IOCTL tests
//   DriverSmoke.exe --cycles N       repeat open/query/echo/close N times (default 1)
//   DriverSmoke.exe --expect-absent  driver not loaded: open must fail with ERROR_FILE_NOT_FOUND
//   DriverSmoke.exe --expect-denied  standard user: open must fail with ERROR_ACCESS_DENIED
//   DriverSmoke.exe --stress S [--threads N]
//                                    N threads (default 8) of randomized valid/invalid IOCTLs
//                                    for S seconds with open/close churn (Phase 9)
//
// Exit code 0 means every check passed.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winioctl.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include <thread>
#include <vector>

#include "device_client.hpp"
#include "device_status.hpp"
#include "gd_driver_protocol.h"

namespace {

std::uint64_t g_probe_nonce = 0xC0FFEE0000000000ull;

constexpr DWORD kUnknownIoctl = CTL_CODE(FILE_DEVICE_UNKNOWN, 0x8FF, METHOD_BUFFERED, FILE_READ_ACCESS);

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const char* what, DWORD detail = 0) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s (Win32 error/bytes %lu)\n", what, detail);
    }
}

class Handle {
public:
    explicit Handle(HANDLE value) noexcept : value_(value) {}
    ~Handle() {
        if (valid()) CloseHandle(value_);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    [[nodiscard]] bool valid() const noexcept { return value_ != INVALID_HANDLE_VALUE; }
    [[nodiscard]] HANDLE get() const noexcept { return value_; }

private:
    HANDLE value_;
};

Handle open_device(DWORD access) {
    return Handle(CreateFileW(GD_DRIVER_WIN32_PATH, access, 0, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr));
}

struct IoResult {
    bool ok;
    DWORD error;
    DWORD bytes;
};

IoResult ioctl(HANDLE device, DWORD code, void* in, DWORD in_bytes, void* out, DWORD out_bytes) {
    DWORD bytes = 0;
    const BOOL ok = DeviceIoControl(device, code, in, in_bytes, out, out_bytes, &bytes, nullptr);
    return {ok != FALSE, ok ? ERROR_SUCCESS : GetLastError(), bytes};
}

void expect_error(const IoResult& result, DWORD expected, const char* what) {
    check(!result.ok && result.error == expected, what, result.ok ? result.bytes : result.error);
}

gd_driver_echo_request echo_request(uint64_t nonce) {
    gd_driver_echo_request request{};
    request.header.size_bytes = sizeof(request);
    request.header.version_major = GD_DRIVER_VERSION_MAJOR;
    request.header.version_minor = GD_DRIVER_VERSION_MINOR;
    request.nonce = nonce;
    return request;
}

void positive_tests(HANDLE device) {
    gd_driver_info_response info{};
    IoResult r = ioctl(device, GD_IOCTL_QUERY_INFO, nullptr, 0, &info, sizeof(info));
    check(r.ok, "QUERY_INFO succeeds", r.error);
    check(r.bytes == sizeof(info), "QUERY_INFO returns exactly 16 bytes", r.bytes);
    check(info.header.size_bytes == sizeof(info), "QUERY_INFO header size");
    check(info.header.version_major == GD_DRIVER_VERSION_MAJOR, "QUERY_INFO major version");
    check((info.capabilities & (GD_DRIVER_CAP_QUERY_INFO | GD_DRIVER_CAP_ECHO)) ==
              (GD_DRIVER_CAP_QUERY_INFO | GD_DRIVER_CAP_ECHO),
          "QUERY_INFO capabilities", info.capabilities);

    unsigned char large[64] = {};
    r = ioctl(device, GD_IOCTL_QUERY_INFO, nullptr, 0, large, sizeof(large));
    check(r.ok && r.bytes == sizeof(info), "QUERY_INFO with large output returns 16 bytes", r.bytes);

    for (uint64_t nonce : {0ull, 0x0123456789ABCDEFull, 0xFFFFFFFFFFFFFFFFull}) {
        gd_driver_echo_request request = echo_request(nonce);
        gd_driver_echo_response response{};
        r = ioctl(device, GD_IOCTL_ECHO, &request, sizeof(request), &response, sizeof(response));
        check(r.ok, "ECHO succeeds", r.error);
        check(r.bytes == sizeof(response), "ECHO returns exactly 24 bytes", r.bytes);
        check(response.nonce == nonce, "ECHO returns the nonce");
        check(response.status == GD_DRIVER_ECHO_STATUS_OK, "ECHO status OK", response.status);
        check(response.reserved == 0, "ECHO reserved is zero", response.reserved);
    }

    // Same buffer for input and output, as METHOD_BUFFERED does internally.
    alignas(8) unsigned char shared[sizeof(gd_driver_echo_response)] = {};
    gd_driver_echo_request request = echo_request(0x55AA55AA55AA55AAull);
    std::memcpy(shared, &request, sizeof(request));
    r = ioctl(device, GD_IOCTL_ECHO, shared, sizeof(request), shared, sizeof(shared));
    gd_driver_echo_response shared_response{};
    std::memcpy(&shared_response, shared, sizeof(shared_response));
    check(r.ok && shared_response.nonce == 0x55AA55AA55AA55AAull, "ECHO with one shared buffer", r.error);
}

void negative_tests(HANDLE device) {
    gd_driver_info_response info{};
    gd_driver_echo_response response{};
    unsigned char byte = 0;

    expect_error(ioctl(device, kUnknownIoctl, nullptr, 0, &info, sizeof(info)), ERROR_INVALID_FUNCTION,
                 "unknown IOCTL is rejected");
    expect_error(ioctl(device, GD_IOCTL_QUERY_INFO, &byte, 1, &info, sizeof(info)),
                 ERROR_INVALID_PARAMETER, "QUERY_INFO with input payload is rejected");
    expect_error(ioctl(device, GD_IOCTL_QUERY_INFO, nullptr, 0, &info, sizeof(info) - 1),
                 ERROR_INSUFFICIENT_BUFFER, "QUERY_INFO with short output is rejected");
    expect_error(ioctl(device, GD_IOCTL_QUERY_INFO, nullptr, 0, nullptr, 0), ERROR_INSUFFICIENT_BUFFER,
                 "QUERY_INFO with no output is rejected");

    gd_driver_echo_request request = echo_request(1);
    expect_error(ioctl(device, GD_IOCTL_ECHO, &request, sizeof(request) - 1, &response, sizeof(response)),
                 ERROR_INVALID_PARAMETER, "ECHO with short input is rejected");
    expect_error(ioctl(device, GD_IOCTL_ECHO, nullptr, 0, &response, sizeof(response)),
                 ERROR_INVALID_PARAMETER, "ECHO with no input is rejected");
    expect_error(ioctl(device, GD_IOCTL_ECHO, &request, sizeof(request), &response, sizeof(response) - 1),
                 ERROR_INSUFFICIENT_BUFFER, "ECHO with short output is rejected");

    request.header.size_bytes = sizeof(gd_driver_header);
    expect_error(ioctl(device, GD_IOCTL_ECHO, &request, sizeof(request), &response, sizeof(response)),
                 ERROR_INVALID_PARAMETER, "ECHO with wrong size field is rejected");

    request = echo_request(1);
    request.header.version_major = GD_DRIVER_VERSION_MAJOR + 1;
    expect_error(ioctl(device, GD_IOCTL_ECHO, &request, sizeof(request), &response, sizeof(response)),
                 ERROR_REVISION_MISMATCH, "ECHO with wrong major version is rejected");
}

void access_tests() {
    // A handle without FILE_READ_DATA must not pass the IOCTL access check.
    Handle no_read = open_device(FILE_READ_ATTRIBUTES);
    check(no_read.valid(), "open with FILE_READ_ATTRIBUTES only", GetLastError());
    if (no_read.valid()) {
        gd_driver_info_response info{};
        expect_error(ioctl(no_read.get(), GD_IOCTL_QUERY_INFO, nullptr, 0, &info, sizeof(info)),
                     ERROR_ACCESS_DENIED, "QUERY_INFO without read access is denied");
    }
}

// Phase 4 client: one gd::probe_driver call = open, QUERY_INFO, ECHO, close.
void probe_check(gd::DriverState expected, const char* what) {
    const gd::DriverDiagnostics d = gd::probe_driver(++g_probe_nonce);
    bool ok = d.state == expected;
    if (ok && expected == gd::DriverState::connected) {
        ok = d.echo_ok && gd::is_compatible(d.info) && d.info.build_id != 0;
    }
    check(ok, what, d.last_error);
    if (!ok) std::fprintf(stderr, "      probe state: %s\n", gd::to_string(d.state));
}

int run_present(int cycles) {
    for (int i = 0; i < cycles; ++i) {
        {
            Handle device = open_device(GENERIC_READ);
            if (!device.valid()) {
                check(false, "open \\\\.\\GdDiag for read (driver loaded, elevated?)", GetLastError());
                return 0;
            }
            positive_tests(device.get());
            if (i == 0) {
                negative_tests(device.get());
                access_tests();
            }
        }
        probe_check(gd::DriverState::connected, "DeviceClient probe reports connected");
    }
    return 0;
}

void run_expect_open_error(DWORD expected, gd::DriverState expected_state, const char* what,
                           const char* probe_what) {
    {
        Handle device = open_device(GENERIC_READ);
        check(!device.valid() && GetLastError() == expected, what, device.valid() ? 0 : GetLastError());
    }
    probe_check(expected_state, probe_what);
}

// ------------------------------------------------------------ stress (Phase 9)

// One randomized request; returns true when the driver's answer matches the
// documented contract for that request.
bool stress_one(HANDLE device, std::uint64_t& rng) {
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    gd_driver_info_response info{};
    gd_driver_echo_response response{};
    unsigned char byte = 0;
    switch (rng % 8) {
    case 0: {
        const IoResult r = ioctl(device, GD_IOCTL_QUERY_INFO, nullptr, 0, &info, sizeof(info));
        return r.ok && r.bytes == sizeof(info) && info.header.version_major == GD_DRIVER_VERSION_MAJOR;
    }
    case 1: {
        gd_driver_echo_request request = echo_request(rng);
        const IoResult r = ioctl(device, GD_IOCTL_ECHO, &request, sizeof(request), &response, sizeof(response));
        return r.ok && r.bytes == sizeof(response) && response.nonce == rng && response.status == 0;
    }
    case 2: {
        gd_driver_echo_request request = echo_request(rng);
        request.header.version_major = GD_DRIVER_VERSION_MAJOR + 1;
        const IoResult r = ioctl(device, GD_IOCTL_ECHO, &request, sizeof(request), &response, sizeof(response));
        return !r.ok && r.error == ERROR_REVISION_MISMATCH;
    }
    case 3: {
        gd_driver_echo_request request = echo_request(rng);
        const DWORD length = static_cast<DWORD>(rng % sizeof(request));  // 0..15 bytes
        const IoResult r = ioctl(device, GD_IOCTL_ECHO, &request, length, &response, sizeof(response));
        return !r.ok && r.error == ERROR_INVALID_PARAMETER;
    }
    case 4: {
        const DWORD length = static_cast<DWORD>(rng % sizeof(info));  // 0..15 bytes
        const IoResult r = ioctl(device, GD_IOCTL_QUERY_INFO, nullptr, 0, &info, length);
        return !r.ok && r.error == ERROR_INSUFFICIENT_BUFFER;
    }
    case 5: {
        const IoResult r = ioctl(device, kUnknownIoctl, nullptr, 0, &info, sizeof(info));
        return !r.ok && r.error == ERROR_INVALID_FUNCTION;
    }
    case 6: {
        alignas(8) unsigned char shared[sizeof(gd_driver_echo_response)] = {};
        gd_driver_echo_request request = echo_request(rng);
        std::memcpy(shared, &request, sizeof(request));
        const IoResult r = ioctl(device, GD_IOCTL_ECHO, shared, sizeof(request), shared, sizeof(shared));
        gd_driver_echo_response out{};
        std::memcpy(&out, shared, sizeof(out));
        return r.ok && out.nonce == rng;
    }
    default: {
        const IoResult r = ioctl(device, GD_IOCTL_QUERY_INFO, &byte, 1, &info, sizeof(info));
        return !r.ok && r.error == ERROR_INVALID_PARAMETER;
    }
    }
}

// `threads` workers issue randomized valid and invalid requests for
// `seconds`, reopening their handle every 64 requests (open/close churn).
void run_stress(int seconds, int threads) {
    std::atomic<std::uint64_t> requests{0}, mismatches{0}, opens{0}, open_failures{0};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    std::vector<std::thread> workers;
    for (int t = 0; t < threads; ++t) {
        workers.emplace_back([&, t] {
            std::uint64_t rng = 0x9E3779B97F4A7C15ull * static_cast<std::uint64_t>(t + 1);
            while (std::chrono::steady_clock::now() < deadline) {
                Handle device = open_device(GENERIC_READ);
                ++opens;
                if (!device.valid()) {
                    ++open_failures;
                    Sleep(10);
                    continue;
                }
                for (int i = 0; i < 64; ++i) {
                    if (!stress_one(device.get(), rng)) {
                        if (mismatches.fetch_add(1) < 10) {
                            std::fprintf(stderr, "stress mismatch: thread %d op %llu\n", t,
                                         static_cast<unsigned long long>(rng % 8));
                        }
                    }
                    ++requests;
                }
            }
        });
    }
    for (std::thread& worker : workers) worker.join();

    std::printf("stress: %d threads, %d s, %llu requests (%.0f/s), %llu opens, %llu open failures, %llu mismatches\n",
                threads, seconds, static_cast<unsigned long long>(requests.load()),
                static_cast<double>(requests.load()) / seconds, static_cast<unsigned long long>(opens.load()),
                static_cast<unsigned long long>(open_failures.load()),
                static_cast<unsigned long long>(mismatches.load()));
    check(requests.load() > 0, "stress issued requests");
    check(open_failures.load() == 0, "stress: every open succeeded", static_cast<DWORD>(open_failures.load()));
    check(mismatches.load() == 0, "stress: every reply matched the contract", static_cast<DWORD>(mismatches.load()));
    probe_check(gd::DriverState::connected, "DeviceClient probe after stress reports connected");
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    int cycles = 1;
    int stress_seconds = 0;
    int stress_threads = 8;
    enum class Mode { present, absent, denied } mode = Mode::present;

    for (int i = 1; i < argc; ++i) {
        if (std::wcscmp(argv[i], L"--expect-absent") == 0) {
            mode = Mode::absent;
        } else if (std::wcscmp(argv[i], L"--expect-denied") == 0) {
            mode = Mode::denied;
        } else if (std::wcscmp(argv[i], L"--cycles") == 0 && i + 1 < argc) {
            cycles = static_cast<int>(std::wcstol(argv[++i], nullptr, 10));
            if (cycles < 1 || cycles > 100000) {
                std::fprintf(stderr, "--cycles must be 1..100000\n");
                return 2;
            }
        } else if (std::wcscmp(argv[i], L"--stress") == 0 && i + 1 < argc) {
            stress_seconds = static_cast<int>(std::wcstol(argv[++i], nullptr, 10));
            if (stress_seconds < 1 || stress_seconds > 86400) {
                std::fprintf(stderr, "--stress must be 1..86400 seconds\n");
                return 2;
            }
        } else if (std::wcscmp(argv[i], L"--threads") == 0 && i + 1 < argc) {
            stress_threads = static_cast<int>(std::wcstol(argv[++i], nullptr, 10));
            if (stress_threads < 1 || stress_threads > 64) {
                std::fprintf(stderr, "--threads must be 1..64\n");
                return 2;
            }
        } else {
            std::fprintf(stderr,
                         "usage: DriverSmoke [--cycles N] [--expect-absent | --expect-denied]\n"
                         "       DriverSmoke --stress SECONDS [--threads N]\n");
            return 2;
        }
    }

    switch (mode) {
    case Mode::present:
        if (stress_seconds > 0) {
            run_stress(stress_seconds, stress_threads);
        } else {
            run_present(cycles);
        }
        break;
    case Mode::absent:
        run_expect_open_error(ERROR_FILE_NOT_FOUND, gd::DriverState::absent,
                              "open fails with ERROR_FILE_NOT_FOUND when unloaded",
                              "DeviceClient probe reports absent");
        break;
    case Mode::denied:
        run_expect_open_error(ERROR_ACCESS_DENIED, gd::DriverState::access_denied,
                              "open fails with ERROR_ACCESS_DENIED for a standard user",
                              "DeviceClient probe reports access denied");
        break;
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "DriverSmoke: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("DriverSmoke: %d checks passed\n", g_checks);
    return 0;
}

#ifndef GD_COMMON_DEVICE_CLIENT_HPP
#define GD_COMMON_DEVICE_CLIENT_HPP

// Windows-only user-mode client for \\.\GdDiag. Handles are scoped (RAII); all
// calls return a Win32 error code (0 = success) and never throw.

#include <cstdint>

#include "device_status.hpp"
#include "gd_driver_protocol.h"

namespace gd {

// Owns a Win32 HANDLE (stored as void* so this header needs no <windows.h>).
class UniqueHandle {
public:
    UniqueHandle() noexcept = default;
    explicit UniqueHandle(void* handle) noexcept : handle_(handle) {}
    ~UniqueHandle() { reset(); }

    UniqueHandle(UniqueHandle&& other) noexcept : handle_(other.release()) {}
    UniqueHandle& operator=(UniqueHandle&& other) noexcept {
        if (this != &other) reset(other.release());
        return *this;
    }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    void reset(void* handle = invalid_value()) noexcept;
    [[nodiscard]] void* release() noexcept {
        void* handle = handle_;
        handle_ = invalid_value();
        return handle;
    }
    [[nodiscard]] void* get() const noexcept { return handle_; }
    [[nodiscard]] bool valid() const noexcept { return handle_ != invalid_value() && handle_ != nullptr; }

    [[nodiscard]] static void* invalid_value() noexcept;

private:
    void* handle_ = invalid_value();
};

class DeviceClient {
public:
    // Opens \\.\GdDiag for read access (required by both IOCTLs).
    [[nodiscard]] std::uint32_t open() noexcept;
    void close() noexcept { handle_.reset(); }
    [[nodiscard]] bool is_open() const noexcept { return handle_.valid(); }

    // `out` is written only on success. A reply that is not exactly the
    // response size is reported as ERROR_INVALID_DATA.
    [[nodiscard]] std::uint32_t query_info(gd_driver_info_response& out) const noexcept;
    [[nodiscard]] std::uint32_t echo(std::uint64_t nonce, gd_driver_echo_response& out) const noexcept;

private:
    UniqueHandle handle_;
};

// One complete probe: open, QUERY_INFO, compatibility check, ECHO (when the
// driver advertises it), close. The handle is never held between probes, so
// the driver can always be stopped while a viewer is running.
// probe_count is left at 0 for the caller to maintain.
[[nodiscard]] DriverDiagnostics probe_driver(std::uint64_t nonce);

}  // namespace gd

#endif

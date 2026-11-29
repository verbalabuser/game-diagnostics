#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winioctl.h>

// After <winioctl.h> so the GD_IOCTL_* codes are defined.
#include "device_client.hpp"

#include <chrono>

namespace gd {

namespace {

std::uint32_t call(void* handle, DWORD code, const void* input, DWORD input_bytes, void* output,
                   DWORD output_bytes) noexcept {
    if (handle == UniqueHandle::invalid_value() || handle == nullptr) return ERROR_INVALID_HANDLE;
    DWORD bytes = 0;
    if (!DeviceIoControl(static_cast<HANDLE>(handle), code, const_cast<void*>(input), input_bytes, output,
                         output_bytes, &bytes, nullptr)) {
        return GetLastError();
    }
    return bytes == output_bytes ? ERROR_SUCCESS : ERROR_INVALID_DATA;
}

}  // namespace

void* UniqueHandle::invalid_value() noexcept { return INVALID_HANDLE_VALUE; }

void UniqueHandle::reset(void* handle) noexcept {
    if (valid()) CloseHandle(static_cast<HANDLE>(handle_));
    handle_ = handle;
}

std::uint32_t DeviceClient::open() noexcept {
    close();
    HANDLE handle = CreateFileW(GD_DRIVER_WIN32_PATH, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return GetLastError();
    handle_.reset(handle);
    return ERROR_SUCCESS;
}

std::uint32_t DeviceClient::query_info(gd_driver_info_response& out) const noexcept {
    gd_driver_info_response response{};
    const std::uint32_t error =
        call(handle_.get(), GD_IOCTL_QUERY_INFO, nullptr, 0, &response, sizeof(response));
    if (error == ERROR_SUCCESS) out = response;
    return error;
}

std::uint32_t DeviceClient::echo(std::uint64_t nonce, gd_driver_echo_response& out) const noexcept {
    gd_driver_echo_request request{};
    request.header.size_bytes = sizeof(request);
    request.header.version_major = GD_DRIVER_VERSION_MAJOR;
    request.header.version_minor = GD_DRIVER_VERSION_MINOR;
    request.nonce = nonce;

    gd_driver_echo_response response{};
    const std::uint32_t error =
        call(handle_.get(), GD_IOCTL_ECHO, &request, sizeof(request), &response, sizeof(response));
    if (error == ERROR_SUCCESS) out = response;
    return error;
}

DriverDiagnostics probe_driver(std::uint64_t nonce) {
    DriverDiagnostics result;
    DeviceClient client;

    std::uint32_t error = client.open();
    if (error != ERROR_SUCCESS) {
        result.state = classify_open_error(error);
        result.last_error = error;
        return result;
    }

    error = client.query_info(result.info);
    if (error != ERROR_SUCCESS) {
        result.state = error == ERROR_REVISION_MISMATCH ? DriverState::incompatible : DriverState::error;
        result.last_error = error;
        return result;
    }
    if (!is_compatible(result.info)) {
        result.state = DriverState::incompatible;
        return result;
    }

    if ((result.info.capabilities & GD_DRIVER_CAP_ECHO) != 0) {
        gd_driver_echo_response response{};
        const auto start = std::chrono::steady_clock::now();
        error = client.echo(nonce, response);
        result.round_trip_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (error != ERROR_SUCCESS) {
            result.state = DriverState::error;
            result.last_error = error;
            return result;
        }
        if (response.nonce != nonce || response.status != GD_DRIVER_ECHO_STATUS_OK) {
            result.state = DriverState::error;
            result.last_error = ERROR_INVALID_DATA;
            return result;
        }
        result.echo_ok = true;
    }

    result.state = DriverState::connected;
    return result;
}

}  // namespace gd

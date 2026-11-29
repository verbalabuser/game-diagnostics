#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <sddl.h>

#include "telemetry_pipe.hpp"

#include <algorithm>

namespace gd::telemetry {

namespace {

constexpr DWORD kServerOutBuffer = 4 * GD_TELEMETRY_MAX_MESSAGE_BYTES;
constexpr DWORD kServerInBuffer = 4096;
constexpr DWORD kRejectLingerMs = 1000;

HANDLE as_handle(void* handle) noexcept { return static_cast<HANDLE>(handle); }

IoStatus classify(DWORD error) noexcept {
    switch (error) {
    case ERROR_BROKEN_PIPE:
    case ERROR_PIPE_NOT_CONNECTED:
    case ERROR_NO_DATA:
        return IoStatus::closed;
    case ERROR_MORE_DATA:
        return IoStatus::too_large;
    default:
        return IoStatus::failed;
    }
}

// Completes an overlapped call that `started` (its return value). On stop or
// timeout the I/O is cancelled and waited for, so `overlapped` and the buffer
// are never touched by the system after this returns.
IoResult finish_io(HANDLE file, OVERLAPPED& overlapped, BOOL started, HANDLE stop, DWORD timeout_ms,
                   DWORD& bytes) noexcept {
    bytes = 0;
    if (!started) {
        const DWORD error = GetLastError();
        if (error != ERROR_IO_PENDING) return {classify(error), error};

        HANDLE waits[2] = {overlapped.hEvent, stop};
        const DWORD count = stop != nullptr ? 2 : 1;
        const DWORD wait = WaitForMultipleObjects(count, waits, FALSE, timeout_ms);
        if (wait != WAIT_OBJECT_0) {
            CancelIoEx(file, &overlapped);
            GetOverlappedResult(file, &overlapped, &bytes, TRUE);
            if (wait == WAIT_OBJECT_0 + 1) return {IoStatus::stopped, 0};
            if (wait == WAIT_TIMEOUT) return {IoStatus::timed_out, 0};
            return {IoStatus::failed, GetLastError()};
        }
    }
    if (!GetOverlappedResult(file, &overlapped, &bytes, FALSE)) {
        const DWORD error = GetLastError();
        return {classify(error), error};
    }
    return {IoStatus::ok, 0};
}

IoResult write_all(HANDLE pipe, HANDLE event, std::span<const std::uint8_t> message, HANDLE stop,
                   DWORD timeout_ms) noexcept {
    OVERLAPPED overlapped{};
    overlapped.hEvent = event;
    DWORD bytes = 0;
    const BOOL started =
        WriteFile(pipe, message.data(), static_cast<DWORD>(message.size()), nullptr, &overlapped);
    IoResult result = finish_io(pipe, overlapped, started, stop, timeout_ms, bytes);
    if (result.status == IoStatus::ok && bytes != message.size()) result = {IoStatus::failed, ERROR_WRITE_FAULT};
    return result;
}

IoResult read_one(HANDLE pipe, HANDLE event, std::vector<std::uint8_t>& buffer, HANDLE stop, DWORD timeout_ms,
                  std::span<const std::uint8_t>& message) noexcept {
    OVERLAPPED overlapped{};
    overlapped.hEvent = event;
    DWORD bytes = 0;
    const BOOL started = ReadFile(pipe, buffer.data(), static_cast<DWORD>(buffer.size()), nullptr, &overlapped);
    const IoResult result = finish_io(pipe, overlapped, started, stop, timeout_ms, bytes);
    message = result.status == IoStatus::ok ? std::span<const std::uint8_t>(buffer.data(), bytes)
                                            : std::span<const std::uint8_t>();
    return result;
}

// SDDL granting generic-all to SYSTEM and the current user only.
class PipeSecurity {
public:
    PipeSecurity() = default;
    PipeSecurity(const PipeSecurity&) = delete;
    PipeSecurity& operator=(const PipeSecurity&) = delete;
    ~PipeSecurity() {
        if (descriptor_ != nullptr) LocalFree(descriptor_);
    }

    DWORD build() noexcept {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return GetLastError();
        UniqueHandle token_owner(token);

        DWORD size = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &size);
        std::vector<std::uint8_t> buffer(size);
        if (size == 0 || !GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) return GetLastError();
        const auto* user = reinterpret_cast<const TOKEN_USER*>(buffer.data());

        LPWSTR sid_text = nullptr;
        if (!ConvertSidToStringSidW(user->User.Sid, &sid_text)) return GetLastError();
        const std::wstring sddl = std::wstring(L"D:P(A;;GA;;;SY)(A;;GA;;;") + sid_text + L")";
        LocalFree(sid_text);

        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor_,
                                                                  nullptr)) {
            return GetLastError();
        }
        attributes_.nLength = sizeof(attributes_);
        attributes_.lpSecurityDescriptor = descriptor_;
        attributes_.bInheritHandle = FALSE;
        return ERROR_SUCCESS;
    }

    SECURITY_ATTRIBUTES* attributes() noexcept { return &attributes_; }

private:
    PSECURITY_DESCRIPTOR descriptor_ = nullptr;
    SECURITY_ATTRIBUTES attributes_{};
};

}  // namespace

const char* to_string(IoStatus status) noexcept {
    switch (status) {
    case IoStatus::ok: return "ok";
    case IoStatus::stopped: return "stopped";
    case IoStatus::timed_out: return "timed out";
    case IoStatus::closed: return "closed by peer";
    case IoStatus::too_large: return "message too large";
    case IoStatus::failed: return "I/O failed";
    }
    return "unknown";
}

// ---------------------------------------------------------------- server

std::uint32_t PipeServer::create(const std::wstring& path) {
    PipeSecurity security;
    if (const DWORD error = security.build(); error != ERROR_SUCCESS) return error;

    HANDLE pipe = CreateNamedPipeW(
        path.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, kServerOutBuffer,
        kServerInBuffer, 0, security.attributes());
    if (pipe == INVALID_HANDLE_VALUE) return GetLastError();
    pipe_.reset(pipe);

    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (event == nullptr) {
        const DWORD error = GetLastError();
        pipe_.reset();
        return error;
    }
    event_.reset(event);
    buffer_.assign(kServerInBuffer, 0);
    return ERROR_SUCCESS;
}

PipeServer::Accepted PipeServer::accept(void* stop_event, std::uint32_t entity_count,
                                        std::uint32_t handshake_timeout_ms) {
    Accepted result;
    HANDLE pipe = as_handle(pipe_.get());
    HANDLE stop = as_handle(stop_event);

    OVERLAPPED overlapped{};
    overlapped.hEvent = as_handle(event_.get());
    DWORD bytes = 0;
    if (!ConnectNamedPipe(pipe, &overlapped)) {
        const DWORD error = GetLastError();
        if (error == ERROR_NO_DATA) {  // client connected and already left
            disconnect();
            return {IoStatus::closed, GD_TELEMETRY_HELLO_BAD_REQUEST, 0, "client closed before handshake", error};
        }
        if (error != ERROR_PIPE_CONNECTED) {
            SetLastError(error);
            const IoResult wait = finish_io(pipe, overlapped, FALSE, stop, INFINITE, bytes);
            if (wait.status != IoStatus::ok) {
                return {wait.status, GD_TELEMETRY_HELLO_BAD_REQUEST, 0, to_string(wait.status), wait.error};
            }
        }
    }

    std::span<const std::uint8_t> message;
    const IoResult read = read_one(pipe, as_handle(event_.get()), buffer_, stop, handshake_timeout_ms, message);
    if (read.status != IoStatus::ok) {
        disconnect();
        if (read.status == IoStatus::stopped) return {IoStatus::stopped, GD_TELEMETRY_HELLO_BAD_REQUEST, 0, "", 0};
        return {IoStatus::ok, GD_TELEMETRY_HELLO_BAD_REQUEST, 0,
                std::string("handshake read: ") + to_string(read.status), read.error};
    }

    gd_telemetry_header header{};
    Hello hello;
    const DecodeError decoded = decode_hello(message, GD_TELEMETRY_HELLO, header, hello);

    Hello reply;
    reply.max_entities = 0;
    if (decoded == DecodeError::version_mismatch) {
        reply.status = GD_TELEMETRY_HELLO_VERSION_MISMATCH;
        result.detail = "client protocol " + std::to_string(header.version_major) + "." +
                        std::to_string(header.version_minor);
    } else if (decoded != DecodeError::ok) {
        reply.status = GD_TELEMETRY_HELLO_BAD_REQUEST;
        result.detail = std::string("bad HELLO: ") + to_string(decoded);
    } else if (hello.max_entities == 0 || hello.max_entities > GD_TELEMETRY_MAX_ENTITIES) {
        reply.status = GD_TELEMETRY_HELLO_BAD_REQUEST;
        result.detail = "bad HELLO: max_entities " + std::to_string(hello.max_entities);
    } else if (hello.max_entities < entity_count) {
        reply.status = GD_TELEMETRY_HELLO_CAPACITY;
        result.detail = "client accepts " + std::to_string(hello.max_entities) + " entities, simulation has " +
                        std::to_string(entity_count);
    } else {
        reply.status = GD_TELEMETRY_HELLO_OK;
        reply.max_entities = hello.max_entities;
    }

    std::vector<std::uint8_t> ack;
    encode_hello(GD_TELEMETRY_HELLO_ACK, 0, reply, ack);
    const IoResult written = write_all(pipe, as_handle(event_.get()), ack, stop, handshake_timeout_ms);
    if (written.status != IoStatus::ok) {
        disconnect();
        return {written.status == IoStatus::stopped ? IoStatus::stopped : IoStatus::ok,
                GD_TELEMETRY_HELLO_BAD_REQUEST, 0, std::string("handshake write: ") + to_string(written.status),
                written.error};
    }

    result.hello_status = reply.status;
    if (reply.status != GD_TELEMETRY_HELLO_OK) {
        // DisconnectNamedPipe discards unread data, so let the client read
        // the ACK and close its end first (bounded wait).
        std::span<const std::uint8_t> ignored;
        (void)read_one(pipe, as_handle(event_.get()), buffer_, stop, kRejectLingerMs, ignored);
        disconnect();
        return result;
    }
    result.max_entities = reply.max_entities;
    return result;
}

IoResult PipeServer::send(std::span<const std::uint8_t> message, void* stop_event, std::uint32_t timeout_ms) {
    return write_all(as_handle(pipe_.get()), as_handle(event_.get()), message, as_handle(stop_event), timeout_ms);
}

void PipeServer::disconnect() noexcept {
    if (pipe_.valid()) DisconnectNamedPipe(as_handle(pipe_.get()));
}

// ---------------------------------------------------------------- client

PipeClient::Connected PipeClient::connect(const std::wstring& path, void* stop_event, std::uint32_t max_entities,
                                          std::uint32_t timeout_ms, std::uint16_t version_major) {
    close();
    Connected result;
    HANDLE stop = as_handle(stop_event);

    // The single server instance is briefly busy between clients; wait for
    // it (bounded by timeout_ms and the stop event) before reporting busy.
    const ULONGLONG deadline = GetTickCount64() + timeout_ms;
    HANDLE pipe = INVALID_HANDLE_VALUE;
    for (;;) {
        pipe = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) break;
        const DWORD error = GetLastError();
        const ULONGLONG now = GetTickCount64();
        if (error != ERROR_PIPE_BUSY || now >= deadline ||
            (stop != nullptr && WaitForSingleObject(stop, 0) == WAIT_OBJECT_0)) {
            result.status = IoStatus::failed;
            result.error = error;
            return result;
        }
        WaitNamedPipeW(path.c_str(), static_cast<DWORD>(std::min<ULONGLONG>(deadline - now, 100)));
    }
    pipe_.reset(pipe);

    DWORD mode = PIPE_READMODE_MESSAGE;
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr) || event == nullptr) {
        result.status = IoStatus::failed;
        result.error = GetLastError();
        if (event != nullptr) CloseHandle(event);
        close();
        return result;
    }
    event_.reset(event);
    buffer_.assign(GD_TELEMETRY_MAX_MESSAGE_BYTES, 0);

    Hello hello;
    hello.max_entities = max_entities;
    std::vector<std::uint8_t> request;
    encode_hello(GD_TELEMETRY_HELLO, 0, hello, request, version_major);
    IoResult io = write_all(pipe, event, request, stop, timeout_ms);
    std::span<const std::uint8_t> message;
    if (io.status == IoStatus::ok) io = read_one(pipe, event, buffer_, stop, timeout_ms, message);
    if (io.status != IoStatus::ok) {
        result.status = io.status;
        result.error = io.error;
        close();
        return result;
    }

    gd_telemetry_header header{};
    Hello ack;
    result.decode = decode_hello(message, GD_TELEMETRY_HELLO_ACK, header, ack);
    result.server_major = header.version_major;
    result.server_minor = header.version_minor;
    if (result.decode == DecodeError::ok) {
        result.hello_status = ack.status;
        result.max_entities = ack.max_entities;
        if (ack.status == GD_TELEMETRY_HELLO_OK &&
            (ack.max_entities == 0 || ack.max_entities > std::min(max_entities, GD_TELEMETRY_MAX_ENTITIES))) {
            result.decode = DecodeError::bad_value;  // server must not raise the limit we asked for
        }
    }
    if (!result.ready()) close();
    return result;
}

IoResult PipeClient::read_message(void* stop_event, std::uint32_t timeout_ms, std::span<const std::uint8_t>& message) {
    if (!pipe_.valid()) return {IoStatus::closed, ERROR_INVALID_HANDLE};
    return read_one(as_handle(pipe_.get()), as_handle(event_.get()), buffer_, as_handle(stop_event), timeout_ms,
                    message);
}

void PipeClient::close() noexcept {
    pipe_.reset();
    event_.reset();
}

}  // namespace gd::telemetry

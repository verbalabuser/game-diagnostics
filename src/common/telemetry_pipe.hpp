#ifndef GD_COMMON_TELEMETRY_PIPE_HPP
#define GD_COMMON_TELEMETRY_PIPE_HPP

// Windows-only named-pipe transport for telemetry. Message mode, one message
// per pipe message, every operation bounded by a timeout and a stop event
// (a manual-reset Win32 event passed as void*). No exceptions.
//
// Server: single instance (FILE_FLAG_FIRST_PIPE_INSTANCE, max 1), DACL for
// SYSTEM and the current user only, PIPE_REJECT_REMOTE_CLIENTS.
// Client: SECURITY_IDENTIFICATION so the server cannot impersonate it.

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "device_client.hpp"  // UniqueHandle
#include "telemetry_codec.hpp"

namespace gd::telemetry {

enum class IoStatus { ok, stopped, timed_out, closed, too_large, failed };
[[nodiscard]] const char* to_string(IoStatus status) noexcept;

struct IoResult {
    IoStatus status = IoStatus::ok;
    std::uint32_t error = 0;  // Win32 error for failed
};

class PipeServer {
public:
    struct Accepted {
        IoStatus status = IoStatus::ok;   // ok: a client completed or failed the handshake
        std::uint32_t hello_status = GD_TELEMETRY_HELLO_OK;  // OK: ready for snapshots
        std::uint32_t max_entities = 0;   // negotiated, valid when hello_status is OK
        std::string detail;               // why a client was rejected
        std::uint32_t error = 0;
    };

    // Creates the only instance. ERROR_ACCESS_DENIED if the name already exists.
    [[nodiscard]] std::uint32_t create(const std::wstring& path);

    // Waits for one client and runs HELLO / HELLO_ACK. A rejected client is
    // sent an ACK with the reason, given time to read it, and disconnected;
    // the server is then ready to accept again.
    [[nodiscard]] Accepted accept(void* stop_event, std::uint32_t entity_count,
                                  std::uint32_t handshake_timeout_ms = 2000);

    [[nodiscard]] IoResult send(std::span<const std::uint8_t> message, void* stop_event, std::uint32_t timeout_ms);
    void disconnect() noexcept;

private:
    UniqueHandle pipe_;
    UniqueHandle event_;
    std::vector<std::uint8_t> buffer_;
};

class PipeClient {
public:
    struct Connected {
        IoStatus status = IoStatus::ok;      // ok: an ACK was received and decoded
        std::uint32_t error = 0;             // Win32 error when opening or I/O failed
        DecodeError decode = DecodeError::ok;
        std::uint32_t hello_status = GD_TELEMETRY_HELLO_OK;
        std::uint16_t server_major = 0;
        std::uint16_t server_minor = 0;
        std::uint32_t max_entities = 0;
        [[nodiscard]] bool ready() const noexcept {
            return status == IoStatus::ok && decode == DecodeError::ok && hello_status == GD_TELEMETRY_HELLO_OK;
        }
    };

    // Opens the pipe, sends HELLO, and waits for HELLO_ACK. On anything but
    // ready() the pipe is closed again. `version_major` exists for tests.
    [[nodiscard]] Connected connect(const std::wstring& path, void* stop_event, std::uint32_t max_entities,
                                    std::uint32_t timeout_ms = 2000,
                                    std::uint16_t version_major = GD_TELEMETRY_VERSION_MAJOR);

    // Reads one whole message; `message` views an internal buffer valid until
    // the next call. Messages above GD_TELEMETRY_MAX_MESSAGE_BYTES: too_large.
    [[nodiscard]] IoResult read_message(void* stop_event, std::uint32_t timeout_ms,
                                        std::span<const std::uint8_t>& message);

    void close() noexcept;
    [[nodiscard]] bool is_open() const noexcept { return pipe_.valid(); }

private:
    UniqueHandle pipe_;
    UniqueHandle event_;
    std::vector<std::uint8_t> buffer_;
};

}  // namespace gd::telemetry

#endif

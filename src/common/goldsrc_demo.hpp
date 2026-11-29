#ifndef GD_COMMON_GOLDSRC_DEMO_HPP
#define GD_COMMON_GOLDSRC_DEMO_HPP

#include <cstdint>
#include <istream>
#include <string>
#include <vector>

namespace gd::goldsrc {

// GoldSrc's fixed-size demo header and directory entry formats. This reader
// inspects metadata only; it never interprets frame or network-message data.
struct DemoTrack {
    std::uint32_t type = 0;
    std::string description;
    std::uint32_t flags = 0;
    std::int32_t cd_track = 0;
    float duration_seconds = 0.0f;
    std::uint32_t frame_count = 0;
    std::uint32_t frame_offset = 0;
    std::uint32_t byte_length = 0;
};

struct DemoInfo {
    std::uint32_t demo_protocol = 0;
    std::uint32_t network_protocol = 0;
    std::string map_name;
    std::string game_directory;
    std::uint32_t map_checksum = 0;
    std::vector<DemoTrack> tracks;
};

enum class DemoError {
    ok,
    io_error,
    truncated,
    bad_magic,
    unsupported_protocol,
    bad_header,
    other_game,
    incomplete,
    bad_directory,
    bad_track,
};

[[nodiscard]] const char* to_string(DemoError error) noexcept;

// Reads at most 544 bytes for the header and 4 + 1024*92 bytes for the
// directory. Requires a seekable input stream. `out` changes only on success.
[[nodiscard]] DemoError read_demo_metadata(std::istream& input, DemoInfo& out);

}  // namespace gd::goldsrc

#endif

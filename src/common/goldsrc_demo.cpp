#include "goldsrc_demo.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ios>
#include <utility>

namespace gd::goldsrc {
namespace {

constexpr std::size_t kHeaderBytes = 544;
constexpr std::size_t kEntryBytes = 92;
constexpr std::uint32_t kMaxEntries = 1024;

std::uint32_t read_u32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

bool read_text(const std::uint8_t* p, std::size_t bytes, std::string& out, bool required) {
    const auto* end = std::find(p, p + bytes, std::uint8_t{0});
    if (end == p + bytes || (required && end == p)) return false;
    for (const auto* it = p; it != end; ++it) {
        if (*it < 0x20 || *it > 0x7e) return false;
    }
    out.assign(reinterpret_cast<const char*>(p), static_cast<std::size_t>(end - p));
    return true;
}

bool read_exact(std::istream& input, std::uint8_t* bytes, std::size_t size) {
    return static_cast<bool>(input.read(reinterpret_cast<char*>(bytes), static_cast<std::streamsize>(size)));
}

bool is_cstrike(const std::string& name) noexcept {
    constexpr char expected[] = "cstrike";
    if (name.size() != sizeof(expected) - 1) return false;
    for (std::size_t i = 0; i < name.size(); ++i) {
        char c = name[i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (c != expected[i]) return false;
    }
    return true;
}

}  // namespace

const char* to_string(DemoError error) noexcept {
    switch (error) {
    case DemoError::ok: return "ok";
    case DemoError::io_error: return "cannot read demo file";
    case DemoError::truncated: return "truncated demo header or directory";
    case DemoError::bad_magic: return "not a GoldSrc demo";
    case DemoError::unsupported_protocol: return "unsupported GoldSrc demo protocol";
    case DemoError::bad_header: return "invalid demo header";
    case DemoError::other_game: return "demo is not Counter-Strike 1.6";
    case DemoError::incomplete: return "demo has no completed directory";
    case DemoError::bad_directory: return "invalid demo directory";
    case DemoError::bad_track: return "invalid demo track";
    }
    return "unknown demo error";
}

DemoError read_demo_metadata(std::istream& input, DemoInfo& out) {
    input.clear();
    input.seekg(0, std::ios::end);
    const std::streampos end = input.tellg();
    if (end < std::streampos{0}) return DemoError::io_error;
    const auto file_bytes = static_cast<std::uint64_t>(static_cast<std::streamoff>(end));
    if (file_bytes < kHeaderBytes) return DemoError::truncated;

    input.seekg(0, std::ios::beg);
    std::array<std::uint8_t, kHeaderBytes> header{};
    if (!read_exact(input, header.data(), header.size())) return DemoError::io_error;
    constexpr std::array<std::uint8_t, 8> magic{'H', 'L', 'D', 'E', 'M', 'O', 0, 0};
    if (!std::equal(magic.begin(), magic.end(), header.begin())) return DemoError::bad_magic;

    DemoInfo candidate;
    candidate.demo_protocol = read_u32(header.data() + 8);
    candidate.network_protocol = read_u32(header.data() + 12);
    if (candidate.demo_protocol != 5) return DemoError::unsupported_protocol;
    if (candidate.network_protocol == 0 ||
        !read_text(header.data() + 16, 260, candidate.map_name, true) ||
        !read_text(header.data() + 276, 260, candidate.game_directory, true)) {
        return DemoError::bad_header;
    }
    if (!is_cstrike(candidate.game_directory)) return DemoError::other_game;
    candidate.map_checksum = read_u32(header.data() + 536);
    const std::uint32_t directory_offset = read_u32(header.data() + 540);
    if (directory_offset == 0) return DemoError::incomplete;
    if (directory_offset < kHeaderBytes || directory_offset > file_bytes ||
        file_bytes - directory_offset < 4) {
        return DemoError::bad_directory;
    }

    input.seekg(static_cast<std::streamoff>(directory_offset), std::ios::beg);
    std::array<std::uint8_t, 4> count_bytes{};
    if (!read_exact(input, count_bytes.data(), count_bytes.size())) return DemoError::truncated;
    const std::uint32_t count = read_u32(count_bytes.data());
    if (count == 0 || count > kMaxEntries ||
        count > (file_bytes - directory_offset - 4) / kEntryBytes) {
        return DemoError::bad_directory;
    }

    candidate.tracks.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::array<std::uint8_t, kEntryBytes> bytes{};
        if (!read_exact(input, bytes.data(), bytes.size())) return DemoError::truncated;
        DemoTrack track;
        track.type = read_u32(bytes.data());
        if (!read_text(bytes.data() + 4, 64, track.description, false)) return DemoError::bad_track;
        track.flags = read_u32(bytes.data() + 68);
        track.cd_track = std::bit_cast<std::int32_t>(read_u32(bytes.data() + 72));
        track.duration_seconds = std::bit_cast<float>(read_u32(bytes.data() + 76));
        track.frame_count = read_u32(bytes.data() + 80);
        track.frame_offset = read_u32(bytes.data() + 84);
        track.byte_length = read_u32(bytes.data() + 88);
        if (!std::isfinite(track.duration_seconds) || track.duration_seconds < 0.0f ||
            track.frame_offset < kHeaderBytes || track.frame_offset > directory_offset ||
            track.byte_length > directory_offset - track.frame_offset) {
            return DemoError::bad_track;
        }
        candidate.tracks.push_back(std::move(track));
    }

    out = std::move(candidate);
    return DemoError::ok;
}

}  // namespace gd::goldsrc

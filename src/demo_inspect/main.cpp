#include <filesystem>
#include <fstream>
#include <iostream>

#include "goldsrc_demo.hpp"

namespace {

int run(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        std::cerr << "Cannot open demo file.\n";
        return 2;
    }
    gd::goldsrc::DemoInfo info;
    const auto error = gd::goldsrc::read_demo_metadata(input, info);
    if (error != gd::goldsrc::DemoError::ok) {
        std::cerr << gd::goldsrc::to_string(error) << '\n';
        return 3;
    }
    std::cout << "Counter-Strike 1.6 demo\n"
              << "Map: " << info.map_name << '\n'
              << "Demo protocol: " << info.demo_protocol << '\n'
              << "Network protocol: " << info.network_protocol << '\n'
              << "Map checksum: " << info.map_checksum << '\n'
              << "Tracks: " << info.tracks.size() << '\n';
    for (const auto& track : info.tracks) {
        std::cout << "  " << track.description << ": " << track.duration_seconds
                  << " s, " << track.frame_count << " frames\n";
    }
    return 0;
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) {
#else
int main(int argc, char* argv[]) {
#endif
    if (argc != 2) {
        std::cerr << "Usage: Cs16DemoInspect <recorded-demo.dem>\n";
        return 64;
    }
    return run(argv[1]);
}

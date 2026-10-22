// madoverse-make-sounds DIR: writes the synthesized starter sound library (SPEC 5.9, docs/madoverse/
// import-studio.md): seamless beds (sea, lake, stream, waterfall, wind, leaves, rain, town, fire)
// and point sounds (gulls, songbirds, a bell, waves on rocks) as 48 kHz WAV with library.json.
// Deterministic: the same files every run. Nothing is downloaded.
#include "madoverse/sound_library.hpp"

#include <iostream>
#include <string>

int main(int argc, char** argv) {
    // An option such as --help is never taken as the directory to write into.
    if (argc != 2 || argv[1][0] == '-') {
        std::cerr << "usage: madoverse-make-sounds DIR\n";
        return argc == 2 && (std::string(argv[1]) == "--help" || std::string(argv[1]) == "-h") ? 0 : 2;
    }
    try {
        madoverse::writeSynthesizedLibrary(argv[1]);
        std::cout << "sound library written to " << argv[1] << "\n";
    } catch (const std::exception& e) {
        std::cerr << "madoverse-make-sounds: " << e.what() << "\n";
        return 1;
    }
    return 0;
}

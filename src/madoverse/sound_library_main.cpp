// madoverse-make-sounds DIR: writes the synthesized starter sound library (SPEC 5.9, docs/madoverse/
// import-studio.md): seamless beds (sea, lake, stream, waterfall, wind, leaves, rain, town, fire)
// and point sounds (gulls, songbirds, a bell, waves on rocks) as 48 kHz WAV with library.json.
// Deterministic: the same files every run. Nothing is downloaded.
#include "madoverse/sound_library.hpp"

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: madoverse-make-sounds DIR\n";
        return 2;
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

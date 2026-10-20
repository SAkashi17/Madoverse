// Writes the synthetic media used by the integration checks (no ffmpeg command needed):
//   DIR/clip.mkv   2 s, 24 fps, B-frames, frame code / orientation marker / colour patches
//   DIR/short.mkv  1 s, 24 fps
//   DIR/tone.wav   2 s, 440 Hz stereo
#include "media_fixture.hpp"

#include <filesystem>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: madoverse-make-media DIR\n";
        return 1;
    }
    try {
        const std::filesystem::path dir = argv[1];
        std::filesystem::create_directories(dir);
        madoverse::fixture::VideoSpec clip;
        clip.path = (dir / "clip.mkv").string();
        clip.frames = 48;
        madoverse::fixture::writeVideo(clip);
        madoverse::fixture::VideoSpec shortClip;
        shortClip.path = (dir / "short.mkv").string();
        shortClip.frames = 24;
        madoverse::fixture::writeVideo(shortClip);
        madoverse::fixture::AudioSpec tone;
        tone.path = (dir / "tone.wav").string();
        tone.seconds = 2;
        madoverse::fixture::writeAudio(tone);
    } catch (const std::exception& e) {
        std::cerr << "madoverse-make-media: " << e.what() << "\n";
        return 1;
    }
    return 0;
}

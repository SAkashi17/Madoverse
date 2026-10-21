#pragma once

// The ambient sound library (SPEC 5.9 "素材の入手"): tagged sounds with their licence, which the
// import picks by scene element and copies into the pack. Phase 1 ships a starter library that
// madoverse-make-sounds synthesizes deterministically (no recordings, no download; CC0); the user
// can add licensed recordings to library.json, and recordings are preferred over synthesized ones.
#include <cstdint>
#include <string>
#include <vector>

namespace madoverse {

struct SoundLibraryEntry {
    std::string id, kind;             // kind: bed (a seamless loop) | point (one call or event)
    std::string file;                 // relative to the library directory (WAV, FLAC, ... anything FFmpeg reads)
    std::vector<std::string> tags;
    std::string origin;               // synthesized | recorded
    std::string license, author, source, sha256;
    double durationS = 0;
};

struct SoundLibrary {
    std::string directory;
    std::vector<SoundLibraryEntry> entries;
    // Entries of a kind carrying a tag, recordings first, then by id.
    std::vector<const SoundLibraryEntry*> find(const std::string& tag, const std::string& kind) const;
    std::string path(const SoundLibraryEntry& e) const;
};

// Reads DIR/library.json; every file must exist and match its sha256.
SoundLibrary loadSoundLibrary(const std::string& directory);

// Writes the synthesized starter library to DIR (WAV, 48 kHz, 16 bit) with its library.json. The
// same files every time (the synthesis depends on fixed seeds only).
void writeSynthesizedLibrary(const std::string& directory);

// 16-bit PCM WAV; samples interleaved, -1..1 (clipped).
void writeWav(const std::string& path, const std::vector<float>& samples, int channels, int sampleRate);

} // namespace madoverse

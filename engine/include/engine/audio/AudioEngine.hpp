#pragma once
#include <filesystem>
#include <memory>

namespace eng {

// Thin wrapper over miniaudio's high-level ma_engine (mixing, spatialization, streaming).
// miniaudio types never leak out of this header.
class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();
    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    void playOneShot(const std::filesystem::path& file);
    void setMasterVolume(float volume);
    void setListener(float x, float y, float z, float fx, float fy, float fz);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace eng

#pragma once
#include <filesystem>
#include <memory>
#include <span>

#include <raylib.h>

namespace eng {

// Thin wrapper over miniaudio's high-level ma_engine (mixing, spatialization, streaming).
// miniaudio types never leak out of this header.
class AudioEngine {
public:
    static constexpr int kMaxListeners = 4; // one per split-screen view

    AudioEngine();
    ~AudioEngine();
    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    /// Not positioned: music, UI, anything that should sound the same for everyone.
    void playOneShot(const std::filesystem::path& file);
    /// From a point in the world: louder and panned for whoever is nearest (each sound is heard
    /// through the closest listener).
    void playAt(const std::filesystem::path& file, Vector3 position);
    void setMasterVolume(float volume);
    /// Where the game is heard from: one camera per view (split screen: up to kMaxListeners).
    /// Call once per frame; also frees positioned sounds that have finished.
    void setListeners(std::span<const Camera3D> cameras);
    void setListener(float x, float y, float z, float fx, float fy, float fz);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace eng

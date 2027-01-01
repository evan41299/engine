#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>

#include <raylib.h>

namespace eng {

/// A playing sound: 0 is none. Stale ids (the sound ended, its voice was reused) are ignored safely.
using SoundId = uint32_t;

struct SoundParams {
    float volume = 1.0f;
    float pitch = 1.0f; // playback rate: 2 = an octave up (and twice as fast)
    float pan = 0.0f;   // -1 left .. 1 right (2D sounds)
    bool loop = false;  // loops play until stop()
    std::optional<Vector3> at; // positioned: heard from here by the nearest listener
};

/// Mixing, 3D sound and streaming over miniaudio (its types never leak out of this header).
/// Clips: WAV, OGG Vorbis, MP3, FLAC, QOA. One-shot clips are decoded once and kept in memory;
/// music streams from disk. Everything but setListeners()/update is cheap to call any time.
class AudioEngine {
public:
    static constexpr int kMaxListeners = 4; // one per split-screen view
    static constexpr int kMaxVoices = 256;  // sounds playing at once; play() returns 0 past this

    enum class Output : uint8_t {
        Device,  // the default sound card
        Offline, // no device: render() pulls the mix (tests, baking audio to a file)
    };

    explicit AudioEngine(Output output = Output::Device);
    ~AudioEngine();
    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    /// False when no device could be opened (the null backend, or no sound card): calls do nothing.
    [[nodiscard]] bool active() const noexcept;

    SoundId play(const std::filesystem::path& file, const SoundParams& params = {});
    void stop(SoundId id, float fadeSeconds = 0.0f);
    void stopAll(float fadeSeconds = 0.0f);
    [[nodiscard]] bool playing(SoundId id) const;
    void setVolume(SoundId id, float volume);
    void setPitch(SoundId id, float pitch);
    void setPan(SoundId id, float pan);
    void setPosition(SoundId id, Vector3 position);

    /// Background music: one track, streamed, looping. A new track crossfades over fadeSeconds.
    void playMusic(const std::filesystem::path& file, float fadeSeconds = 1.0f);
    void stopMusic(float fadeSeconds = 1.0f);

    /// Decodes a clip now so its first play() doesn't hitch.
    void preload(const std::filesystem::path& file);
    void setMasterVolume(float volume);

    /// Where the game is heard from: one camera per view (split screen: up to kMaxListeners).
    /// Call once per frame; also frees voices that have finished.
    void setListeners(std::span<const Camera3D> cameras);

    /// Output::Offline only: mixes the next out.size()/2 stereo frames at kOfflineRate.
    void render(std::span<float> out);
    static constexpr uint32_t kOfflineRate = 48000;

    // Kept for old callers: play(file) / play(file, params with .at).
    void playOneShot(const std::filesystem::path& file) { play(file); }
    void playAt(const std::filesystem::path& file, Vector3 position) {
        SoundParams p;
        p.at = position;
        play(file, p);
    }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace eng

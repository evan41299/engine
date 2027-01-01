// Silent backend used when ENGINE_AUDIO=OFF: same API, no device, no miniaudio dependency.
#include "engine/audio/AudioEngine.hpp"

#include <algorithm>

namespace eng {

struct AudioEngine::Impl {};

AudioEngine::AudioEngine(Output) {}
AudioEngine::~AudioEngine() = default;
bool AudioEngine::active() const noexcept { return false; }
SoundId AudioEngine::play(const std::filesystem::path&, const SoundParams&) { return 0; }
void AudioEngine::stop(SoundId, float) {}
void AudioEngine::stopAll(float) {}
bool AudioEngine::playing(SoundId) const { return false; }
void AudioEngine::setVolume(SoundId, float) {}
void AudioEngine::setPitch(SoundId, float) {}
void AudioEngine::setPan(SoundId, float) {}
void AudioEngine::setPosition(SoundId, Vector3) {}
void AudioEngine::playMusic(const std::filesystem::path&, float) {}
void AudioEngine::stopMusic(float) {}
void AudioEngine::preload(const std::filesystem::path&) {}
void AudioEngine::setMasterVolume(float) {}
void AudioEngine::setListeners(std::span<const Camera3D>) {}
void AudioEngine::render(std::span<float> out) { std::ranges::fill(out, 0.0f); }

} // namespace eng

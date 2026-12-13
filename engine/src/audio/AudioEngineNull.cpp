// Silent backend used when ENGINE_AUDIO=OFF: same API, no device, no miniaudio dependency.
#include "engine/audio/AudioEngine.hpp"

namespace eng {

struct AudioEngine::Impl {};

AudioEngine::AudioEngine() = default;
AudioEngine::~AudioEngine() = default;
void AudioEngine::playOneShot(const std::filesystem::path&) {}
void AudioEngine::setMasterVolume(float) {}
void AudioEngine::setListener(float, float, float, float, float, float) {}

} // namespace eng

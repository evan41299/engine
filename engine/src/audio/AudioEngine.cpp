#include "engine/audio/AudioEngine.hpp"

#include <miniaudio.h>

namespace eng {

struct AudioEngine::Impl {
    ma_engine engine{};
};

AudioEngine::AudioEngine() : impl_(std::make_unique<Impl>()) {
    if (ma_engine_init(nullptr, &impl_->engine) != MA_SUCCESS)
        throw std::runtime_error("miniaudio: failed to init engine");
}

AudioEngine::~AudioEngine() { ma_engine_uninit(&impl_->engine); }

void AudioEngine::playOneShot(const std::filesystem::path& file) {
    ma_engine_play_sound(&impl_->engine, file.c_str(), nullptr);
}

void AudioEngine::setMasterVolume(float volume) { ma_engine_set_volume(&impl_->engine, volume); }

void AudioEngine::setListener(float x, float y, float z, float fx, float fy, float fz) {
    ma_engine_listener_set_position(&impl_->engine, 0, x, y, z);
    ma_engine_listener_set_direction(&impl_->engine, 0, fx, fy, fz);
}

} // namespace eng

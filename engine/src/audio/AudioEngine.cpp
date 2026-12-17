#include "engine/audio/AudioEngine.hpp"

#include <algorithm>
#include <list>
#include <stdexcept>

#include <miniaudio.h>

#include "engine/core/Platform.hpp"

namespace eng {

struct AudioEngine::Impl {
    ma_engine engine{};
    std::list<ma_sound> playing; // positioned one-shots (list: ma_sound must not move)
};

AudioEngine::AudioEngine() : impl_(std::make_unique<Impl>()) {
    ma_engine_config config = ma_engine_config_init();
    config.listenerCount = kMaxListeners;
    if (ma_engine_init(&config, &impl_->engine) != MA_SUCCESS) throw std::runtime_error("miniaudio: failed to init engine");
    for (ma_uint32 i = 1; i < kMaxListeners; ++i) ma_engine_listener_set_enabled(&impl_->engine, i, MA_FALSE);
}

AudioEngine::~AudioEngine() {
    for (ma_sound& s : impl_->playing) ma_sound_uninit(&s);
    ma_engine_uninit(&impl_->engine);
}

void AudioEngine::playOneShot(const std::filesystem::path& file) {
    ma_engine_play_sound(&impl_->engine, utf8(file).c_str(), nullptr); // miniaudio takes UTF-8 paths on every OS
}

void AudioEngine::playAt(const std::filesystem::path& file, Vector3 position) {
    ma_sound& s = impl_->playing.emplace_back();
    if (ma_sound_init_from_file(&impl_->engine, utf8(file).c_str(), 0, nullptr, nullptr, &s) != MA_SUCCESS) {
        impl_->playing.pop_back();
        return;
    }
    ma_sound_set_position(&s, position.x, position.y, position.z);
    ma_sound_start(&s);
}

void AudioEngine::setMasterVolume(float volume) { ma_engine_set_volume(&impl_->engine, volume); }

void AudioEngine::setListeners(std::span<const Camera3D> cameras) {
    const auto count = static_cast<ma_uint32>(std::min<size_t>(cameras.size(), kMaxListeners));
    for (ma_uint32 i = 0; i < kMaxListeners; ++i) {
        const bool on = i < count;
        ma_engine_listener_set_enabled(&impl_->engine, i, on ? MA_TRUE : MA_FALSE);
        if (!on) continue;
        const Camera3D& c = cameras[i];
        ma_engine_listener_set_position(&impl_->engine, i, c.position.x, c.position.y, c.position.z);
        ma_engine_listener_set_direction(&impl_->engine, i, c.target.x - c.position.x, c.target.y - c.position.y, c.target.z - c.position.z);
        ma_engine_listener_set_world_up(&impl_->engine, i, c.up.x, c.up.y, c.up.z);
    }
    impl_->playing.remove_if([](ma_sound& s) {
        if (!ma_sound_at_end(&s)) return false;
        ma_sound_uninit(&s);
        return true;
    });
}

void AudioEngine::setListener(float x, float y, float z, float fx, float fy, float fz) {
    const Camera3D c{{x, y, z}, {x + fx, y + fy, z + fz}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE};
    setListeners({&c, 1});
}

} // namespace eng

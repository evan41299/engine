#include "engine/audio/AudioEngine.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>

#include <miniaudio.h>

#include "engine/core/Platform.hpp"

extern "C" {
short* eng_qoa_decode(const unsigned char* bytes, int size, unsigned* channels, unsigned* rate, unsigned* frames);
void eng_qoa_free(short* pcm);
}

namespace eng {

namespace {

struct Voice {
    ma_sound sound{};
    uint32_t gen = 0;
    bool used = false;

    void release() {
        if (used) ma_sound_uninit(&sound);
        used = false;
    }
};

constexpr uint32_t kIndexBits = 8;
static_assert(AudioEngine::kMaxVoices == 1 << kIndexBits);

ma_uint64 ms(float seconds) { return static_cast<ma_uint64>(std::max(seconds, 0.0f) * 1000.0f); }

} // namespace

struct AudioEngine::Impl {
    ma_engine engine{};
    bool ok = false;
    std::array<Voice, kMaxVoices> voices{}; // fixed: ma_sound must not move
    std::array<Voice, 2> music{};           // current + the one fading out
    size_t track = 0;
    std::unordered_map<std::string, short*> held; // clips kept decoded (QOA: our PCM, else null)

    ma_resource_manager* rm() { return ma_engine_get_resource_manager(&engine); }

    /// The name the resource manager knows the clip by, decoded and held on first use ("" = can't load).
    std::string load(const std::filesystem::path& file) {
        std::string name = utf8(file); // miniaudio takes UTF-8 paths on every OS
        if (held.contains(name)) return name;
        short* pcm = nullptr;
        std::string ext = utf8(file.extension());
        std::ranges::transform(ext, ext.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (ext == ".qoa") {
            std::ifstream in(file, std::ios::binary);
            const std::vector<unsigned char> bytes{std::istreambuf_iterator<char>(in), {}};
            unsigned channels = 0, rate = 0, frames = 0;
            pcm = bytes.empty() ? nullptr : eng_qoa_decode(bytes.data(), static_cast<int>(bytes.size()), &channels, &rate, &frames);
            if (!pcm) return {};
            if (ma_resource_manager_register_decoded_data(rm(), name.c_str(), pcm, frames, ma_format_s16, channels, rate) != MA_SUCCESS) {
                eng_qoa_free(pcm);
                return {};
            }
        } else if (ma_resource_manager_register_file(rm(), name.c_str(), MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_DECODE) != MA_SUCCESS) {
            return {};
        }
        held.emplace(name, pcm);
        return name;
    }

    Voice* get(SoundId id) {
        if (!ok || id == 0) return nullptr;
        Voice& v = voices[id & (kMaxVoices - 1)];
        return v.used && v.gen == id >> kIndexBits ? &v : nullptr;
    }

    Voice* freeVoice() {
        for (Voice& v : voices) {
            if (v.used && !ma_sound_is_playing(&v.sound)) v.release(); // finished since the last sweep
            if (!v.used) return &v;
        }
        return nullptr;
    }

    void sweep() {
        for (Voice& v : voices)
            if (v.used && !ma_sound_is_playing(&v.sound)) v.release();
        for (size_t i = 0; i < music.size(); ++i)
            if (i != track && music[i].used && !ma_sound_is_playing(&music[i].sound)) music[i].release();
    }

    ~Impl() {
        if (!ok) return;
        for (Voice& v : voices) v.release();
        for (Voice& v : music) v.release();
        for (const auto& [name, pcm] : held) {
            if (pcm) {
                ma_resource_manager_unregister_data(rm(), name.c_str());
                eng_qoa_free(pcm);
            } else {
                ma_resource_manager_unregister_file(rm(), name.c_str());
            }
        }
        ma_engine_uninit(&engine);
    }
};

AudioEngine::AudioEngine(Output output) : impl_(std::make_unique<Impl>()) {
    ma_engine_config config = ma_engine_config_init();
    config.listenerCount = kMaxListeners;
    if (output == Output::Offline) {
        config.noDevice = MA_TRUE;
        config.channels = 2;
        config.sampleRate = kOfflineRate;
    }
    impl_->ok = ma_engine_init(&config, &impl_->engine) == MA_SUCCESS; // no sound card: stay silent, don't fail
    if (!impl_->ok) return;
    for (ma_uint32 i = 1; i < kMaxListeners; ++i) ma_engine_listener_set_enabled(&impl_->engine, i, MA_FALSE);
}

AudioEngine::~AudioEngine() = default;

bool AudioEngine::active() const noexcept { return impl_->ok; }

SoundId AudioEngine::play(const std::filesystem::path& file, const SoundParams& p) {
    if (!impl_->ok) return 0;
    const std::string name = impl_->load(file);
    Voice* v = name.empty() ? nullptr : impl_->freeVoice();
    if (!v) return 0;
    const ma_uint32 flags = MA_SOUND_FLAG_DECODE | (p.at ? 0u : ma_uint32{MA_SOUND_FLAG_NO_SPATIALIZATION});
    if (ma_sound_init_from_file(&impl_->engine, name.c_str(), flags, nullptr, nullptr, &v->sound) != MA_SUCCESS) return 0;
    v->used = true;
    v->gen = (v->gen + 1) & ((1u << (32 - kIndexBits)) - 1);
    if (v->gen == 0) v->gen = 1; // never id 0
    ma_sound_set_volume(&v->sound, p.volume);
    ma_sound_set_pitch(&v->sound, p.pitch);
    ma_sound_set_pan(&v->sound, p.pan);
    ma_sound_set_looping(&v->sound, p.loop ? MA_TRUE : MA_FALSE);
    if (p.at) ma_sound_set_position(&v->sound, p.at->x, p.at->y, p.at->z);
    ma_sound_start(&v->sound);
    return v->gen << kIndexBits | static_cast<SoundId>(v - impl_->voices.data());
}

void AudioEngine::stop(SoundId id, float fade) {
    if (Voice* v = impl_->get(id)) fade > 0 ? void(ma_sound_stop_with_fade_in_milliseconds(&v->sound, ms(fade))) : v->release();
}

void AudioEngine::stopAll(float fade) {
    for (Voice& v : impl_->voices)
        if (v.used) fade > 0 ? void(ma_sound_stop_with_fade_in_milliseconds(&v.sound, ms(fade))) : v.release();
}

bool AudioEngine::playing(SoundId id) const {
    const Voice* v = impl_->get(id);
    return v && ma_sound_is_playing(&v->sound);
}

void AudioEngine::setVolume(SoundId id, float volume) {
    if (Voice* v = impl_->get(id)) ma_sound_set_volume(&v->sound, volume);
}
void AudioEngine::setPitch(SoundId id, float pitch) {
    if (Voice* v = impl_->get(id)) ma_sound_set_pitch(&v->sound, pitch);
}
void AudioEngine::setPan(SoundId id, float pan) {
    if (Voice* v = impl_->get(id)) ma_sound_set_pan(&v->sound, pan);
}
void AudioEngine::setPosition(SoundId id, Vector3 p) {
    if (Voice* v = impl_->get(id)) ma_sound_set_position(&v->sound, p.x, p.y, p.z);
}

void AudioEngine::playMusic(const std::filesystem::path& file, float fade) {
    if (!impl_->ok) return;
    stopMusic(fade); // moves on to the other slot
    Voice& v = impl_->music[impl_->track];
    v.release(); // still fading from two tracks ago: cut it
    const ma_uint32 flags = MA_SOUND_FLAG_STREAM | MA_SOUND_FLAG_NO_SPATIALIZATION;
    if (ma_sound_init_from_file(&impl_->engine, utf8(file).c_str(), flags, nullptr, nullptr, &v.sound) != MA_SUCCESS) return;
    v.used = true;
    ma_sound_set_looping(&v.sound, MA_TRUE);
    if (fade > 0) ma_sound_set_fade_in_milliseconds(&v.sound, 0.0f, 1.0f, ms(fade));
    ma_sound_start(&v.sound);
}

void AudioEngine::stopMusic(float fade) {
    Voice& v = impl_->music[impl_->track];
    if (v.used) fade > 0 ? void(ma_sound_stop_with_fade_in_milliseconds(&v.sound, ms(fade))) : v.release();
    impl_->track = (impl_->track + 1) % impl_->music.size(); // the fading one is swept when it's done
}

void AudioEngine::preload(const std::filesystem::path& file) {
    if (impl_->ok) impl_->load(file);
}

void AudioEngine::setMasterVolume(float volume) {
    if (impl_->ok) ma_engine_set_volume(&impl_->engine, volume);
}

void AudioEngine::setListeners(std::span<const Camera3D> cameras) {
    if (!impl_->ok) return;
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
    impl_->sweep();
}

void AudioEngine::render(std::span<float> out) {
    std::ranges::fill(out, 0.0f);
    if (!impl_->ok) return;
    ma_engine_read_pcm_frames(&impl_->engine, out.data(), out.size() / 2, nullptr);
    impl_->sweep();
}

} // namespace eng

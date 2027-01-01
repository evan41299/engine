// Audio with no sound card: an offline AudioEngine mixes into a buffer, so what plays, where it's heard,
// loops, fades, voices and the script API are checked by the samples they produce.
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <vector>

#include <engine/assets/AssetManager.hpp>
#include <engine/audio/AudioEngine.hpp>
#include <engine/core/Input.hpp>
#include <engine/game/GameSession.hpp>
#include <engine/project/Project.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/script/Hud.hpp>
#include <engine/script/ScriptSystem.hpp>

using namespace eng;
namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what);
    failures += !ok;
}

/// A mono 16-bit sine at 48 kHz.
void writeWav(const fs::path& path, float seconds, float hz = 440.0f) {
    constexpr uint32_t rate = AudioEngine::kOfflineRate;
    const auto n = static_cast<uint32_t>(seconds * rate);
    std::ofstream f(path, std::ios::binary);
    const auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    const auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    f << "RIFF";
    u32(36 + n * 2);
    f << "WAVEfmt ";
    u32(16), u16(1), u16(1), u32(rate), u32(rate * 2), u16(2), u16(16);
    f << "data";
    u32(n * 2);
    for (uint32_t i = 0; i < n; ++i)
        u16(static_cast<uint16_t>(static_cast<int16_t>(12000 * std::sin(2 * std::numbers::pi_v<float> * hz * static_cast<float>(i) / rate))));
}

struct Loudness {
    float left = 0, right = 0;
    [[nodiscard]] float both() const { return left + right; }
};

/// Mixes `seconds` and returns each channel's RMS.
Loudness listen(AudioEngine& audio, float seconds) {
    std::vector<float> buf(static_cast<size_t>(seconds * AudioEngine::kOfflineRate) * 2);
    audio.render(buf);
    double l = 0, r = 0;
    for (size_t i = 0; i < buf.size(); i += 2) l += buf[i] * buf[i], r += buf[i + 1] * buf[i + 1];
    const double frames = static_cast<double>(buf.size() / 2);
    return {static_cast<float>(std::sqrt(l / frames)), static_cast<float>(std::sqrt(r / frames))};
}

constexpr float kQuiet = 1e-4f;

void engine(const fs::path& dir) {
    AudioEngine audio(AudioEngine::Output::Offline);
    check(audio.active(), "an offline engine runs with no device");
    const fs::path tone = dir / "tone.wav", blip = dir / "blip.wav";

    const SoundId a = audio.play(tone);
    check(a != 0 && audio.playing(a) && listen(audio, 0.1f).both() > 0.1f, "play() sounds and returns its id");
    audio.setVolume(a, 0);
    check(listen(audio, 0.05f).both() < kQuiet, "setVolume(0) silences it");
    audio.stop(a);
    check(!audio.playing(a), "stop() ends it now");
    audio.setVolume(a, 1); // stale: ignored
    check(listen(audio, 0.05f).both() < kQuiet, "a stale id does nothing");
    const SoundId b = audio.play(tone);
    check(b != 0 && b != a && !audio.playing(a), "a reused voice gets a new id; the old one stays dead");
    audio.stop(b, 0.05f);
    check(audio.playing(b), "a fade keeps it going for a moment...");
    listen(audio, 0.1f);
    check(!audio.playing(b) && listen(audio, 0.05f).both() < kQuiet, "...then stops it");

    const SoundId once = audio.play(blip);
    SoundParams loop;
    loop.loop = true;
    const SoundId looping = audio.play(blip, loop);
    listen(audio, 0.2f);
    listen(audio, 0.01f); // an exact end is noticed on the next mix
    check(!audio.playing(once) && audio.playing(looping), "a one-shot ends on its own; a loop keeps going");
    audio.stop(looping);

    SoundParams fast;
    fast.pitch = 2;
    const SoundId quick = audio.play(blip, fast), slow = audio.play(blip);
    listen(audio, 0.035f); // blip is 50 ms: twice as fast is 25 ms
    check(!audio.playing(quick) && audio.playing(slow), "pitch 2 plays twice as fast");
    audio.stopAll();

    const Camera3D ear{{0, 0, 0}, {0, 0, -1}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE};
    audio.setListeners({&ear, 1});
    SoundParams right;
    right.at = Vector3{5, 0, 0};
    const SoundId r = audio.play(tone, right);
    const Loudness heard = listen(audio, 0.1f);
    check(heard.right > heard.left * 2, "a sound to the listener's right is heard on the right");
    audio.setPosition(r, {-5, 0, 0});
    listen(audio, 0.05f); // the panner glides
    const Loudness moved = listen(audio, 0.05f);
    check(moved.left > moved.right * 2, "setPosition moves it");
    SoundParams far = right;
    far.at = Vector3{0, 0, -60};
    audio.stopAll();
    audio.play(tone, far);
    check(listen(audio, 0.1f).both() < heard.both() * 0.2f, "far away is quieter");
    audio.stopAll();

    audio.playMusic(tone, 0.02f);
    check(listen(audio, 0.1f).both() > 0.1f, "music plays (streamed)");
    audio.stopMusic(0.05f);
    listen(audio, 0.1f);
    check(listen(audio, 0.05f).both() < kQuiet, "stopMusic fades it out");

    int played = 0;
    for (int i = 0; i < AudioEngine::kMaxVoices + 20; ++i) played += audio.play(tone) != 0;
    check(played == AudioEngine::kMaxVoices, "past kMaxVoices, play() returns 0 instead of growing");
    audio.stopAll();
    audio.setListeners({&ear, 1});
    check(audio.play(tone) != 0, "stopped voices are free again");
    audio.stopAll();
    check(audio.play(dir / "missing.wav") == 0, "a missing file plays nothing");

    const fs::path boom = fs::path(ENGINE_DEMO_ASSETS) / "audio" / "boom.qoa"; // tools/gen_demo_sounds.py
    audio.preload(boom);
    const SoundId qoa = audio.play(boom);
    check(qoa != 0 && listen(audio, 0.2f).both() > 0.05f, "QOA clips decode and play (the Demo's boom)");
    audio.stop(qoa);
}

void scripts(const fs::path& dir) {
    std::ofstream(dir / "scripts" / "noisy.swag") << R"(hum is 0
beep is 0
none is 1
on begin
    hum = audio.loopOn("tone", me)
    beep = audio.play("blip.wav")
    audio.setPitch(hum, 1.5)
    none = audio.play("nothing")

when tick
    hud.text("{audio.isPlaying(hum)} {audio.isPlaying(beep)} {none}", 0, 0, 10, white)
)";
    AudioEngine audio(AudioEngine::Output::Offline);
    AssetManager assets{dir};
    Scene scene(assets);
    const entt::entity e = scene.create("Radio");
    scene.registry().emplace<Script>(e, Script{"noisy.swag", {}});
    Input players;
    ScriptSystem scripts(dir, players, audio);
    GameSession session(scene, scripts, players);
    scene.setSimulating(true);
    session.start(ProjectSettings{});
    session.fixedUpdate(1.0f / 60.0f);
    session.fixedUpdate(1.0f / 60.0f);
    for (const ScriptMessage& m : scripts.messages()) std::printf("     %s:%d %s\n", m.file.c_str(), m.line, m.text.c_str());
    check(scripts.errorCount() == 0 && listen(audio, 0.1f).both() > 0.1f, "audio.loopOn and audio.play sound (a name finds tone.wav)");
    session.fixedUpdate(1.0f / 60.0f);
    std::string report;
    for (const HudCommand& c : scripts.hud()) report = c.text;
    check(report == "true false 0", "the loop plays on, the 50 ms beep is over, a missing clip is sound 0");
    session.stop();
    listen(audio, 0.2f);
    check(listen(audio, 0.05f).both() < kQuiet, "leaving Play stops its sounds");
}

} // namespace

int main() {
    const fs::path dir = fs::temp_directory_path() / "eng_audio_test";
    fs::remove_all(dir);
    fs::create_directories(dir / "scripts");
    fs::create_directories(dir / "audio");
    writeWav(dir / "audio" / "tone.wav", 2.0f);
    writeWav(dir / "audio" / "blip.wav", 0.05f, 880.0f);
    if (AudioEngine(AudioEngine::Output::Offline).active()) {
        engine(dir / "audio");
        scripts(dir);
    } else {
        std::printf("[SKIP] built without audio (ENGINE_AUDIO=OFF)\n");
    }
    fs::remove_all(dir);
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}

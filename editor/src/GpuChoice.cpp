// No raylib here: windows.h (for the registry) and raylib's names clash.
#include "GpuChoice.hpp"

#include <cstdlib>
#include <fstream>
#include <string>

#include <engine/core/Platform.hpp>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

extern "C" void* glfwGetProcAddress(const char* name); // raylib's GLFW: the context's functions

#ifdef _WIN32
// NVIDIA Optimus and AMD PowerXpress laptops read these from the .exe when their OpenGL driver loads
// (at the window's creation, after main sets them): 1 = the discrete GPU. They win over Windows'
// per-app preference for OpenGL, which those drivers often ignore.
extern "C" {
__declspec(dllexport) DWORD NvOptimusEnablement = 0;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 0;
}
#endif

namespace editor::gpu {

namespace {
std::filesystem::path file() { return eng::platform::configDir() / "engine-editor" / "gpu.txt"; }
constexpr const char* kNames[]{"default", "integrated", "discrete"};

#ifndef _WIN32
void setIfUnset(const char* name, const char* value) {
    if (!std::getenv(name)) ::setenv(name, value, 0);
}
#endif
} // namespace

Choice load() {
    std::ifstream in(file());
    std::string s;
    in >> s;
    for (int i = 0; i < 3; ++i)
        if (s == kNames[i]) return static_cast<Choice>(i);
    return Choice::Default;
}

void save(Choice choice) {
    std::error_code ec;
    std::filesystem::create_directories(file().parent_path(), ec);
    std::ofstream(file()) << kNames[static_cast<int>(choice)] << "\n";
    apply(choice); // Windows: the preference is in place for the next start
}

void apply(Choice choice) {
#ifdef _WIN32
    NvOptimusEnablement = choice == Choice::Discrete ? 1 : 0;
    AmdPowerXpressRequestHighPerformance = choice == Choice::Discrete ? 1 : 0;
    wchar_t exe[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return;
    constexpr const wchar_t* key = L"Software\\Microsoft\\DirectX\\UserGpuPreferences";
    if (choice == Choice::Default) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, key, exe); // Windows decides again
        return;
    }
    const wchar_t* value = choice == Choice::Integrated ? L"GpuPreference=1;" : L"GpuPreference=2;"; // 1 power saving, 2 high performance
    RegSetKeyValueW(HKEY_CURRENT_USER, key, exe, REG_SZ, value, static_cast<DWORD>((wcslen(value) + 1) * sizeof(wchar_t)));
#else
    if (choice == Choice::Discrete) {
        setIfUnset("DRI_PRIME", "1");                   // Mesa (AMD / Intel + AMD)
        setIfUnset("__NV_PRIME_RENDER_OFFLOAD", "1");   // NVIDIA's offload
        setIfUnset("__GLX_VENDOR_LIBRARY_NAME", "nvidia");
    } else if (choice == Choice::Integrated) {
        setIfUnset("DRI_PRIME", "0");
        setIfUnset("__GLX_VENDOR_LIBRARY_NAME", "mesa");
    }
#endif
}

std::string renderer() {
    using GetString = const unsigned char* (*)(unsigned);
    const auto get = reinterpret_cast<GetString>(glfwGetProcAddress("glGetString"));
    if (!get) return {};
    constexpr unsigned kVendor = 0x1F00, kRenderer = 0x1F01;
    const auto* v = get(kVendor);
    const auto* r = get(kRenderer);
    return std::string(r ? reinterpret_cast<const char*>(r) : "?") + (v ? std::string(" (") + reinterpret_cast<const char*>(v) + ")" : std::string{});
}

} // namespace editor::gpu

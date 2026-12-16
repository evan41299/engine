#include "engine/render/GlExt.hpp"

#include <algorithm>
#include <bit>

#include <rlgl.h>

#if defined(_WIN32)
extern "C" void* glfwGetProcAddress(const char* name); // raylib's Windows build always has GLFW inside
#define ENG_HAVE_GLFW true
#elif defined(__GNUC__) && !defined(__EMSCRIPTEN__)
extern "C" __attribute__((weak)) void* glfwGetProcAddress(const char* name); // weak: headless builds have no GLFW
#define ENG_HAVE_GLFW (glfwGetProcAddress != nullptr)
#else
#define ENG_HAVE_GLFW false
#endif

namespace eng::gl {

void* proc(const char* name) {
#if defined(_WIN32) || (defined(__GNUC__) && !defined(__EMSCRIPTEN__))
    if (ENG_HAVE_GLFW) return glfwGetProcAddress(name);
#endif
    (void)name;
    return nullptr;
}

int generateMipmaps(unsigned texture, int width, int height, int format) {
    using GenerateMipmap = void (*)(unsigned target);
    static const auto generate = reinterpret_cast<GenerateMipmap>(rlGetVersion() >= RL_OPENGL_33 ? proc("glGenerateMipmap") : nullptr);
    if (!generate) {
        int mips = 1;
        rlGenTextureMipmaps(texture, width, height, format, &mips);
        return mips;
    }
    constexpr unsigned kTexture2D = 0x0DE1;
    rlDrawRenderBatchActive(); // anything batched that draws into it goes first
    rlActiveTextureSlot(0);
    rlEnableTexture(texture);
    generate(kTexture2D);
    rlDisableTexture();
    return std::bit_width(static_cast<unsigned>(std::max({width, height, 1}))); // 1 + floor(log2(largest side))
}

} // namespace eng::gl

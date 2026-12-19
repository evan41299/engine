#include "engine/render/GpuTimers.hpp"

#include <rlgl.h>

#include "engine/render/GlExt.hpp"

// raylib doesn't expose GL's query functions: looked up through gl::proc.
#if defined(_WIN32) || (defined(__GNUC__) && !defined(__EMSCRIPTEN__))
#define ENG_GL_TIMERS 1
#endif

namespace eng {

#ifdef ENG_GL_TIMERS
namespace {

constexpr unsigned kTimestamp = 0x8E28, kResult = 0x8866, kAvailable = 0x8867;
void (*genQueries)(int, unsigned*) = nullptr;
void (*queryCounter)(unsigned, unsigned) = nullptr;
void (*getQueryObjectiv)(unsigned, unsigned, int*) = nullptr;
void (*getQueryObjectui64v)(unsigned, unsigned, uint64_t*) = nullptr;

template <class F> bool load(F& fn, const char* name) {
    fn = reinterpret_cast<F>(gl::proc(name));
    return fn != nullptr;
}

} // namespace
#endif

const GpuTimerBackend* glGpuTimers() {
#ifdef ENG_GL_TIMERS
    if (!gl::proc("glGenQueries") || rlGetVersion() < RL_OPENGL_33 || rlGetVersion() > RL_OPENGL_43) return nullptr;
    static const bool ok = load(genQueries, "glGenQueries") && load(queryCounter, "glQueryCounter") &&
                           load(getQueryObjectiv, "glGetQueryObjectiv") && load(getQueryObjectui64v, "glGetQueryObjectui64v");
    static const GpuTimerBackend backend{
        [] { rlDrawRenderBatchActive(); },
        [](int n, unsigned* q) { genQueries(n, q); },
        [](unsigned q) { queryCounter(q, kTimestamp); },
        [](unsigned q) {
            int ready = 0;
            getQueryObjectiv(q, kAvailable, &ready);
            return ready != 0;
        },
        [](unsigned q) {
            uint64_t ns = 0;
            getQueryObjectui64v(q, kResult, &ns);
            return ns;
        }};
    return ok ? &backend : nullptr;
#else
    return nullptr;
#endif
}

void glFinishAll() {
    rlDrawRenderBatchActive();
    using Finish = void (*)();
    static const auto finish = reinterpret_cast<Finish>(gl::proc("glFinish"));
    if (finish) finish();
}

} // namespace eng

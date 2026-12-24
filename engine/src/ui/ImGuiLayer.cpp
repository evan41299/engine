#include "engine/ui/ImGuiLayer.hpp"
#include "engine/gfx/Gfx.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_raylib.h>
#include <raylib.h>
#include <rlImGui.h>

#include "engine/core/Profiler.hpp"

namespace eng {

namespace {

// Load the font explicitly. AddFontDefault() picks the pixel or the vector font from the text
// scale at startup, and ImGui asserts if that scale differs a frame later (it does once the
// editor applies a saved "Text size"). The vector font also stays sharp at any text size.
void loadFonts() {
    ImFontConfig cfg;
    cfg.SizePixels = std::ceil(13.0f * GetWindowScaleDPI().y);
    ImGui::GetIO().Fonts->AddFontDefaultVector(&cfg);
}

constexpr const char* kVert = R"(#version 330
layout(location = 0) in vec2 pos;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec4 col;
uniform mat4 proj;
out vec2 vUv;
out vec4 vCol;
void main() { vUv = uv; vCol = col; gl_Position = proj * vec4(pos, 0.0, 1.0); }
)";
constexpr const char* kFrag = R"(#version 330
in vec2 vUv;
in vec4 vCol;
uniform sampler2D tex;
out vec4 color;
void main() { color = vCol * texture(tex, vUv); }
)";

} // namespace

struct ImGuiLayer::Renderer {
    unsigned shader = 0, vao = 0, vbo = 0, ebo = 0;
    int proj = -1, tex = -1, vboBytes = 0, eboBytes = 0;

    Renderer() {
        shader = gfx::compileProgram(kVert, kFrag);
        proj = gfx::uniformLocation(shader, "proj"), tex = gfx::uniformLocation(shader, "tex");
    }
    ~Renderer() {
        if (vbo) gfx::destroyBuffer(vbo);
        if (ebo) gfx::destroyBuffer(ebo);
        if (vao) gfx::destroyVertexArray(vao);
        gfx::unloadProgram(shader);
    }
    [[nodiscard]] bool ok() const noexcept { return shader != 0 && proj >= 0; }

    // Buffers grow (doubling) and are reused; the VAO's attributes follow the vertex buffer.
    void reserve(int vtxBytes, int idxBytes) {
        if (!vao) vao = gfx::createVertexArray();
        gfx::bindVertexArray(vao);
        if (vtxBytes > vboBytes) {
            if (vbo) gfx::destroyBuffer(vbo);
            vboBytes = std::max(vtxBytes, vboBytes * 2);
            vbo = gfx::createVertexBuffer(nullptr, static_cast<size_t>(vboBytes), true);
            constexpr int stride = sizeof(ImDrawVert);
            gfx::vertexAttribute(0, 2, stride, offsetof(ImDrawVert, pos));
            gfx::vertexAttribute(1, 2, stride, offsetof(ImDrawVert, uv));
            gfx::vertexAttribute(2, 4, stride, offsetof(ImDrawVert, col), 0, gfx::Attrib::UNorm8);
        }
        if (idxBytes > eboBytes) {
            if (ebo) gfx::destroyBuffer(ebo);
            eboBytes = std::max(idxBytes, eboBytes * 2);
            ebo = gfx::createIndexBuffer(nullptr, static_cast<size_t>(eboBytes), true);
        }
    }

    void setState(const ImDrawData* dd) const {
        gfx::setCulling(false);
        gfx::setDepthTest(false);
        gfx::setBlending(true);
        gfx::setBlend(gfx::Blend::Alpha);
        gfx::useProgram(shader);
        const float l = dd->DisplayPos.x, r = l + dd->DisplaySize.x, t = dd->DisplayPos.y, b = t + dd->DisplaySize.y;
        Matrix m{};
        m.m0 = 2.0f / (r - l), m.m5 = 2.0f / (t - b), m.m10 = -1.0f, m.m15 = 1.0f;
        m.m12 = (r + l) / (l - r), m.m13 = (t + b) / (b - t);
        gfx::setUniform(proj, m);
        const int unit = 0;
        gfx::setUniform(tex, &unit, gfx::Uniform::Int, 1);
    }

    void render(ImDrawData* dd) {
        // ImGui's own textures (the font atlas, created and updated as it asks): rlImGui's code, nothing drawn.
        ImDrawData texturesOnly;
        texturesOnly.Textures = dd->Textures;
        ImGui_ImplRaylib_RenderDrawData(&texturesOnly);

        const float sx = dd->FramebufferScale.x, sy = dd->FramebufferScale.y;
        const int fbW = static_cast<int>(dd->DisplaySize.x * sx), fbH = static_cast<int>(dd->DisplaySize.y * sy);
        if (fbW <= 0 || fbH <= 0 || dd->TotalVtxCount == 0) return;
        gfx::flush(); // whatever raylib batched draws first
        int maxVtx = 0, maxIdx = 0;
        for (const ImDrawList* list : dd->CmdLists) maxVtx = std::max(maxVtx, list->VtxBuffer.Size), maxIdx = std::max(maxIdx, list->IdxBuffer.Size);
        reserve(maxVtx * static_cast<int>(sizeof(ImDrawVert)), maxIdx * static_cast<int>(sizeof(ImDrawIdx)));
        setState(dd);
        gfx::setScissor(true);
        unsigned bound = ~0u;
        for (const ImDrawList* list : dd->CmdLists) {
            gfx::updateVertexBuffer(vbo, list->VtxBuffer.Data, static_cast<size_t>(list->VtxBuffer.Size) * sizeof(ImDrawVert));
            gfx::bindIndexBuffer(ebo);
            gfx::updateIndexBuffer(ebo, list->IdxBuffer.Data, static_cast<size_t>(list->IdxBuffer.Size) * sizeof(ImDrawIdx));
            for (const ImDrawCmd& cmd : list->CmdBuffer) {
                if (cmd.UserCallback) {
                    if (cmd.UserCallback == ImDrawCallback_ResetRenderState) setState(dd);
                    else cmd.UserCallback(list, &cmd);
                    bound = ~0u;
                    continue;
                }
                const float x0 = (cmd.ClipRect.x - dd->DisplayPos.x) * sx, y0 = (cmd.ClipRect.y - dd->DisplayPos.y) * sy;
                const float x1 = (cmd.ClipRect.z - dd->DisplayPos.x) * sx, y1 = (cmd.ClipRect.w - dd->DisplayPos.y) * sy;
                if (x1 <= x0 || y1 <= y0 || cmd.ElemCount == 0) continue;
                gfx::scissorRect(static_cast<int>(x0), static_cast<int>(static_cast<float>(fbH) - y1), static_cast<int>(x1 - x0), static_cast<int>(y1 - y0));
                if (const auto id = static_cast<unsigned>(cmd.GetTexID()); id != bound) gfx::bindTexture(0, bound = id);
                gfx::drawIndexed16(static_cast<int>(cmd.ElemCount), 1, static_cast<int>(cmd.IdxOffset));
            }
        }
        gfx::bindVertexArray(0);
        gfx::unbindTexture(0);
        gfx::useProgram(0);
        gfx::setScissor(false);
        gfx::setCulling(true);
    }
};

ImGuiLayer::ImGuiLayer() {
    rlImGuiSetLoadFontsCallback(loadFonts);
    rlImGuiSetup(true);
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    if (const char* v = std::getenv("ENGINE_IMGUI_RLGL"); !(v && *v == '1')) {
        renderer_ = std::make_unique<Renderer>();
        if (!renderer_->ok()) renderer_.reset(), TraceLog(LOG_WARNING, "UI: the fast ImGui renderer's shader didn't build; using rlImGui's");
    }
}

ImGuiLayer::~ImGuiLayer() {
    renderer_.reset();
    rlImGuiShutdown();
}

void ImGuiLayer::begin() { rlImGuiBegin(); }

void ImGuiLayer::redraw() {
    ImDrawData* dd = ImGui::GetDrawData(); // still the last Render()'s: nothing has started a new frame
    if (!dd || !dd->Valid) return;
    if (renderer_) renderer_->render(dd);
    else ImGui_ImplRaylib_RenderDrawData(dd);
}

bool ImGuiLayer::busy() const {
    const ImGuiIO& io = ImGui::GetIO();
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    return ImGui::IsAnyItemActive() || io.WantTextInput || g.MovingWindow != nullptr || g.DragDropActive || !g.OpenPopupStack.empty();
}

void ImGuiLayer::end() {
    if (!renderer_) {
        rlImGuiEnd();
    } else {
        ImGui::Render();
        renderer_->render(ImGui::GetDrawData());
    }
    const ImDrawData* dd = ImGui::GetDrawData();
    int cmds = 0;
    for (const ImDrawList* list : dd->CmdLists) cmds += list->CmdBuffer.Size;
    ENG_PROFILE_COUNT("UI vertices", dd->TotalVtxCount);
    ENG_PROFILE_COUNT("UI draw calls", cmds);
}

} // namespace eng

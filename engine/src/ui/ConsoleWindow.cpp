#include "engine/ui/ConsoleWindow.hpp"

#include <algorithm>
#include <cstring>
#include <string>

#include <imgui.h>

#include "engine/core/Console.hpp"

namespace eng {

namespace {
struct Ctx {
    ConsoleWindow* self;
    int* back;
};
} // namespace

bool ConsoleWindow::draw() {
    ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsKeyPressed(ImGuiKey_GraveAccent, false) && (!io.WantTextInput || open_)) setOpen(!open_);
    if (!open_) return false;
    Console& c = console();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize({vp->WorkSize.x, vp->WorkSize.y * 0.4f});
    ImGui::SetNextWindowBgAlpha(0.92f);
    ImGui::SetNextWindowFocus();
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse;
    if (ImGui::Begin("##console", nullptr, flags)) {
        const float footer = ImGui::GetFrameHeightWithSpacing();
        if (ImGui::BeginChild("##lines", {0, -footer})) {
            for (const Console::Line& l : c.lines()) {
                const ImVec4 col = l.kind == Console::Line::Kind::Error ? ImVec4{1.0f, 0.47f, 0.43f, 1}
                                 : l.kind == Console::Line::Kind::Input ? ImVec4{0.6f, 0.8f, 1.0f, 1}
                                                                        : ImVec4{0.86f, 0.86f, 0.86f, 1};
                ImGui::TextColored(col, "%s", l.text.c_str());
            }
            if (scrollDown_ || c.lines().size() != seen_) ImGui::SetScrollHereY(1.0f);
            seen_ = c.lines().size(), scrollDown_ = false;
        }
        ImGui::EndChild();
        ImGui::SetNextItemWidth(-1);
        if (focus_) ImGui::SetKeyboardFocusHere(), focus_ = false;
        Ctx ctx{this, &back_};
        const auto callback = [](ImGuiInputTextCallbackData* d) -> int {
            auto& [self, back] = *static_cast<Ctx*>(d->UserData);
            (void)self;
            Console& con = console();
            if (d->EventFlag == ImGuiInputTextFlags_CallbackCharFilter) return d->EventChar == '`'; // the toggle key, not text
            if (d->EventFlag == ImGuiInputTextFlags_CallbackHistory) {
                const auto& h = con.history();
                if (d->EventKey == ImGuiKey_UpArrow && *back < static_cast<int>(h.size())) ++*back;
                else if (d->EventKey == ImGuiKey_DownArrow && *back > 0) --*back;
                const std::string text = *back == 0 ? std::string() : h[h.size() - static_cast<size_t>(*back)];
                d->DeleteChars(0, d->BufTextLen);
                d->InsertChars(0, text.c_str());
            } else if (d->EventFlag == ImGuiInputTextFlags_CallbackCompletion) {
                const std::string word(d->Buf, static_cast<size_t>(d->BufTextLen));
                if (word.find(' ') != std::string::npos) return 0;
                const auto names = con.complete(word);
                if (names.size() == 1) {
                    d->DeleteChars(0, d->BufTextLen);
                    d->InsertChars(0, (names.front() + " ").c_str());
                } else if (names.size() > 1) {
                    std::string all;
                    for (const std::string& n : names) all += n + "  ";
                    con.print(all);
                }
            }
            return 0;
        };
        const ImGuiInputTextFlags inputFlags = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory |
                                               ImGuiInputTextFlags_CallbackCompletion | ImGuiInputTextFlags_CallbackCharFilter;
        if (ImGui::InputTextWithHint("##line", "a command (help lists them), or a line of Swag", line_, sizeof line_, inputFlags, callback, &ctx)) {
            c.run(line_);
            line_[0] = 0, back_ = 0, focus_ = true, scrollDown_ = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) open_ = false;
    }
    ImGui::End();
    return true;
}

} // namespace eng

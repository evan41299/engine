#include "NumberFields.hpp"

#include <algorithm>
#include <cmath>

#include <imgui_internal.h>

namespace ui {

namespace {

ImGuiID rearm_ = 0;     // a field that applied with Enter: back to typing when it's drawn next frame
int rearmFrame_ = -1;   // ...only then (a field that disappeared doesn't grab the keyboard later)

bool enterPressed() { return ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false); }

/// Runs one number widget (or a group of them: Float3's components are pushed as 0, 1, 2) with the
/// keep-typing-after-Enter behaviour. `draw` submits them.
template <class Draw>
bool keepTyping(const char* label, int components, Draw&& draw) {
    ImGuiContext& g = *ImGui::GetCurrentContext();
    // DragScalarN pushes the label's ID, then 0..n-1 per component, each named "" (as ImGui does).
    const auto idOf = [&](int c) {
        if (components == 1) return ImGui::GetID(label);
        ImGui::PushID(label);
        ImGui::PushID(c);
        const ImGuiID id = ImGui::GetID("");
        ImGui::PopID();
        ImGui::PopID();
        return id;
    };
    ImGuiID editing = 0;
    for (int c = 0; c < components; ++c) {
        const ImGuiID id = idOf(c);
        if (id == rearm_ && g.FrameCount == rearmFrame_ + 1) { // Enter applied it last frame: typing again (all selected, so typing replaces)
            g.NavActivateId = id;
            g.NavActivateFlags = ImGuiActivateFlags_PreferInput;
            rearm_ = 0;
        }
        if (ImGui::TempInputIsActive(id)) editing = id;
    }
    const bool changed = draw();
    if (editing && !ImGui::TempInputIsActive(editing) && enterPressed()) rearm_ = editing, rearmFrame_ = g.FrameCount;
    return changed;
}

float fraction(ImGuiDataType type, const void* v, const void* min, const void* max, ImGuiSliderFlags flags) {
    const auto get = [&](const void* p) { return type == ImGuiDataType_S32 ? static_cast<double>(*static_cast<const int*>(p)) : static_cast<double>(*static_cast<const float*>(p)); };
    const double lo = get(min), hi = get(max), x = std::clamp(get(v), std::min(lo, hi), std::max(lo, hi));
    if (hi == lo) return 0.0f;
    if ((flags & ImGuiSliderFlags_Logarithmic) && lo > 0.0 && hi > 0.0) return static_cast<float>(std::log(x / lo) / std::log(hi / lo));
    return static_cast<float>((x - lo) / (hi - lo));
}

/// A slider made of a drag field: relative dragging over the range (the field's width spans it),
/// the filled bar drawn under the text, click to type.
bool slider(const char* label, ImGuiDataType type, void* v, int components, const void* min, const void* max, const char* format, ImGuiSliderFlags flags) {
    flags |= ImGuiSliderFlags_AlwaysClamp; // typed values too: ranges guard array sizes and counts
    const ImGuiStyle& style = ImGui::GetStyle();
    const auto get = [&](const void* p) { return type == ImGuiDataType_S32 ? static_cast<float>(*static_cast<const int*>(p)) : *static_cast<const float*>(p); };
    const float width = components == 1 ? ImGui::CalcItemWidth()
                                        : (ImGui::CalcItemWidth() - style.ItemInnerSpacing.x * static_cast<float>(components - 1)) / static_cast<float>(components);
    float speed = (get(max) - get(min)) / std::max(width, 1.0f); // one field width = the whole range (log mode too: DragBehavior divides by it)
    if (type == ImGuiDataType_S32) speed = std::max(speed, 0.02f);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImDrawListSplitter split;
    split.Split(dl, 2);
    split.SetCurrentChannel(dl, 1); // the field's text (frame transparent), over the bar
    ImGui::PushStyleColor(ImGuiCol_FrameBg, 0);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, 0);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, 0);
    const size_t size = type == ImGuiDataType_S32 ? sizeof(int) : sizeof(float);
    ImRect frames[4];
    bool typing[4] = {};
    const bool changed = keepTyping(label, components, [&] {
        bool any = false;
        if (components == 1) {
            any = ImGui::DragScalar(label, type, v, speed, min, max, format, flags);
            const ImVec2 at = ImGui::GetItemRectMin();
            frames[0] = ImRect(at.x, at.y, at.x + width, ImGui::GetItemRectMax().y); // the frame, not the label
            typing[0] = ImGui::TempInputIsActive(ImGui::GetItemID());
            if (ImGui::IsItemHovered() && !typing[0]) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            return any;
        }
        // As DragScalarN, recording each component's frame for the bars.
        ImGui::BeginGroup();
        ImGui::PushID(label);
        ImGui::PushMultiItemsWidths(components, ImGui::CalcItemWidth());
        for (int c = 0; c < components; ++c) {
            ImGui::PushID(c);
            if (c > 0) ImGui::SameLine(0, style.ItemInnerSpacing.x);
            any |= ImGui::DragScalar("", type, static_cast<char*>(v) + size * static_cast<size_t>(c), speed, min, max, format, flags);
            frames[c] = {ImGui::GetItemRectMin(), ImGui::GetItemRectMax()};
            typing[c] = ImGui::TempInputIsActive(ImGui::GetItemID());
            if (ImGui::IsItemHovered() && !typing[c]) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            ImGui::PopID();
            ImGui::PopItemWidth();
        }
        ImGui::PopID();
        const char* end = ImGui::FindRenderedTextEnd(label);
        if (label != end) {
            ImGui::SameLine(0, style.ItemInnerSpacing.x);
            ImGui::TextEx(label, end);
        }
        ImGui::EndGroup();
        return any;
    });
    ImGui::PopStyleColor(3);

    split.SetCurrentChannel(dl, 0); // frame and bar, under the text
    const bool mixed = (ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_MixedValue) != 0;
    const bool hoveredAny = ImGui::IsItemHovered(), activeAny = ImGui::IsItemActive();
    for (int c = 0; c < components; ++c) {
        const ImRect& r = frames[c];
        const bool hot = components == 1 ? hoveredAny : ImGui::IsMouseHoveringRect(r.Min, r.Max);
        const ImU32 bg = ImGui::GetColorU32(typing[c] || (activeAny && hot) ? ImGuiCol_FrameBgActive : hot ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg);
        dl->AddRectFilled(r.Min, r.Max, bg, style.FrameRounding);
        if (typing[c] || mixed) continue; // several entities that disagree: no bar for one of them
        const float f = fraction(type, static_cast<const char*>(v) + size * static_cast<size_t>(c), min, max, flags);
        if (f > 0.0f) {
            const ImVec2 inner{r.Min.x + 1.0f, r.Min.y + 1.0f};
            dl->AddRectFilled(inner, {inner.x + (r.GetWidth() - 2.0f) * f, r.Max.y - 1.0f},
                              ImGui::GetColorU32(activeAny && hot ? ImGuiCol_SliderGrabActive : ImGuiCol_SliderGrab, 0.45f), style.FrameRounding);
        }
    }
    split.Merge(dl);
    return changed;
}

template <class T>
bool drag(const char* label, ImGuiDataType type, T* v, int components, float speed, T min, T max, const char* format, ImGuiSliderFlags flags) {
    return keepTyping(label, components, [&] {
        const bool changed = ImGui::DragScalarN(label, type, v, components, speed, min < max ? &min : nullptr, min < max ? &max : nullptr, format, flags);
        if (ImGui::IsItemHovered() && !ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        return changed;
    });
}

} // namespace

void configureNumberFields() { ImGui::GetIO().ConfigDragClickToInputText = true; }

bool SliderFloat(const char* l, float* v, float lo, float hi, const char* f, ImGuiSliderFlags fl) { return slider(l, ImGuiDataType_Float, v, 1, &lo, &hi, f, fl); }
bool SliderFloat2(const char* l, float v[2], float lo, float hi, const char* f, ImGuiSliderFlags fl) { return slider(l, ImGuiDataType_Float, v, 2, &lo, &hi, f, fl); }
bool SliderFloat3(const char* l, float v[3], float lo, float hi, const char* f, ImGuiSliderFlags fl) { return slider(l, ImGuiDataType_Float, v, 3, &lo, &hi, f, fl); }
bool SliderFloat4(const char* l, float v[4], float lo, float hi, const char* f, ImGuiSliderFlags fl) { return slider(l, ImGuiDataType_Float, v, 4, &lo, &hi, f, fl); }
bool SliderInt(const char* l, int* v, int lo, int hi, const char* f, ImGuiSliderFlags fl) { return slider(l, ImGuiDataType_S32, v, 1, &lo, &hi, f, fl); }

bool DragFloat(const char* l, float* v, float s, float lo, float hi, const char* f, ImGuiSliderFlags fl) { return drag(l, ImGuiDataType_Float, v, 1, s, lo, hi, f, fl); }
bool DragFloat2(const char* l, float v[2], float s, float lo, float hi, const char* f, ImGuiSliderFlags fl) { return drag(l, ImGuiDataType_Float, v, 2, s, lo, hi, f, fl); }
bool DragFloat3(const char* l, float v[3], float s, float lo, float hi, const char* f, ImGuiSliderFlags fl) { return drag(l, ImGuiDataType_Float, v, 3, s, lo, hi, f, fl); }
bool DragFloat4(const char* l, float v[4], float s, float lo, float hi, const char* f, ImGuiSliderFlags fl) { return drag(l, ImGuiDataType_Float, v, 4, s, lo, hi, f, fl); }
bool DragInt(const char* l, int* v, float s, int lo, int hi, const char* f, ImGuiSliderFlags fl) { return drag(l, ImGuiDataType_S32, v, 1, s, lo, hi, f, fl); }

} // namespace ui

#include "paint/PixelEditor.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

#include <imgui_stdlib.h>
#include <nlohmann/json.hpp>

#include <engine/assets/AssetManager.hpp>
#include <engine/core/FileNames.hpp>
#include <engine/core/Platform.hpp>

#include "AssetPicker.hpp"
#include <engine/scene/Components.hpp>
#include <engine/scene/Scene.hpp>

#include "AssetPicker.hpp"
#include "EditActions.hpp"
#include "panels/Panels.hpp"

namespace editor {

namespace {

using paint::Canvas;
using paint::kSizes;

constexpr float kZooms[]{0.25f, 0.5f, 1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64};
constexpr size_t kMaxUndoBytes = 192u << 20; // pictures kept for undo, at most

/// A starter palette: greys, then hues light to dark, then skin and earth tones.
constexpr Color kPalette[]{
    {0, 0, 0, 255},       {34, 32, 40, 255},    {70, 68, 80, 255},    {120, 118, 130, 255}, {175, 172, 182, 255}, {255, 255, 255, 255},
    {120, 20, 30, 255},   {200, 40, 50, 255},   {255, 100, 90, 255},  {190, 90, 20, 255},   {245, 150, 40, 255},  {255, 210, 90, 255},
    {250, 240, 150, 255}, {40, 100, 40, 255},   {70, 170, 60, 255},   {160, 220, 90, 255},  {20, 90, 110, 255},   {40, 170, 190, 255},
    {140, 230, 230, 255}, {30, 40, 120, 255},   {60, 90, 220, 255},   {130, 170, 255, 255}, {80, 30, 110, 255},   {150, 70, 200, 255},
    {220, 140, 240, 255}, {200, 60, 140, 255},  {255, 150, 200, 255}, {90, 55, 35, 255},    {150, 100, 60, 255},  {210, 160, 110, 255},
    {240, 200, 160, 255}, {255, 230, 205, 255},
};

bool same(Color a, Color b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; }
ImU32 im(Color c) { return IM_COL32(c.r, c.g, c.b, c.a); }
Color col(const float* f) {
    const auto u = [](float x) { return static_cast<unsigned char>(std::lround(std::clamp(x, 0.0f, 1.0f) * 255.0f)); };
    return {u(f[0]), u(f[1]), u(f[2]), u(f[3])};
}

/// A swatch with the checkerboard under it (alpha shows).
bool swatch(const char* id, Color c, float size, bool outlined) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, {size, size}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = size * 0.5f;
    dl->AddRectFilled(p, {p.x + size, p.y + size}, IM_COL32(200, 200, 205, 255));
    dl->AddRectFilled(p, {p.x + h, p.y + h}, IM_COL32(150, 150, 158, 255));
    dl->AddRectFilled({p.x + h, p.y + h}, {p.x + size, p.y + size}, IM_COL32(150, 150, 158, 255));
    dl->AddRectFilled(p, {p.x + size, p.y + size}, im(c));
    dl->AddRect(p, {p.x + size, p.y + size}, outlined ? IM_COL32(255, 255, 255, 255) : IM_COL32(0, 0, 0, 120), 0.0f, 0, outlined ? 2.0f : 1.0f);
    return clicked;
}

int sizeIndex(int pixels) {
    int best = 0;
    for (int i = 0; i < static_cast<int>(std::size(kSizes)); ++i)
        if (std::abs(kSizes[i] - pixels) < std::abs(kSizes[best] - pixels)) best = i;
    return best;
}

bool sizeCombo(const char* label, int& index) {
    bool changed = false;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5);
    if (ImGui::BeginCombo(label, std::to_string(kSizes[index]).c_str())) {
        for (int i = 0; i < static_cast<int>(std::size(kSizes)); ++i)
            if (ImGui::Selectable(std::to_string(kSizes[i]).c_str(), i == index)) index = i, changed = true;
        ImGui::EndCombo();
    }
    return changed;
}

std::string stemOf(const std::string& key) {
    std::string s = std::filesystem::path(key).stem().string();
    return s.empty() ? std::string("Sprite") : s;
}

std::string safeName(const std::string& name) {
    std::string out;
    for (const char c : name) out += std::isalnum(static_cast<unsigned char>(c)) || c == '-' ? c : '_';
    return out.empty() ? std::string("Sprite") : out;
}

} // namespace

PixelEditor::~PixelEditor() {
    if (!IsWindowReady()) return;
    if (tex_.id) UnloadTexture(tex_);
    if (onionTex_.id) UnloadTexture(onionTex_);
    for (const Texture2D& t : thumbs_) UnloadTexture(t);
}

// ---- the document ---------------------------------------------------------------------------------

void PixelEditor::newPicture(std::string name, int width, int height, Color background) {
    frames_ = {Canvas(width, height, background)};
    cur_ = 0, playing_ = false;
    name_ = std::move(name), key_.clear();
    undo_.clear(), redo_.clear();
    sharp_ = true, dirty_ = true, zoom_ = 0.0f;
    framesChanged();
}

namespace {

std::filesystem::path sidecar(const std::filesystem::path& picture) {
    std::filesystem::path side = picture;
    return side += ".texture.json";
}

} // namespace

bool PixelEditor::open(EditorContext& ctx, const std::string& key) {
    const std::filesystem::path file = ctx.scene.assets().path(key);
    Image img = LoadImage(eng::utf8(file).c_str());
    if (!img.data) return false;
    const bool tooBig = img.width > 4096 || img.height > 4096;
    if (!tooBig) frames_ = {Canvas::fromImage(img)}, cur_ = 0;
    UnloadImage(img);
    if (tooBig) return false;
    name_ = stemOf(key), key_ = key;
    sharp_ = eng::AssetManager::pointFiltered(file);
    playing_ = false;
    // A sheet saved here: its frames again.
    std::ifstream in(sidecar(file));
    const nlohmann::json side = in ? nlohmann::json::parse(in, nullptr, false) : nlohmann::json{};
    if (side.is_object() && side.contains("flipbook") && side["flipbook"].is_object()) {
        const auto& fb = side["flipbook"];
        fps_ = std::clamp(fb.value("fps", fps_), 1, 60);
        split(fb.value("columns", 1), fb.value("rows", 1), fb.value("frames", 0));
    }
    undo_.clear(), redo_.clear();
    dirty_ = false, zoom_ = 0.0f;
    framesChanged();
    dirty_ = false;
    std::erase(recentFiles_, key);
    recentFiles_.insert(recentFiles_.begin(), key);
    if (recentFiles_.size() > 8) recentFiles_.pop_back();
    return true;
}

bool PixelEditor::save(EditorContext& ctx, std::string key) {
    if (key.empty()) key = key_.empty() ? "textures/" + safeName(name_) + ".png" : key_;
    eng::AssetManager& assets = ctx.scene.assets();
    const std::filesystem::path file = assets.path(key);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    int columns = 1, rows = 1;
    const Canvas all = sheet(columns, rows);
    Image img = all.toImage();
    const bool ok = ExportImage(img, eng::utf8(file).c_str());
    nlohmann::json side = nlohmann::json::object();
    if (sharp_) side["filter"] = "point";
    if (frames_.size() > 1) side["flipbook"] = {{"columns", columns}, {"rows", rows}, {"frames", frameCount()}, {"fps", fps_}};
    if (side.empty()) std::filesystem::remove(sidecar(file), ec);
    else std::ofstream(sidecar(file)) << side.dump(2) << "\n";
    if (ok) assets.replaceTexture(key, img);
    UnloadImage(img);
    if (!ok) return false;
    key_ = key, name_ = stemOf(key), dirty_ = false;
    std::erase(recentFiles_, key);
    recentFiles_.insert(recentFiles_.begin(), key);
    return true;
}

void PixelEditor::push() {
    undo_.push_back({frames_, cur_});
    redo_.clear();
    const auto bytes = [](const State& st) {
        size_t n = 0;
        for (const Canvas& c : st.frames) n += c.pixels().size() * sizeof(Color);
        return n;
    };
    size_t total = 0;
    for (const State& st : undo_) total += bytes(st);
    while (undo_.size() > 1 && total > kMaxUndoBytes) total -= bytes(undo_.front()), undo_.erase(undo_.begin());
}

bool PixelEditor::undo() {
    if (undo_.empty()) return false;
    redo_.push_back({std::move(frames_), cur_});
    frames_ = std::move(undo_.back().frames), cur_ = undo_.back().cur;
    undo_.pop_back();
    framesChanged();
    return true;
}

bool PixelEditor::redo() {
    if (redo_.empty()) return false;
    undo_.push_back({std::move(frames_), cur_});
    frames_ = std::move(redo_.back().frames), cur_ = redo_.back().cur;
    redo_.pop_back();
    framesChanged();
    return true;
}

void PixelEditor::live(EditorContext& ctx) {
    if (key_.empty()) return;
    int columns = 1, rows = 1;
    Image img = sheet(columns, rows).toImage();
    ctx.scene.assets().replaceTexture(key_, img); // the level shows it now; the file changes on Save
    UnloadImage(img);
}

// ---- flipbook frames --------------------------------------------------------------------------------

void PixelEditor::setFrame(int f) {
    if (frames_.empty()) return;
    cur_ = std::clamp(f, 0, frameCount() - 1);
    upload_ = onionDirty_ = true;
}

void PixelEditor::addFrame(bool copyThis) {
    push();
    const Canvas made = copyThis ? canvas() : Canvas(canvas().width(), canvas().height());
    frames_.insert(frames_.begin() + cur_ + 1, made);
    ++cur_;
    framesChanged();
}

void PixelEditor::removeFrame() {
    if (frames_.size() < 2) return;
    push();
    frames_.erase(frames_.begin() + cur_);
    cur_ = std::min(cur_, frameCount() - 1);
    framesChanged();
}

void PixelEditor::moveFrame(int by) {
    const int to = cur_ + by;
    if (to < 0 || to >= frameCount()) return;
    push();
    std::swap(frames_[static_cast<size_t>(cur_)], frames_[static_cast<size_t>(to)]);
    cur_ = to;
    framesChanged();
}

Canvas PixelEditor::sheet(int& columns, int& rows) const {
    const int n = frameCount();
    columns = n <= 8 ? n : static_cast<int>(std::ceil(std::sqrt(static_cast<double>(n))));
    rows = (n + columns - 1) / columns;
    const int w = frames_.front().width(), h = frames_.front().height();
    if (n == 1) return frames_.front();
    Canvas out(w * columns, h * rows);
    for (int f = 0; f < n; ++f)
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) out.set((f % columns) * w + x, (f / columns) * h + y, frames_[static_cast<size_t>(f)].at(x, y));
    return out;
}

void PixelEditor::split(int columns, int rows, int count) {
    columns = std::max(columns, 1), rows = std::max(rows, 1);
    const Canvas whole = frames_.size() == 1 ? frames_.front() : sheet(columns, rows); // (several frames: re-cut their sheet)
    const int w = whole.width() / columns, h = whole.height() / rows;
    if (w < 1 || h < 1) return;
    const int n = count > 0 ? std::min(count, columns * rows) : columns * rows;
    std::vector<Canvas> cut;
    for (int f = 0; f < n; ++f) {
        Canvas c(w, h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) c.set(x, y, whole.at((f % columns) * w + x, (f / columns) * h + y));
        cut.push_back(std::move(c));
    }
    frames_ = std::move(cut), cur_ = 0;
    framesChanged();
}

void PixelEditor::remember(Color c) {
    std::erase_if(recent_, [&](Color o) { return same(o, c); });
    recent_.insert(recent_.begin(), c);
    if (recent_.size() > 12) recent_.pop_back();
}

void PixelEditor::fit(ImVec2 area) {
    zoom_ = kZooms[0];
    for (const float z : kZooms)
        if (z * static_cast<float>(canvas().width()) <= area.x * 0.9f && z * static_cast<float>(canvas().height()) <= area.y * 0.9f) zoom_ = z;
    pan_ = {-zoom_ * static_cast<float>(canvas().width()) * 0.5f, -zoom_ * static_cast<float>(canvas().height()) * 0.5f};
}

// ---- the window -----------------------------------------------------------------------------------

void PixelEditor::draw(EditorContext& ctx, bool* open) {
    ImGui::SetNextWindowSize({900, 620}, ImGuiCond_FirstUseEver);
    focused_ = false;
    if (!ImGui::Begin("Pixel Editor", open, ImGuiWindowFlags_MenuBar)) return ImGui::End();
    focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (editor::browseKeyPressed()) editor::browseTo(key_);
    header(ctx);
    if (ImGui::BeginChild("##tools", {ImGui::GetFontSize() * 15.5f, 0}, ImGuiChildFlags_Borders)) toolbox();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginGroup();
    canvasView(ctx);
    frameStrip(ctx);
    ImGui::EndGroup();
    if (focused_) keys(ctx);
    dialogs(ctx);
    ImGui::End();
}

void PixelEditor::header(EditorContext& ctx) {
    if (!ImGui::BeginMenuBar()) return;
    const std::string title = name_ + (dirty_ ? " *" : "") + "###picture";
    if (ImGui::BeginMenu(title.c_str())) {
        if (ImGui::MenuItem("New...", "Ctrl+N")) openNew_ = true;
        if (ImGui::MenuItem("Open...", "Ctrl+O")) openPicker_ = true;
        if (!recentFiles_.empty()) {
            ImGui::SeparatorText("Recent");
            for (const std::string& k : recentFiles_)
                if (ImGui::MenuItem(k.c_str(), nullptr, k == key_)) {
                    open(ctx, k);
                    break;
                }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Save", "Ctrl+S")) save(ctx);
        if (ImGui::MenuItem("Save As...")) openSaveAs_ = true, saveAsName_ = name_;
        ImGui::EndMenu();
    }
    ImGui::SetItemTooltip("%s", key_.empty() ? "Not saved yet: Save puts it in textures/" : key_.c_str());
    editor::browseButton(key_, "##browsePicture");
    if (ImGui::MenuItem("Save")) save(ctx);
    if (ImGui::MenuItem("Resize...")) openResize_ = true, resizeW_ = sizeIndex(canvas().width()), resizeH_ = sizeIndex(canvas().height());
    if (ImGui::MenuItem("Flip")) push(), canvas() = canvas().flipped(true), framesChanged();
    ImGui::SetItemTooltip("Mirror this frame left-right");
    if (ImGui::MenuItem("Split...")) openSplit_ = true;
    ImGui::SetItemTooltip("Cut a sprite sheet into flipbook frames (columns x rows)");
    if (ImGui::MenuItem("Sprite")) {
        // A Sprite material showing the picture (saved first), and a sprite in the level using it.
        if (key_.empty() || dirty_) save(ctx);
        eng::AssetManager& assets = ctx.scene.assets();
        const std::string mat = "materials/" + safeName(name_) + ".mat.json";
        nlohmann::json j = nlohmann::json{{"material", "engine:materials/Sprite.material.glsl"}, {"params", {{"shape", 0}, {"cutoff", 0.5}}}};
        if (std::ifstream in(assets.path(mat)); in) { // keep what was set on it before; refresh the picture and its frames
            const nlohmann::json old = nlohmann::json::parse(in, nullptr, false);
            if (old.is_object() && old.contains("params")) j = old;
        }
        int columns = 1, rows = 1;
        (void)sheet(columns, rows);
        auto& params = j["params"];
        params["picture"] = key_;
        params["columns"] = columns, params["rows"] = rows, params["frames"] = frameCount(), params["fps"] = frameCount() > 1 ? fps_ : 0;
        std::error_code ec;
        std::filesystem::create_directories(assets.path(mat).parent_path(), ec);
        std::ofstream(assets.path(mat)) << j.dump(2) << "\n";
        auto& reg = ctx.scene.registry();
        const entt::entity e = ctx.scene.create(name_);
        auto& t = reg.get<eng::TransformComponent>(e);
        t.position = {0, 1, 0};
        t.scale = {static_cast<float>(canvas().width()) / static_cast<float>(std::max(canvas().height(), 1)), 1, 1}; // its shape
        eng::MeshRenderer mr{assets.model("builtin:quad"), WHITE, mat};
        mr.castShadow = false;
        reg.emplace<eng::MeshRenderer>(e, mr);
        ctx.selection.set(e);
        ctx.actions->commit();
    }
    ImGui::SetItemTooltip("Make a Sprite material with this picture (materials/<name>.mat.json) and put a sprite using it in the level");
    ImGui::Separator();
    ImGui::Checkbox("Sharp pixels", &sharp_);
    ImGui::SetItemTooltip("How the engine draws it: sharp (pixel art) or smooth. Applies on Save");
    ImGui::TextDisabled("%d x %d", canvas().width(), canvas().height());
    ImGui::EndMenuBar();
}

void PixelEditor::toolbox() {
    struct ToolInfo {
        Tool tool;
        const char *name, *keyHint, *tip;
    };
    static constexpr ToolInfo kTools[]{
        {Tool::Pencil, "Pencil", "B", "Paint pixels (Shift+click: a line from the last one)"},
        {Tool::Eraser, "Eraser", "E", "Make pixels transparent"},
        {Tool::Fill, "Fill", "G", "Fill the area of one color"},
        {Tool::Picker, "Picker", "I", "Take a color from the picture (Alt+click with any tool)"},
        {Tool::Line, "Line", "L", "Drag a straight line"},
        {Tool::Rect, "Rect", "U", "Drag a rectangle (Shift or Filled: solid)"},
    };
    ImGui::SeparatorText("Tools");
    const float w = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    for (size_t i = 0; i < std::size(kTools); ++i) {
        const ToolInfo& t = kTools[i];
        const std::string label = std::string(t.name) + " (" + t.keyHint + ")";
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(tool_ == t.tool ? ImGuiCol_ButtonActive : ImGuiCol_Button));
        if (ImGui::Button(label.c_str(), {w, 0})) tool_ = t.tool;
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("%s", t.tip);
        if (i % 2 == 0) ImGui::SameLine();
    }
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderInt("##size", &size_, 1, 16, "Size %d px  ([ ])");
    ImGui::Checkbox("Mirror (M)", &mirror_);
    ImGui::SetItemTooltip("Paint both halves at once, mirrored left-right");
    ImGui::SameLine();
    ImGui::Checkbox("Filled", &filled_);
    ImGui::Checkbox("Grid (Ctrl+G)", &grid_);

    ImGui::SeparatorText("Color");
    const float big = ImGui::GetFrameHeight() * 1.6f;
    if (swatch("##primary", primary_, big, true)) ImGui::OpenPopup("##editPrimary");
    ImGui::SetItemTooltip("Primary (left button). Click to edit");
    ImGui::SameLine();
    if (swatch("##secondary", secondary_, big, false)) ImGui::OpenPopup("##editSecondary");
    ImGui::SetItemTooltip("Secondary (right button). Transparent: right-click erases");
    ImGui::SameLine();
    if (ImGui::Button("Swap (X)")) std::swap(primary_, secondary_);
    for (auto [id, c] : {std::pair{"##editPrimary", &primary_}, std::pair{"##editSecondary", &secondary_}})
        if (ImGui::BeginPopup(id)) {
            float f[4] = {c->r / 255.0f, c->g / 255.0f, c->b / 255.0f, c->a / 255.0f};
            if (ImGui::ColorPicker4("##pick", f, ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf)) *c = col(f);
            ImGui::EndPopup();
        }
    float f[4] = {primary_.r / 255.0f, primary_.g / 255.0f, primary_.b / 255.0f, primary_.a / 255.0f};
    ImGui::SetNextItemWidth(-1);
    if (ImGui::ColorEdit4("##primaryEdit", f, ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_NoSmallPreview | ImGuiColorEditFlags_DisplayHex)) primary_ = col(f);
    ImGui::SetNextItemWidth(-1);
    int alpha = primary_.a;
    if (ImGui::SliderInt("##alpha", &alpha, 0, 255, "Alpha %d")) primary_.a = static_cast<unsigned char>(alpha);

    ImGui::SeparatorText("Palette");
    const float cell = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 5) / 6.0f;
    const auto grid = [&](const Color* colors, size_t n, const char* prefix) {
        for (size_t i = 0; i < n; ++i) {
            ImGui::PushID(static_cast<int>(i));
            (void)swatch(prefix, colors[i], cell, same(colors[i], primary_));
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) primary_ = colors[i];
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) secondary_ = colors[i];
            ImGui::PopID();
            if (i % 6 != 5 && i + 1 < n) ImGui::SameLine();
        }
    };
    grid(kPalette, std::size(kPalette), "##pal");
    ImGui::TextDisabled("L-click primary, R-click 2nd");
    ImGui::Dummy({0, 2});
    if (ImGui::Button("Transparent")) primary_ = {0, 0, 0, 0};
    if (!recent_.empty()) {
        ImGui::SeparatorText("Recent");
        grid(recent_.data(), recent_.size(), "##recent");
    }
}

void PixelEditor::canvasView(EditorContext& ctx) {
    if (!ImGui::BeginChild("##canvas", {0, -(ImGui::GetFrameHeightWithSpacing() * 2.0f + 64.0f)}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove))
        return ImGui::EndChild();
    const ImVec2 area = ImGui::GetContentRegionAvail();
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    if (zoom_ <= 0.0f) fit(area);
    ImGui::InvisibleButton("##paint", {std::max(area.x, 1.0f), std::max(area.y, 1.0f)},
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 centre{corner.x + area.x * 0.5f, corner.y + area.y * 0.5f};
    ImVec2 p0{centre.x + pan_.x, centre.y + pan_.y};

    // zoom at the mouse, pan with the middle button (or Space+drag)
    if (hovered && io.MouseWheel != 0.0f) {
        const auto it = std::ranges::lower_bound(kZooms, zoom_);
        size_t i = static_cast<size_t>(it - std::begin(kZooms));
        if (io.MouseWheel > 0 && i + 1 < std::size(kZooms)) ++i;
        else if (io.MouseWheel < 0 && i > 0) --i;
        const float z = kZooms[i];
        const ImVec2 m = io.MousePos;
        pan_ = {m.x - centre.x - (m.x - p0.x) * z / zoom_, m.y - centre.y - (m.y - p0.y) * z / zoom_};
        zoom_ = z;
        p0 = {centre.x + pan_.x, centre.y + pan_.y};
    }
    const bool panning = (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) ||
                         (ImGui::IsItemActive() && ImGui::IsKeyDown(ImGuiKey_Space) && ImGui::IsMouseDragging(ImGuiMouseButton_Left));
    if (panning) pan_.x += io.MouseDelta.x, pan_.y += io.MouseDelta.y, p0 = {centre.x + pan_.x, centre.y + pan_.y};
    const ImVec2 p1{p0.x + zoom_ * static_cast<float>(canvas().width()), p0.y + zoom_ * static_cast<float>(canvas().height())};
    const int mx = static_cast<int>(std::floor((io.MousePos.x - p0.x) / zoom_)), my = static_cast<int>(std::floor((io.MousePos.y - p0.y) / zoom_));

    // painting
    const bool spaceDrag = ImGui::IsKeyDown(ImGuiKey_Space);
    const bool startL = hovered && !spaceDrag && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    const bool startR = hovered && !spaceDrag && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
    if ((startL || startR) && !stroking_) {
        button_ = startL ? 0 : 1;
        const Color c = tool_ == Tool::Eraser ? Color{0, 0, 0, 0} : button_ == 0 ? primary_ : secondary_;
        if (io.KeyAlt || tool_ == Tool::Picker) {
            if (canvas().inside(mx, my)) (button_ == 0 ? primary_ : secondary_) = canvas().at(mx, my), remember(canvas().at(mx, my));
        } else if (tool_ == Tool::Fill) {
            push();
            if (canvas().fill(mx, my, c, mirror_)) touched(), remember(c), live(ctx);
            else undo_.pop_back();
        } else {
            push();
            stroking_ = true;
            startX_ = mx, startY_ = my;
            if (tool_ == Tool::Pencil || tool_ == Tool::Eraser) {
                if (io.KeyShift && lastX_ >= 0) canvas().line(lastX_, lastY_, mx, my, size_, c, mirror_);
                else canvas().dab(mx, my, size_, c, mirror_);
                touched();
            }
            lastX_ = mx, lastY_ = my;
        }
    }
    if (stroking_) {
        const bool down = ImGui::IsMouseDown(button_ == 0 ? ImGuiMouseButton_Left : ImGuiMouseButton_Right);
        const Color c = tool_ == Tool::Eraser ? Color{0, 0, 0, 0} : button_ == 0 ? primary_ : secondary_;
        if (tool_ == Tool::Pencil || tool_ == Tool::Eraser) {
            if (mx != lastX_ || my != lastY_) canvas().line(lastX_, lastY_, mx, my, size_, c, mirror_), lastX_ = mx, lastY_ = my, touched();
        } else { // line / rectangle: a preview until let go
            shown_ = canvas();
            if (tool_ == Tool::Line) shown_.line(startX_, startY_, mx, my, size_, c, mirror_);
            else shown_.rect(startX_, startY_, mx, my, size_, c, filled_ || io.KeyShift, mirror_);
            previewing_ = upload_ = true;
        }
        if (!down) {
            stroking_ = false;
            if (previewing_) canvas() = std::move(shown_), previewing_ = false, touched(), lastX_ = mx, lastY_ = my;
            if (!undo_.empty() && undo_.back() == State{frames_, cur_}) undo_.pop_back(); // nothing changed
            thumbsDirty_ = onionDirty_ = true;
            remember(c);
            live(ctx);
        }
    }

    // playback: step through the frames at the FPS (any paint stroke stops it)
    if (playing_ && frameCount() > 1) {
        if (stroking_) playing_ = false;
        playClock_ += io.DeltaTime;
        if (playClock_ >= 1.0f / static_cast<float>(fps_)) playClock_ = 0.0f, setFrame((cur_ + 1) % frameCount());
    }
    // onion skin: the frame before (reddish) and after (greenish), faint, under this one
    if (onion_ && onionDirty_ && frameCount() > 1) {
        Canvas onion(canvas().width(), canvas().height());
        const auto ghost = [&](const Canvas& from, Color tint, float strength) {
            for (int y = 0; y < onion.height(); ++y)
                for (int x = 0; x < onion.width(); ++x)
                    if (const Color c = from.at(x, y); c.a > 0 && onion.at(x, y).a == 0)
                        onion.set(x, y, {static_cast<unsigned char>((c.r + tint.r) / 2), static_cast<unsigned char>((c.g + tint.g) / 2),
                                         static_cast<unsigned char>((c.b + tint.b) / 2), static_cast<unsigned char>(static_cast<float>(c.a) * strength)});
        };
        ghost(frames_[static_cast<size_t>((cur_ + frameCount() - 1) % frameCount())], {255, 80, 80, 255}, 0.4f);
        if (frameCount() > 2) ghost(frames_[static_cast<size_t>((cur_ + 1) % frameCount())], {80, 255, 120, 255}, 0.25f);
        if (onionTex_.id && (onionTex_.width != onion.width() || onionTex_.height != onion.height())) UnloadTexture(onionTex_), onionTex_ = {};
        if (!onionTex_.id) {
            Image img = onion.toImage();
            onionTex_ = LoadTextureFromImage(img);
            UnloadImage(img);
            SetTextureFilter(onionTex_, TEXTURE_FILTER_POINT);
        } else {
            UpdateTexture(onionTex_, onion.pixels().data());
        }
    }
    onionDirty_ = onionDirty_ && !onion_; // made (or not wanted yet: make it when it's turned on)

    // the picture as a texture (sharp), on a checkerboard
    const Canvas& pic = previewing_ ? shown_ : canvas();
    if (upload_ || !tex_.id) {
        if (tex_.id && (tex_.width != pic.width() || tex_.height != pic.height())) UnloadTexture(tex_), tex_ = {};
        if (!tex_.id) {
            Image img = pic.toImage();
            tex_ = LoadTextureFromImage(img);
            UnloadImage(img);
            SetTextureFilter(tex_, TEXTURE_FILTER_POINT);
        } else {
            UpdateTexture(tex_, pic.pixels().data());
        }
        upload_ = false;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(corner, {corner.x + area.x, corner.y + area.y}, true);
    dl->AddRectFilled(corner, {corner.x + area.x, corner.y + area.y}, IM_COL32(38, 38, 44, 255));
    const ImVec2 c0{std::max(p0.x, corner.x), std::max(p0.y, corner.y)}, c1{std::min(p1.x, corner.x + area.x), std::min(p1.y, corner.y + area.y)};
    constexpr float kChecker = 8.0f;
    dl->AddRectFilled(c0, c1, IM_COL32(205, 205, 210, 255));
    for (float y = std::floor((c0.y - p0.y) / kChecker) * kChecker + p0.y; y < c1.y; y += kChecker)
        for (float x = std::floor((c0.x - p0.x) / kChecker) * kChecker + p0.x; x < c1.x; x += kChecker)
            if ((static_cast<int>(std::lround((x - p0.x) / kChecker)) + static_cast<int>(std::lround((y - p0.y) / kChecker))) % 2)
                dl->AddRectFilled({std::max(x, c0.x), std::max(y, c0.y)}, {std::min(x + kChecker, c1.x), std::min(y + kChecker, c1.y)}, IM_COL32(160, 160, 168, 255));
    if (onion_ && frameCount() > 1 && onionTex_.id && !playing_) dl->AddImage(static_cast<ImTextureID>(onionTex_.id), p0, p1);
    dl->AddImage(static_cast<ImTextureID>(tex_.id), p0, p1);
    if (grid_ && zoom_ >= 6.0f) {
        const ImU32 line = IM_COL32(0, 0, 0, 70);
        for (int x = 0; x <= canvas().width(); ++x) dl->AddLine({p0.x + x * zoom_, c0.y}, {p0.x + x * zoom_, c1.y}, line);
        for (int y = 0; y <= canvas().height(); ++y) dl->AddLine({c0.x, p0.y + y * zoom_}, {c1.x, p0.y + y * zoom_}, line);
    }
    dl->AddRect({p0.x - 1, p0.y - 1}, {p1.x + 1, p1.y + 1}, IM_COL32(0, 0, 0, 200));
    if (hovered && canvas().inside(mx, my)) { // the brush's footprint
        const int s = tool_ == Tool::Pencil || tool_ == Tool::Eraser || tool_ == Tool::Line ? size_ : 1;
        const int lo = -(s - 1) / 2, hi = s / 2;
        const ImVec2 a{p0.x + (mx + lo) * zoom_, p0.y + (my + lo) * zoom_}, b{p0.x + (mx + hi + 1) * zoom_, p0.y + (my + hi + 1) * zoom_};
        dl->AddRect(a, b, IM_COL32(255, 255, 255, 220), 0.0f, 0, 1.5f);
        dl->AddRect({a.x - 1, a.y - 1}, {b.x + 1, b.y + 1}, IM_COL32(0, 0, 0, 160));
        if (mirror_) {
            const float mxr = static_cast<float>(canvas().width() - 1 - mx);
            dl->AddRect({p0.x + (mxr - hi) * zoom_, a.y}, {p0.x + (mxr - lo + 1) * zoom_, b.y}, IM_COL32(255, 255, 255, 110));
        }
    }
    if (mirror_) dl->AddLine({(p0.x + p1.x) * 0.5f, c0.y}, {(p0.x + p1.x) * 0.5f, c1.y}, IM_COL32(255, 160, 40, 120));
    // status, bottom-left
    char status[128];
    const Color under = canvas().at(mx, my);
    if (canvas().inside(mx, my)) std::snprintf(status, sizeof status, "%d, %d   #%02X%02X%02X  alpha %d   %gx", mx, my, under.r, under.g, under.b, under.a, zoom_);
    else std::snprintf(status, sizeof status, "%d x %d   %gx   wheel zoom, middle-drag pan, F fit", canvas().width(), canvas().height(), zoom_);
    dl->AddText({corner.x + 6, corner.y + area.y - ImGui::GetFontSize() - 4}, IM_COL32(220, 220, 225, 230), status);
    dl->PopClipRect();
    ImGui::EndChild();
}

// The frames under the canvas: thumbnails (click one), and the flipbook's buttons.
void PixelEditor::frameStrip(EditorContext& ctx) {
    if (thumbsDirty_) { // a texture per frame, for the thumbnails
        for (const Texture2D& t : thumbs_) UnloadTexture(t);
        thumbs_.clear();
        for (const Canvas& c : frames_) {
            Image img = c.toImage();
            thumbs_.push_back(LoadTextureFromImage(img));
            UnloadImage(img);
            SetTextureFilter(thumbs_.back(), TEXTURE_FILTER_POINT);
        }
        thumbsDirty_ = false;
    }
    const auto button = [](const char* label, const char* tip) {
        const bool clicked = ImGui::SmallButton(label);
        ImGui::SetItemTooltip("%s", tip);
        ImGui::SameLine();
        return clicked;
    };
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Frame %d / %d", cur_ + 1, frameCount());
    ImGui::SameLine();
    if (button("+ New", "N: a blank frame after this one")) addFrame(false);
    if (button("Duplicate", "D: a copy of this frame after it")) addFrame(true);
    ImGui::BeginDisabled(frameCount() < 2);
    if (button("Delete", "Remove this frame")) removeFrame();
    if (button("<", "Move this frame earlier")) moveFrame(-1);
    if (button(">", "Move this frame later")) moveFrame(1);
    if (button(playing_ ? "Stop" : "Play", "P: play the frames at the FPS")) playing_ = !playing_, playClock_ = 0.0f;
    ImGui::EndDisabled();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
    ImGui::SliderInt("FPS", &fps_, 1, 30);
    ImGui::SetItemTooltip("Frames per second: the preview, and the Sprite material it makes");
    ImGui::SameLine();
    if (ImGui::Checkbox("Onion skin (O)", &onion_)) onionDirty_ = true;
    ImGui::SetItemTooltip("Show the frame before (red) and after (green), faint, under this one");
    if (ImGui::BeginChild("##frames", {0, 64.0f + ImGui::GetStyle().ScrollbarSize}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        const float h = 56.0f;
        const float w = h * static_cast<float>(canvas().width()) / static_cast<float>(std::max(canvas().height(), 1));
        for (int f = 0; f < frameCount(); ++f) {
            ImGui::PushID(f);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("##thumb", {w, h})) setFrame(f), playing_ = false;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(at, {at.x + w, at.y + h}, IM_COL32(180, 180, 186, 255));
            if (static_cast<size_t>(f) < thumbs_.size()) dl->AddImage(static_cast<ImTextureID>(thumbs_[static_cast<size_t>(f)].id), at, {at.x + w, at.y + h});
            dl->AddRect(at, {at.x + w, at.y + h}, f == cur_ ? IM_COL32(255, 160, 40, 255) : IM_COL32(0, 0, 0, 120), 0.0f, 0, f == cur_ ? 2.5f : 1.0f);
            const std::string n = std::to_string(f + 1);
            dl->AddText({at.x + 3, at.y + 2}, IM_COL32(20, 20, 24, 255), n.c_str());
            ImGui::PopID();
            ImGui::SameLine();
        }
        ImGui::NewLine();
    }
    ImGui::EndChild();
    (void)ctx;
}

void PixelEditor::keys(EditorContext& ctx) {
    if (ImGui::GetIO().WantTextInput) return;
    const ImGuiIO& io = ImGui::GetIO();
    const bool ctrl = io.KeyCtrl, shift = io.KeyShift, alt = io.KeyAlt;
    const auto key = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
    if (ctrl) {
        if (key(ImGuiKey_Z)) shift ? redo() : undo();
        if (key(ImGuiKey_Y)) redo();
        if (key(ImGuiKey_S)) save(ctx);
        if (key(ImGuiKey_N)) openNew_ = true;
        if (key(ImGuiKey_O)) openPicker_ = true;
        if (key(ImGuiKey_G)) grid_ = !grid_;
        return;
    }
    if (alt) return;
    if (key(ImGuiKey_B)) tool_ = Tool::Pencil;
    if (key(ImGuiKey_E)) tool_ = Tool::Eraser;
    if (key(ImGuiKey_G)) tool_ = Tool::Fill;
    if (key(ImGuiKey_I)) tool_ = Tool::Picker;
    if (key(ImGuiKey_L)) tool_ = Tool::Line;
    if (key(ImGuiKey_U)) tool_ = Tool::Rect;
    if (key(ImGuiKey_M)) mirror_ = !mirror_;
    if (key(ImGuiKey_X)) std::swap(primary_, secondary_);
    if (key(ImGuiKey_F)) zoom_ = 0.0f; // fit on the next frame
    if (key(ImGuiKey_N)) addFrame(false);
    if (key(ImGuiKey_D)) addFrame(true);
    if (key(ImGuiKey_Comma)) setFrame(cur_ == 0 ? frameCount() - 1 : cur_ - 1), playing_ = false;
    if (key(ImGuiKey_Period)) setFrame((cur_ + 1) % frameCount()), playing_ = false;
    if (key(ImGuiKey_P) && frameCount() > 1) playing_ = !playing_, playClock_ = 0.0f;
    if (key(ImGuiKey_O)) onion_ = !onion_, onionDirty_ = true;
    if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) size_ = std::max(size_ - 1, 1);
    if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) size_ = std::min(size_ + 1, 16);
    (void)shift;
}

void PixelEditor::dialogs(EditorContext& ctx) {
    if (std::exchange(openNew_, false)) ImGui::OpenPopup("New Picture");
    if (std::exchange(openResize_, false)) ImGui::OpenPopup("Resize Picture");
    if (std::exchange(openSaveAs_, false)) ImGui::OpenPopup("Save Picture As");
    if (std::exchange(openPicker_, false)) pickKey_ = key_, ImGui::OpenPopup("##openPicture");
    if (std::exchange(openSplit_, false)) ImGui::OpenPopup("Split into Frames");
    if (ImGui::BeginPopupModal("Split into Frames", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
        ImGui::InputInt("Columns", &splitCols_);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
        ImGui::InputInt("Rows", &splitRows_);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
        ImGui::InputInt("Frames", &splitCount_);
        ImGui::SetItemTooltip("How many cells are frames (0: all), counting left to right, top to bottom");
        splitCols_ = std::clamp(splitCols_, 1, 64), splitRows_ = std::clamp(splitRows_, 1, 64), splitCount_ = std::clamp(splitCount_, 0, 4096);
        int columns = 1, rows = 1;
        const Canvas whole = sheet(columns, rows);
        ImGui::TextDisabled("%d x %d px frames", whole.width() / splitCols_, whole.height() / splitRows_);
        if (ImGui::Button("Split")) {
            push();
            split(splitCols_, splitRows_, splitCount_);
            zoom_ = 0.0f;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    if (ImGui::BeginPopupModal("New Picture", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
        ImGui::InputText("Name", &newName_);
        sizeCombo("Width", newW_);
        ImGui::SameLine();
        sizeCombo("Height", newH_);
        ImGui::SameLine();
        if (ImGui::SmallButton("Square")) newH_ = newW_;
        static constexpr const char* kBackgrounds[]{"Transparent", "White", "Primary color"};
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10);
        ImGui::Combo("Background", &newBackground_, kBackgrounds, 3);
        if (dirty_) ImGui::TextColored({1, 0.8f, 0.4f, 1}, "The current picture has unsaved changes: they'll be lost");
        if (ImGui::Button("Create") || ImGui::IsKeyPressed(ImGuiKey_Enter)) {
            const Color bg = newBackground_ == 0 ? Color{0, 0, 0, 0} : newBackground_ == 1 ? WHITE : primary_;
            newPicture(safeName(newName_), kSizes[newW_], kSizes[newH_], bg);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopupModal("Resize Picture", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        sizeCombo("Width", resizeW_);
        ImGui::SameLine();
        sizeCombo("Height", resizeH_);
        if (ImGui::RadioButton("Scale the pixels", resizeScale_)) resizeScale_ = true;
        ImGui::SetItemTooltip("Stretch or shrink the picture (stays sharp)");
        ImGui::SameLine();
        if (ImGui::RadioButton("Crop / extend", !resizeScale_)) resizeScale_ = false;
        ImGui::SetItemTooltip("Keep the pixels where they are (top-left); new space is transparent");
        if (ImGui::Button("Resize")) {
            push();
            for (Canvas& c : frames_) // every frame: they stay the same size
                c = resizeScale_ ? c.scaled(kSizes[resizeW_], kSizes[resizeH_]) : c.resized(kSizes[resizeW_], kSizes[resizeH_]);
            framesChanged(), zoom_ = 0.0f;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopupModal("Save Picture As", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
        ImGui::InputText("Name", &saveAsName_);
        ImGui::TextDisabled("textures/%s.png", safeName(saveAsName_).c_str());
        if (ImGui::Button("Save") || ImGui::IsKeyPressed(ImGuiKey_Enter)) {
            save(ctx, "textures/" + safeName(saveAsName_) + ".png");
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    static constexpr AssetKind kPictures[]{AssetKind::Picture};
    if (assetPickerPopup("##openPicture", pickKey_, {.kinds = kPictures, .engineContent = false}, ctx.scene.assets()) && !pickKey_.empty())
        if (!open(ctx, pickKey_)) TraceLog(LOG_WARNING, "EDITOR: couldn't open %s as a picture (or it's over 4096 px)", pickKey_.c_str());
}

} // namespace editor

#include "../ui/NumberFields.hpp"
#include "panels/ContentBrowser.hpp"
#include "../ModelMaterial.hpp"
#include "../EditorExtensions.hpp"
#include "../NameCheck.hpp"
#include <engine/core/Profiler.hpp>
#include <engine/assets/Gltf.hpp>
#include <engine/scene/Cloud.hpp>
#include <engine/scene/Effect.hpp>
#include <engine/scene/Particles.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/core/Platform.hpp>

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <fstream>

#include <imgui.h>

#include <engine/scene/Sequence.hpp>
#include <raylib.h>

#include <engine/assets/AssetManager.hpp>
#include <engine/render/MaterialLibrary.hpp>

#include "code/Languages.hpp"
#include "panels/Panels.hpp"

namespace fs = std::filesystem;

namespace {

constexpr float kTileDefault = 76.0f, kTileMin = 40.0f, kTileMax = 220.0f;
constexpr double kRescanSeconds = 1.0; // pick up files changed outside the editor

ImU32 colorOf(AssetKind k) {
    switch (k) {
    case AssetKind::Folder: return IM_COL32(200, 160, 70, 255);
    case AssetKind::Scene: return IM_COL32(80, 150, 230, 255);
    case AssetKind::Prefab: return IM_COL32(90, 190, 140, 255);
    case AssetKind::Script: return IM_COL32(190, 110, 220, 255);
    case AssetKind::ShaderSource: return IM_COL32(150, 200, 90, 255);
    case AssetKind::MasterMaterial: return IM_COL32(60, 200, 170, 255);
    case AssetKind::MaterialInstance: return IM_COL32(130, 225, 200, 255);
    case AssetKind::Model3D: return IM_COL32(230, 130, 70, 255);
    case AssetKind::Picture: return IM_COL32(220, 90, 120, 255);
    case AssetKind::Audio: return IM_COL32(80, 190, 200, 255);
    case AssetKind::Sequence: return IM_COL32(240, 200, 60, 255);
    case AssetKind::Other: return IM_COL32(120, 120, 120, 255);
    }
    return 0;
}

std::string lowered(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

/// Text clipped to `width` with an ellipsis.
float textWidth(const std::string& text, float size) { return ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x; }

/// Text clipped to `width` at font `size`, with an ellipsis.
std::string fit(const std::string& text, float width, float size) {
    if (textWidth(text, size) <= width) return text;
    std::string s = text;
    while (!s.empty() && textWidth(s + "...", size) > width) s.pop_back();
    return s + "...";
}

void openExternally(const fs::path& p) { OpenURL(("file://" + p.string()).c_str()); }

} // namespace

void ContentBrowser::setRoot(fs::path assets, fs::path trash) {
    root_ = std::move(assets);
    trash_ = std::move(trash);
    engine_ = eng::engineContentDir();
    current_ = root_;
    filter_.fill('\0');
    status_.clear();
    dirty_ = true;
}

void ContentBrowser::navigate(fs::path dir) {
    current_ = std::move(dir);
    dirty_ = true;
}

bool ContentBrowser::reveal(std::string_view key) {
    std::error_code ec;
    const fs::path asPath = eng::fromUtf8(key);
    const fs::path p = key.starts_with("engine:") ? engine_ / eng::fromUtf8(key.substr(7)) : asPath.is_absolute() ? asPath : root_ / asPath;
    if (key.empty() || key.starts_with("builtin:") || !fs::is_regular_file(p, ec)) {
        status_ = key.starts_with("builtin:") ? std::string(key) + " is built in (no file)" : "Not found: " + std::string(key);
        return false;
    }
    filter_.fill('\0');
    navigate(p.parent_path());
    selected_ = p, scrollTo_ = true, status_.clear();
    return true;
}

bool ContentBrowser::inEngine(const fs::path& p) const {
    const auto rel = fs::relative(p, engine_);
    return !rel.empty() && *rel.begin() != "..";
}

const fs::path& ContentBrowser::baseOf(const fs::path& p) const { return inEngine(p) ? engine_ : root_; }

std::string ContentBrowser::relative(const fs::path& p) const {
    if (inEngine(p)) return "engine:" + eng::utf8Generic(fs::relative(p, engine_));
    return eng::utf8Generic(fs::relative(p, root_));
}

void ContentBrowser::scan() {
    ENG_PROFILE("Browser: Scan Files");
    const auto started = std::chrono::steady_clock::now();
    if (dirty_) folders_.clear(); // something here changed: the tree too
    items_.clear();
    std::error_code ec;
    if (!fs::is_directory(current_, ec)) current_ = root_;

    const std::string filter = lowered(filter_.data());
    auto add = [&](const fs::directory_entry& e) {
        const std::string name = e.path().filename().string();
        if (name.starts_with('.') || name.ends_with(".tmp")) return;
        if (!filter.empty() && lowered(name).find(filter) == std::string::npos) return;
        items_.push_back({e.path(), name, kindOf(e.path(), e.is_directory())});
    };
    if (filter.empty()) {
        for (const auto& e : fs::directory_iterator(current_, ec)) add(e);
    } else { // searching looks through the whole project
        for (const auto& e : fs::recursive_directory_iterator(root_, ec))
            if (items_.size() < 500) add(e);
    }
    std::ranges::sort(items_, [](const Item& a, const Item& b) {
        if ((a.kind == AssetKind::Folder) != (b.kind == AssetKind::Folder)) return a.kind == AssetKind::Folder;
        return lowered(a.name) < lowered(b.name);
    });
    dirty_ = false;
    lastScan_ = ImGui::GetTime();
    scanTook_ = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
}

const std::vector<fs::path>& ContentBrowser::folders(const fs::path& dir) {
    Folder& f = folders_[eng::utf8(dir)];
    const double now = ImGui::GetTime();
    if (f.read >= 0.0 && (readOne_ || now - f.read < kRescanSeconds)) return f.children;
    readOne_ = f.read >= 0.0; // never seen: now, whatever else was read
    f.read = now;
    f.children.clear();
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (e.is_directory(ec) && !e.path().filename().string().starts_with('.')) f.children.push_back(e.path());
    std::ranges::sort(f.children);
    return f.children;
}

void ContentBrowser::drawTree(const fs::path& dir) {
    const std::vector<fs::path> children = folders(dir); // a copy: opening one below may add to the map
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (children.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
    if (dir == current_) flags |= ImGuiTreeNodeFlags_Selected;
    if (dir == root_) flags |= ImGuiTreeNodeFlags_DefaultOpen;

    if (dir == engine_) flags |= ImGuiTreeNodeFlags_DefaultOpen;
    const std::string label = dir == root_ ? "assets" : dir == engine_ ? "engine" : dir.filename().string();
    const bool open = ImGui::TreeNodeEx(eng::utf8(dir).c_str(), flags, "%s", label.c_str());
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) navigate(dir);
    if (open) {
        for (const auto& c : children) drawTree(c);
        ImGui::TreePop();
    }
}

void ContentBrowser::drawBar() {
    const fs::path& base = baseOf(current_);
    ImGui::BeginDisabled(current_ == base);
    if (ImGui::ArrowButton("##up", ImGuiDir_Up)) navigate(current_.parent_path());
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Up one folder");

    // Breadcrumb: assets > scripts > lib
    ImGui::SameLine();
    fs::path walk = base;
    if (ImGui::SmallButton(&base == &engine_ ? "engine" : "assets")) navigate(base);
    for (const auto& part : fs::relative(current_, base)) {
        if (part == ".") continue;
        walk /= part;
        ImGui::SameLine(0, 2);
        ImGui::TextDisabled(">");
        ImGui::SameLine(0, 2);
        ImGui::PushID(eng::utf8(walk).c_str());
        if (ImGui::SmallButton(eng::utf8(part).c_str())) navigate(walk);
        ImGui::PopID();
    }

    ImGui::SameLine();
    if (ImGui::SmallButton("+ Script")) ask(Ask::NewScript);
    ImGui::SetItemTooltip("New Swag script in assets/scripts, opened in the code editor");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x * 0.3f));
    if (ImGui::InputTextWithHint("##filter", "Search all assets", filter_.data(), filter_.size())) dirty_ = true;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f);
    ui::SliderFloat("##zoom", &tile_, kTileMin, kTileMax, "Zoom %.0f");
    ImGui::SetItemTooltip("Tile size (or Ctrl + mouse wheel over the files)");
    if (!status_.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", status_.c_str());
    }
}

void ContentBrowser::open(EditorContext& ctx, const Item& item) {
    switch (item.kind) {
    case AssetKind::Folder: navigate(item.path); break;
    case AssetKind::Scene: ctx.openScene(item.path); break;
    case AssetKind::Prefab: ctx.openPrefab(item.path); break;
    case AssetKind::Model3D: ctx.placeAsset(relative(item.path), {0, 0, 0}); break;
    case AssetKind::MaterialInstance: ctx.editMaterial(relative(item.path)); break;
    case AssetKind::Sequence:
        if (ctx.openSequence) ctx.openSequence(relative(item.path));
        break;
    default:
        if (const auto* opener = editor::extensions::assetOpener(item.name)) { // a plugin's asset type
            opener->open(ctx, relative(item.path));
            break;
        }
        if ((item.name.ends_with(eng::Effect::kExtension) || item.name.ends_with(eng::CloudEffect::kExtension)) && ctx.editEffect) {
            ctx.editEffect(relative(item.path));
            break;
        }
        // Scripts, shaders and other text: the code editor (or your external one, per Settings).
        if (code::isCodeFile(item.path)) ctx.openCode(item.path, 0);
        else openExternally(item.path); // images in a viewer, sounds in a player...
    }
}

void ContentBrowser::itemMenu(EditorContext& ctx, const Item& item) {
    if (!ImGui::BeginPopupContextItem()) return;
    if (ImGui::MenuItem(item.kind == AssetKind::Scene    ? "Open Scene"
                        : item.kind == AssetKind::Folder ? "Open Folder"
                        : item.kind == AssetKind::Prefab ? "Edit Prefab"
                        : item.kind == AssetKind::Model3D ? "Place in Scene"
                                                          : "Open"))
        open(ctx, item);
    if (item.kind == AssetKind::Prefab && ImGui::MenuItem("Place in Scene")) ctx.placeAsset(relative(item.path), {0, 0, 0});
    if (item.kind == AssetKind::MasterMaterial && ImGui::MenuItem("Create Material Instance")) {
        const fs::path dir = inEngine(item.path) ? root_ / "materials" : item.path.parent_path();
        std::string stem = item.name.substr(0, item.name.size() - std::string_view(".material.glsl").size());
        const fs::path file = freeName(dir, stem + "_Inst.mat.json");
        const bool ok = ctx.materials && ctx.materials->createInstance(relative(file), relative(item.path));
        status_ = ok ? "Created " + relative(file) : "Couldn't create the instance";
        if (ok) ctx.editMaterial(relative(file));
        dirty_ = true;
    }
    if (item.kind == AssetKind::MasterMaterial && ImGui::MenuItem("Preview in Material Panel")) ctx.editMaterial(relative(item.path));
    if (item.kind != AssetKind::Folder && code::isCodeFile(item.path) && ImGui::MenuItem("Edit as Text")) ctx.openCode(item.path, 0);
    if (item.kind != AssetKind::Folder && ImGui::MenuItem("Open in Default App")) openExternally(item.path);
    if (ImGui::MenuItem("Show in File Manager")) openExternally(item.path.parent_path());
    if (ImGui::MenuItem("Copy Path")) SetClipboardText(relative(item.path).c_str());
    if (!inEngine(item.path)) { // engine content is shared by every project: no renaming it away
        ImGui::Separator();
        if (ImGui::MenuItem("Rename...", "F2")) ask(Ask::Rename, item.path);
        if (ImGui::MenuItem("Delete...", "Del")) ask(Ask::Delete, item.path);
    }
    ImGui::EndPopup();
}

void ContentBrowser::drawTiles(EditorContext& ctx) {
    if (const ImGuiIO& io = ImGui::GetIO(); io.KeyCtrl && io.MouseWheel != 0.0f && ImGui::IsWindowHovered())
        tile_ = std::clamp(tile_ * (io.MouseWheel > 0 ? 1.1f : 1.0f / 1.1f), kTileMin, kTileMax);
    const ImGuiStyle& style = ImGui::GetStyle();
    // Names at half the UI text size (at the default zoom); everything scales with the zoom slider.
    const float kTile = tile_, zoom = tile_ / kTileDefault, fontSize = ImGui::GetFontSize();
    const float nameSize = fontSize * 0.5f * zoom, labelSize = std::min(fontSize, fontSize * 0.75f * zoom);
    const ImVec2 size{kTile, kTile + nameSize + style.ItemInnerSpacing.y};
    ImFont* font = ImGui::GetFont();
    const int columns = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + style.ItemSpacing.x) /
                                                     (size.x + style.ItemSpacing.x)));
    const Item* toOpen = nullptr;
    int column = 0;
    for (const Item& item : items_) {
        ImGui::PushID(eng::utf8(item.path).c_str());
        if (column++ % columns != 0) ImGui::SameLine();

        ImGui::InvisibleButton("##tile", size);
        const bool hovered = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked() || ImGui::IsItemClicked(ImGuiMouseButton_Right)) selected_ = item.path;
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) toOpen = &item;
        if (hovered) ImGui::SetTooltip("%s", relative(item.path).c_str());

        if (item.kind != AssetKind::Folder && ImGui::BeginDragDropSource()) {
            const std::string rel = relative(item.path);
            ImGui::SetDragDropPayload(kAssetPayload, rel.c_str(), rel.size() + 1);
            ImGui::Text("%s %s", labelOf(item.kind), item.name.c_str());
            ImGui::EndDragDropSource();
        }
        itemMenu(ctx, item);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 a = ImGui::GetItemRectMin();
        if (item.path == selected_) dl->AddRectFilled(a, {a.x + size.x, a.y + size.y}, ImGui::GetColorU32(ImGuiCol_Header), 4.0f);
        if (item.path == selected_ && scrollTo_) ImGui::SetScrollHereY(0.5f), scrollTo_ = false;
        if (hovered) dl->AddRectFilled(a, {a.x + size.x, a.y + size.y}, ImGui::GetColorU32(ImGuiCol_HeaderHovered), 4.0f);
        const float pad = 10.0f;
        const ImVec2 iconA{a.x + pad, a.y + pad}, iconB{a.x + kTile - pad, a.y + kTile - pad};
        dl->AddRectFilled(iconA, iconB, colorOf(item.kind), 6.0f);
        const char* label = labelOf(item.kind);
        const ImVec2 ls = font->CalcTextSizeA(labelSize, FLT_MAX, 0.0f, label);
        dl->AddText(font, labelSize, {(iconA.x + iconB.x - ls.x) * 0.5f, (iconA.y + iconB.y - ls.y) * 0.5f}, IM_COL32(20, 20, 24, 255), label);
        const std::string name = fit(item.name, size.x - 4.0f, nameSize);
        const float nameW = textWidth(name, nameSize);
        dl->AddText(font, nameSize, {a.x + (size.x - nameW) * 0.5f, a.y + kTile}, ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
        ImGui::PopID();
    }
    if (items_.empty()) ImGui::TextDisabled(filter_[0] ? "Nothing matches" : "Empty folder: right-click to create, or drop files on the window");
    // Keys on the selected tile while the browser has focus (and no field is being typed in).
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput && !selected_.empty()) {
        const auto it = std::ranges::find_if(items_, [&](const Item& i) { return i.path == selected_; });
        if (it != items_.end()) {
            if (ImGui::IsKeyPressed(ImGuiKey_F2, false) && !inEngine(it->path)) ask(Ask::Rename, it->path);
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && !inEngine(it->path)) ask(Ask::Delete, it->path);
            if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) toOpen = &*it;
        }
    }
    if (toOpen) open(ctx, *toOpen); // after the loop: opening a folder rescans items_

    if (ImGui::BeginPopupContextWindow("##folderMenu", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
        if (ImGui::MenuItem("New Folder...")) ask(Ask::NewFolder);
        if (ImGui::MenuItem("New Script...")) ask(Ask::NewScript);
        if (ImGui::MenuItem("New Scene...")) ask(Ask::NewScene);
        if (ImGui::MenuItem("New Material...")) ask(Ask::NewMaterial);
        if (ImGui::MenuItem("New Material Instance...")) ask(Ask::NewInstance);
        if (ImGui::MenuItem("New Post Effect...")) ask(Ask::NewPostEffect);
        if (ImGui::MenuItem("New Sequence...")) ask(Ask::NewSequence);
        if (ImGui::MenuItem("New Particle System...")) ask(Ask::NewEffect);
        ImGui::SetItemTooltip("Emitters played together (sprites and clouds): world.effect(\"<file>.fx.json\", x, y, z)");
        ImGui::SetItemTooltip("Parameters of MasterLit (the procedural master material) to tweak");
        ImGui::Separator();
        if (ImGui::MenuItem("Show in File Manager")) openExternally(current_);
        if (ImGui::MenuItem("Refresh")) dirty_ = true;
        ImGui::EndPopup();
    }
}

void ContentBrowser::ask(Ask what, fs::path target) {
    ask_ = what;
    target_ = std::move(target);
    openAsk_ = true;
    name_.fill('\0');
    const std::string start = what == Ask::Rename ? target_.filename().string() : "";
    std::copy_n(start.begin(), std::min(start.size(), name_.size() - 1), name_.begin());
}

void ContentBrowser::apply(EditorContext& ctx, const std::string& name) {
    std::error_code ec;
    switch (ask_) {
    case Ask::NewFolder: fs::create_directories(freeName(current_, name), ec); break;
    case Ask::NewScript: { // scripts only run from assets/scripts: put it there unless we're already inside
        const fs::path scripts = root_ / "scripts";
        const auto rel = fs::relative(current_, scripts, ec);
        const bool inside = !ec && !rel.empty() && *rel.begin() != "..";
        if (const fs::path path = templates::newScript(inside ? current_ : scripts, name); !path.empty()) {
            if (!inside) navigate(scripts);
            ctx.openCode(path, 0);
        } else ec = std::make_error_code(std::errc::io_error);
        break;
    }
    case Ask::NewScene: {
        const std::string file = name.ends_with(".scene.json") ? name : name + ".scene.json";
        std::ofstream(freeName(current_, file)) << templates::kScene;
        break;
    }
    case Ask::NewMaterial: {
        const std::string file = name.ends_with(".material.glsl") ? name : name + ".material.glsl";
        const fs::path path = freeName(current_, file);
        std::ofstream(path) << eng::material::materialTemplate();
        ctx.openCode(path, 0);
        break;
    }
    case Ask::NewEffect: { // starts as sparks in a puff of smoke
        const std::string file = name.ends_with(eng::Effect::kExtension) ? name : name + eng::Effect::kExtension;
        const fs::path path = freeName(current_, file);
        eng::Effect fx;
        if (auto sparks = eng::particles::preset("Sparks"))
            fx.emitters.push_back(eng::EffectEmitter::sprites("Sparks", eng::particles::oneShot(*sparks)));
        fx.emitters.push_back(eng::EffectEmitter::puffs("Smoke", eng::clouds::get(ctx.scene.assets(), "engine:effects/Smoke.cloud.json").value_or(eng::CloudEffect{})));
        if (!fx.save(path)) ec = std::make_error_code(std::errc::io_error);
        else if (ctx.editEffect) ctx.editEffect(relative(path));
        break;
    }
    case Ask::NewSequence: {
        const std::string file = name.ends_with(".sequence.json") ? name : name + ".sequence.json";
        const fs::path path = freeName(current_, file);
        if (!eng::seq::save(eng::seq::Sequence{}, path)) ec = std::make_error_code(std::errc::io_error);
        else if (ctx.openSequence) ctx.openSequence(relative(path));
        break;
    }
    case Ask::NewPostEffect: {
        const std::string file = name.ends_with(".post.glsl") ? name : name + ".post.glsl";
        const fs::path path = freeName(current_, file);
        std::ofstream(path) << eng::material::postTemplate();
        ctx.openCode(path, 0);
        break;
    }
    case Ask::NewInstance: {
        const std::string file = name.ends_with(".mat.json") ? name : name + ".mat.json";
        const std::string key = relative(freeName(current_, file));
        if (ctx.materials && ctx.materials->createInstance(key, eng::material::kDefaultMaterial)) ctx.editMaterial(key);
        else ec = std::make_error_code(std::errc::io_error);
        break;
    }
    case Ask::Rename:
        if (fs::exists(target_.parent_path() / name, ec)) ec = std::make_error_code(std::errc::file_exists);
        else fs::rename(target_, target_.parent_path() / name, ec);
        break;
    case Ask::Delete: {
        // To the project's trash, not gone: <project>/.engine/trash/<time>-<name>
        const auto stamp = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        fs::create_directories(trash_, ec);
        fs::rename(target_, trash_ / (std::to_string(stamp) + "-" + target_.filename().string()), ec);
        if (!ec && current_.string().starts_with(target_.string())) current_ = target_.parent_path();
        break;
    }
    case Ask::None: break;
    }
    status_ = ec ? "Couldn't do that: " + ec.message() : (ask_ == Ask::Delete ? "Moved to .engine/trash" : "");
    dirty_ = true;
}

void ContentBrowser::drawPopups(EditorContext& ctx) {
    if (openAsk_) {
        ImGui::OpenPopup(ask_ == Ask::Delete ? "Delete Asset" : "Asset Name");
        openAsk_ = false;
    }
    if (ImGui::BeginPopupModal("Delete Asset", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Delete %s?", relative(target_).c_str());
        ImGui::TextDisabled("It goes to %s, so you can get it back.", relative(trash_.parent_path()).c_str());
        if (ImGui::Button("Delete")) {
            apply(ctx, {});
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopupModal("Asset Name", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        static constexpr const char* kTitle[] = {"", "New folder", "New script", "New scene", "Rename", "", "New material", "New material instance (of MasterLit)"};
        ImGui::TextUnformatted(kTitle[static_cast<int>(ask_)]);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("##name", name_.data(), name_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        const std::string name = name_.data();
        const bool valid = editor::portableName(name);
        ImGui::BeginDisabled(!valid);
        const bool ok = ImGui::Button("OK") || (enter && valid);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ok) {
            apply(ctx, name);
            ImGui::CloseCurrentPopup();
        } else if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void ContentBrowser::importFiles(const std::vector<std::string>& paths) {
    int copied = 0;
    std::string badName; // a file that copies fine here but can't exist on another OS
    std::string missing; // a glTF whose .bin wasn't beside it
    for (const std::string& src : paths) {
        std::error_code ec;
        const fs::path from = eng::fromUtf8(src);
        const fs::path to = freeName(current_, eng::utf8(from.filename()));
        fs::copy(from, to, fs::copy_options::recursive, ec);
        if (ec) continue;
        ++copied;
        for (const eng::gltf::External& x : eng::gltf::externalFiles(from)) { // a .gltf's .bin and textures come along
            const fs::path need = from.parent_path() / eng::fromUtf8(x.path), there = to.parent_path() / eng::fromUtf8(x.path);
            if (fs::exists(there, ec) || !fs::exists(need, ec)) continue;
            fs::create_directories(there.parent_path(), ec);
            fs::copy(need, there, ec);
        }
        if (const std::string key = relative(to); !key.empty()) (void)editor::modelMaterial(root_, key); // a glTF's look: <model>.mat.json
        if (const std::string why = eng::gltf::problem(to); !why.empty() && missing.empty()) missing = "'" + eng::utf8(to.filename()) + "' is " + why;
        if (!badName.empty()) continue;
        const std::string name = eng::utf8(to.filename());
        if (const auto problem = eng::files::nameProblem(name); !problem.empty()) badName = "'" + name + "': " + std::string(problem);
        else if (const auto inner = eng::files::audit(to); !inner.empty()) badName = "'" + name + "/" + inner[0].path + "': " + inner[0].problem;
    }
    status_ = "Imported " + std::to_string(copied) + " of " + std::to_string(paths.size()) + " into " +
              (current_ == root_ ? "assets" : relative(current_));
    if (!badName.empty()) status_ += ". Rename " + badName;
    if (!missing.empty()) status_ += ". " + missing;
    dirty_ = true;
}

void ContentBrowser::draw(EditorContext& ctx, bool* open) {
    focused_ = false;
    if (!*open) return;
    if (!ImGui::Begin("Content Browser", open)) return ImGui::End();
    focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (root_.empty()) {
        ImGui::TextDisabled("No project open");
        return ImGui::End();
    }
    // Looking again for files changed outside the editor may take 1% of the time at most (a search reads the whole project).
    if (dirty_ || ImGui::GetTime() - lastScan_ > std::max(kRescanSeconds, scanTook_ * 100.0)) scan();
    readOne_ = false;

    drawBar();
    ImGui::Separator();
    if (ImGui::BeginTable("##browser", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("tree", ImGuiTableColumnFlags_WidthFixed, 170.0f);
        ImGui::TableSetupColumn("files", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextColumn();
        ImGui::BeginChild("##tree");
        {
            ENG_PROFILE("Browser: Folders");
            drawTree(root_);
            drawTree(engine_);
        }
        ImGui::EndChild();
        ImGui::TableNextColumn();
        ImGui::BeginChild("##files", {}, 0, ImGui::GetIO().KeyCtrl ? ImGuiWindowFlags_NoScrollWithMouse : 0); // Ctrl+wheel zooms
        {
            ENG_PROFILE("Browser: Tiles");
            drawTiles(ctx);
        }
        ImGui::EndChild();
        ImGui::EndTable();
    }
    drawPopups(ctx);
    ImGui::End();
}

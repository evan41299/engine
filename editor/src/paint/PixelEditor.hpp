#pragma once
// The Pixel Editor window (Window > Pixel Editor, or Paint mode, Shift+4): pixel art with alpha for
// sprites and textures.
//
//   Picture menu (Blender's image menu): New (name, size, background), Open (any picture in the
//   project), the recent ones; Save (Ctrl+S, to textures/<name>.png), Save As, Resize (scale the
//   pixels or crop / extend the canvas), Sprite (a Sprite material using it, and a sprite in the level).
//   Sharp Pixels: point filtering in the engine (a `<file>.texture.json` sidecar), on for new pictures.
//
//   Tools: B pencil, E eraser, G fill, I color picker (Alt+click with any tool), L line, U rectangle
//   (Shift: filled). Left button paints the primary color, right the secondary (transparent to start:
//   right-click erases). Shift+click draws a line from the last point. [ ] brush size, M mirror
//   (left-right symmetry), X swap colors, Ctrl+Z / Ctrl+Y undo / redo, wheel zooms at the mouse,
//   middle-drag (or Space+drag) pans, F fits, # grid (Ctrl+G). Each finished stroke shows in the level
//   live (the file changes on Save).
//
//   Flipbooks: a strip of frames under the canvas (click to pick one). N new frame, D duplicate, , / .
//   previous / next, P play at the FPS, O onion skin (the frame before, faint, under this one). Several
//   frames save as one sprite sheet (a row, or a grid past 8), with columns, rows, frame count and FPS in
//   its sidecar, so it opens as frames again; Sprite makes a material that plays it. Split turns any
//   sheet into frames.
#include <string>
#include <vector>

#include <imgui.h>
#include <raylib.h>

#include "paint/PixelCanvas.hpp"

struct EditorContext;

namespace editor {

class PixelEditor {
public:
    ~PixelEditor();
    /// The window; call every frame while it's open.
    void draw(EditorContext& ctx, bool* open);
    /// It has the keyboard (the editor's own shortcuts stand aside).
    [[nodiscard]] bool focused() const noexcept { return focused_; }

    // The document, also for tests and scripts of the editor:
    void newPicture(std::string name, int width, int height, Color background = {0, 0, 0, 0});
    bool open(EditorContext& ctx, const std::string& key);
    /// Writes the PNG (and its filter sidecar) and updates the texture in the level. Empty key: its own
    /// (textures/<name>.png for a new picture).
    bool save(EditorContext& ctx, std::string key = {});
    [[nodiscard]] paint::Canvas& canvas() noexcept { return frames_[static_cast<size_t>(cur_)]; } // the frame being painted
    // Flipbook frames (all the same size).
    [[nodiscard]] int frameCount() const noexcept { return static_cast<int>(frames_.size()); }
    [[nodiscard]] int frame() const noexcept { return cur_; }
    void setFrame(int f);
    void addFrame(bool copyThis);  // after this one: blank, or a copy
    void removeFrame();
    void moveFrame(int by);        // earlier (-1) / later (+1) in the order
    /// The frames laid out as one sheet (a row up to 8, else a grid), and its layout.
    [[nodiscard]] paint::Canvas sheet(int& columns, int& rows) const;
    /// Cuts the picture into `columns` x `rows` frames (the first `count`; 0: all).
    void split(int columns, int rows, int count = 0);
    [[nodiscard]] int fps() const noexcept { return fps_; }
    [[nodiscard]] const std::string& key() const noexcept { return key_; }
    [[nodiscard]] bool dirty() const noexcept { return dirty_; }
    void push(); // an undo step (before a change)
    bool undo();
    bool redo();
    void setSharp(bool on) { sharp_ = on; }

private:
    enum class Tool { Pencil, Eraser, Fill, Picker, Line, Rect };

    void header(EditorContext& ctx);
    void toolbox();
    void canvasView(EditorContext& ctx);
    void keys(EditorContext& ctx);
    void dialogs(EditorContext& ctx);
    void live(EditorContext& ctx); // the level's copy of the texture follows the edit
    void fit(ImVec2 area);
    void remember(Color c);        // recent colors
    void touched() { dirty_ = true, upload_ = true; }

    struct State {
        std::vector<paint::Canvas> frames;
        int cur = 0;
        [[nodiscard]] bool operator==(const State& o) const { return cur == o.cur && frames == o.frames; }
    };
    std::vector<paint::Canvas> frames_{paint::Canvas{32, 32}};
    int cur_ = 0;
    paint::Canvas shown_;          // canvas_ plus a line / rectangle being dragged
    std::string name_ = "Sprite", key_;
    bool dirty_ = false, sharp_ = true, focused_ = false;
    std::vector<State> undo_, redo_;
    std::vector<std::string> recentFiles_;

    Tool tool_ = Tool::Pencil;
    int size_ = 1;
    bool mirror_ = false, filled_ = false, grid_ = true;
    Color primary_{20, 20, 28, 255}, secondary_{0, 0, 0, 0};
    std::vector<Color> recent_;

    // flipbook
    int fps_ = 8;
    bool playing_ = false, onion_ = false, thumbsDirty_ = true, onionDirty_ = true;
    float playClock_ = 0.0f;
    std::vector<Texture2D> thumbs_;
    Texture2D onionTex_{};
    void frameStrip(EditorContext& ctx);
    void framesChanged() { thumbsDirty_ = onionDirty_ = true, touched(); }

    // view
    float zoom_ = 0.0f; // screen pixels per picture pixel (0: fit on the next frame)
    ImVec2 pan_{};      // picture's top-left from the canvas area's centre
    Texture2D tex_{};
    bool upload_ = true;
    // a stroke in progress
    bool stroking_ = false, previewing_ = false;
    int button_ = 0, startX_ = 0, startY_ = 0, lastX_ = -1, lastY_ = -1;

    // dialogs
    std::string newName_ = "Sprite";
    int newW_ = 3, newH_ = 3, newBackground_ = 0, resizeW_ = 3, resizeH_ = 3; // indices into paint::kSizes
    bool resizeScale_ = false, openNew_ = false, openResize_ = false, openSaveAs_ = false, openPicker_ = false, openSplit_ = false;
    int splitCols_ = 4, splitRows_ = 1, splitCount_ = 0;
    std::string saveAsName_, pickKey_;
};

} // namespace editor

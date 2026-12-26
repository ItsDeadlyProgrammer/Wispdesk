#pragma once
#include "layer.h"
#include "preview.h"
#include <shellapi.h>

// The program a window belongs to: an exe path, or "shell:AppsFolder\<id>" for Store apps.
std::wstring programOf(HWND window);
std::vector<HWND> appWindows();

class Dock {
public:
    Dock(HINSTANCE instance, Config& config, const std::vector<Screen>& screens);
    void refresh();
    void redraw() { if (layer_.visible()) draw(); }
    // While something moves, the main loop asks for one frame per screen refresh.
    bool animating() const { return animating_; }
    void frame();
    // Shows or hides an auto-hiding dock depending on where the pointer is.
    void trackPointer(const std::vector<Screen>& screens);

private:
    struct Entry {
        std::wstring item, name;
        std::unique_ptr<Gdiplus::Bitmap> icon;
        std::vector<HWND> windows;
        bool pinned = false, ready = false;
        float center = 0, size = 0, shift = 0, lift = 0;  // shift and lift: how far it still is from its place
        mutable float nameWidth = 0;
    };
    LRESULT handle(UINT message, WPARAM w, LPARAM l, bool& handled);
    LONG floorLine() const;
    void animate();
    const std::wstring& programFor(HWND window);
    void showEdges();
    void moveTo(size_t screen);
    void trackPreview(POINT pointer);
    void layout();
    void draw();
    int hit(int x) const;
    void click(size_t index);
    void menu(size_t index);
    void drag(float x, float y);
    void drop();
    void addFiles(HDROP files);
    std::vector<std::wstring> pinnedItems() const;
    void setItems(std::vector<std::wstring> items);

    Config& config_;
    Layer layer_;
    // One dock serves all monitors: it comes to the one whose bottom edge the pointer touches. An invisible row of pixels there notices that.
    std::vector<Screen> screens_;
    std::vector<std::unique_ptr<Layer>> edges_;
    size_t at_ = 0;
    const Screen& screen() const { return screens_[at_]; }
    Preview preview_;
    std::wstring hovered_, dismissed_;
    ULONGLONG hoveredAt_ = 0, leftAt_ = 0;
    struct Known { std::wstring program; DWORD process; ULONGLONG at; };
    std::map<HWND, Known> known_;
    std::vector<std::wstring> requested_;
    std::vector<Entry> entries_;
    std::wstring held_;  // the icon being dragged
    int pressed_ = -1, heldFrom_ = 0;
    float pressX_ = 0, pressY_ = 0, restLeft_ = 0, restStep_ = 1;
    RECT area_{};
    LONG base_ = 0;
    static constexpr float kNowhere = -1e9f;
    float scale_ = 1, pointer_ = kNowhere, target_ = kNowhere, amount_ = 0, slide_ = 0;
    bool tracking_ = false, wanted_ = true, animating_ = false;
    LONGLONG lastFrame_ = 0;
};

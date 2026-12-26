#pragma once
#include "layer.h"
#include <dwmapi.h>

// Live pictures of an app's windows, above its icon in the dock. Windows draws them itself, so they take no memory here.
class Preview {
public:
    explicit Preview(HINSTANCE instance);
    ~Preview();
    Preview(const Preview&) = delete;
    void show(const std::vector<HWND>& windows, Gdiplus::Bitmap* icon, int center, int bottom, const RECT& screen, float scale);
    void hide();
    bool visible() const { return !cards_.empty(); }
    const RECT& area() const { return area_; }
    const Gdiplus::Bitmap* icon() const { return icon_; }
    const std::vector<HWND>& windows() const { return windows_; }

private:
    struct Card { HWND window; HTHUMBNAIL picture; std::wstring title; RECT box; };
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT message, WPARAM w, LPARAM l);
    void clear();
    void paint();
    RECT cross(const Card& card) const;
    int hit(POINT at) const;

    HWND window_ = nullptr;
    std::vector<Card> cards_;
    std::vector<HWND> windows_;
    Gdiplus::Bitmap* icon_ = nullptr;
    RECT area_{};
    float scale_ = 1;
    int hovered_ = -1;
    bool onCross_ = false;
};

void bringForward(HWND window);

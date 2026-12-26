#pragma once
#include "app.h"
#include <objidl.h>
#include <algorithm>
#include <functional>
#include <memory>
namespace Gdiplus { using std::max; using std::min; }
#include <gdiplus.h>

struct Theme {
    Gdiplus::Color bar, panel, card, text, dim, accent, line;
};
// Dark glass, coloured by the current picture.
Theme currentTheme();
void darkTitleBar(HWND window);

// A borderless, per-pixel transparent window. Its pixels live in the compositor, not in this process, so an idle layer costs almost nothing.
class Layer {
public:
    using Handler = std::function<LRESULT(UINT, WPARAM, LPARAM, bool& handled)>;

    Layer(HINSTANCE instance, const wchar_t* className, DWORD extraStyle = 0, bool topmost = true);
    ~Layer();
    Layer(const Layer&) = delete;

    HWND window() const { return window_; }
    void onMessage(Handler handler) { handler_ = std::move(handler); }
    void paint(const RECT& screenRect, const std::function<void(Gdiplus::Graphics&)>& draw, const std::function<void(BYTE*)>& finish = nullptr, const std::function<void(BYTE*)>& begin = nullptr);
    // Keeps the drawing surface between frames while something is moving.
    void keepSurface(bool keep);
    void setOpacity(BYTE opacity);
    void focus();
    void hide() { ShowWindow(window_, SW_HIDE); }
    bool visible() const { return IsWindowVisible(window_); }

private:
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    void release();
    HWND window_ = nullptr;
    HDC memory_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ previous_ = nullptr;
    void* bits_ = nullptr;
    SIZE size_{};
    bool keep_ = false;
    BYTE opacity_ = 255;
    Handler handler_;
};

void fillRound(Gdiplus::Graphics& g, const Gdiplus::RectF& area, float radius, const Gdiplus::Color& fill, const Gdiplus::Color* outline = nullptr);
void drawText(Gdiplus::Graphics& g, const std::wstring& text, const Gdiplus::RectF& area, float size, const Gdiplus::Color& color, bool bold = false,
              Gdiplus::StringAlignment align = Gdiplus::StringAlignmentNear);
// Symbols come from the icon font that ships with Windows 10 and 11.
void drawSymbol(Gdiplus::Graphics& g, wchar_t symbol, const Gdiplus::RectF& area, float size, const Gdiplus::Color& color);
float textWidth(const std::wstring& text, float size, bool bold = false);

// Icon of a program path or a "shell:AppsFolder\..." name.
std::unique_ptr<Gdiplus::Bitmap> loadIcon(const std::wstring& item, int size);
std::wstring itemName(const std::wstring& item);
// `wait` is for processes that end right afterwards.
void openItem(const std::wstring& item, bool wait = false);

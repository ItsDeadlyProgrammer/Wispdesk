#pragma once
#include "app.h"
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

// Draws the text for the desktop clock and stats, and owns the small readout window on the taskbar.
class Panel {
public:
    explicit Panel(HINSTANCE instance);
    ~Panel();
    Panel(const Panel&) = delete;

    // Returns false when nothing changed since the last call.
    bool desktop(const MonitorInfo& monitor, const Config& config, const Stats& stats, Overlay& overlay);
    void showTaskbar(const Stats& stats);
    void hideTaskbar();

private:
    struct Line {
        std::wstring text;
        float size;
        DWRITE_FONT_WEIGHT weight;
        float opacity;
    };
    void draw(HDC memory, const std::vector<Line>& lines, SIZE size, float scale, bool shadow, D2D1_COLOR_F color);

    HINSTANCE instance_;
    HWND window_ = nullptr;
    std::wstring lastDesktop_;
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
};

#include "clock.h"
#include <cwctype>

using namespace Gdiplus;

namespace {
std::wstring format(const SYSTEMTIME& t, const wchar_t* pattern) {
    wchar_t text[64] = L"";
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &t, pattern, text, 64, nullptr);
    CharUpperW(text);
    return text;
}
std::wstring digits(const SYSTEMTIME& t) {
    wchar_t text[32] = L"";
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS | TIME_NOTIMEMARKER, &t, nullptr, text, 32);
    return text;
}

// Draws a line of text as outlines, spaced and scaled to an exact height, centred on x. Returns its width.
float line(Graphics& g, const std::wstring& text, const wchar_t* face, int weight, float x, float top, float height, float spacing, const Brush& brush, float widest = 0) {
    FontFamily wanted(face), fallback(L"Segoe UI");
    const FontFamily& family = wanted.IsAvailable() ? wanted : fallback;
    GraphicsPath path(FillModeWinding);  // some letters are built from overlapping shapes
    float at = 0;
    constexpr float em = 200;
    for (wchar_t c : text) {
        GraphicsPath glyph;
        glyph.AddString(&c, 1, &family, weight, em, PointF(0, 0), StringFormat::GenericTypographic());
        RectF box;
        glyph.GetBounds(&box);
        if (glyph.GetPointCount() == 0) { at += em * 0.30f; continue; }
        Matrix move;
        move.Translate(at - box.X, 0);
        glyph.Transform(&move);
        path.AddPath(&glyph, FALSE);
        at += box.Width + em * (0.055f + spacing);
    }
    RectF box;
    path.GetBounds(&box);
    if (box.Height <= 0) return 0;
    float scale = height / box.Height;
    if (widest > 0) scale = std::min(scale, widest / box.Width);
    Matrix fit;
    fit.Translate(x - box.Width * scale / 2, top + (height - box.Height * scale) / 2);
    fit.Scale(scale, scale);
    fit.Translate(-box.X, -box.Y);
    path.Transform(&fit);
    g.FillPath(&brush, &path);
    return box.Width * scale;
}
}

void drawClockFace(Graphics& g, const RectF& a, int style, const Color& ink, const Color& accent, const SYSTEMTIME& t) {
    SolidBrush main(ink), soft(Color(190, ink.GetR(), ink.GetG(), ink.GetB())), spark(accent);
    const float cx = a.X + a.Width / 2, h = a.Height;
    if (style == 1) {
        // Editorial: the day as a headline
        line(g, format(t, L"dddd"), L"Georgia", FontStyleRegular, cx, a.Y + h * 0.14f, h * 0.27f, 0.16f, main, a.Width * 0.94f);
        line(g, format(t, L"d MMMM yyyy"), L"Segoe UI Semibold", FontStyleRegular, cx, a.Y + h * 0.53f, h * 0.070f, 0.14f, soft);
        const float wide = line(g, digits(t), L"Georgia", FontStyleRegular, cx, a.Y + h * 0.73f, h * 0.115f, 0.05f, main), y = a.Y + h * 0.787f, gap = h * 0.10f, rule = a.Width * 0.18f;
        Pen pen(Color(120, ink.GetR(), ink.GetG(), ink.GetB()), std::max(1.f, h * 0.005f));
        g.DrawLine(&pen, cx - wide / 2 - gap - rule, y, cx - wide / 2 - gap, y);
        g.DrawLine(&pen, cx + wide / 2 + gap, y, cx + wide / 2 + gap + rule, y);
    } else if (style == 2) {
        // Monument: huge figures for the landscape to stand in front of
        line(g, format(t, L"dddd  d MMMM"), L"Segoe UI Semibold", FontStyleRegular, cx, a.Y + h * 0.05f, h * 0.050f, 0.16f, main);
        line(g, digits(t), L"Bahnschrift", FontStyleBold, cx, a.Y + h * 0.19f, h * 0.76f, 0.02f, main, a.Width * 0.96f);
    } else {
        // Thin: light and quiet
        line(g, digits(t), L"Segoe UI Light", FontStyleRegular, cx, a.Y + h * 0.20f, h * 0.36f, 0.05f, main, a.Width * 0.92f);
        line(g, format(t, L"dddd  d MMMM"), L"Segoe UI Semibold", FontStyleRegular, cx, a.Y + h * 0.71f, h * 0.062f, 0.20f, soft, a.Width * 0.96f);
        g.FillEllipse(&spark, cx - h * 0.014f, a.Y + h * 0.87f, h * 0.028f, h * 0.028f);
    }
}

DeskClock::DeskClock(HINSTANCE instance, const RECT& screen) : layer_(instance, L"WispdeskClock", WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, false), screen_(screen) {}

void DeskClock::draw(int style) {
    const Look& look = currentLook();
    RECT area = clockArea(look, {screen_.right - screen_.left, screen_.bottom - screen_.top});
    if (IsRectEmpty(&area)) return;
    const int width = area.right - area.left, height = area.bottom - area.top;
    const auto mask = look.depth ? clockMask(width, height) : std::vector<BYTE>();
    OffsetRect(&area, screen_.left, screen_.top);
    layer_.paint(area, [&](Graphics& g) {
        SYSTEMTIME now;
        GetLocalTime(&now);
        const Color accent(255, GetRValue(look.accent), GetGValue(look.accent), GetBValue(look.accent)), ink = look.brightClock ? Color(238, 255, 255, 255) : Color(225, 22, 20, 24);
        drawClockFace(g, RectF(0, 0, (float)width, (float)height), style < 0 ? look.clockStyle : style, ink, accent, now);
    }, [&](BYTE* pixels) {
        if (mask.size() != (size_t)width * height) return;
        for (size_t i = 0; i < mask.size(); i++) if (mask[i]) for (int c = 0; c < 4; c++) pixels[i * 4 + c] = (BYTE)(pixels[i * 4 + c] * (255 - mask[i]) / 255);
    });
}

void DeskClock::refresh(int style, bool force) {
    SYSTEMTIME now;
    GetLocalTime(&now);
    if (force || now.wMinute != drawnMinute_) {
        drawnMinute_ = now.wMinute;
        draw(style);
    }
    place();
}

void DeskClock::place() {
    // "Show desktop" lifts the desktop above the other windows, so the clock always goes directly on top of it.
    HWND previous = nullptr;
    bool placed = false;  // several monitors have a clock each, and all of them belong here
    for (HWND w = GetTopWindow(nullptr); w; w = GetWindow(w, GW_HWNDNEXT)) {
        if (!IsWindowVisible(w)) continue;
        wchar_t name[32] = L"";
        GetClassNameW(w, name, 32);
        if (!wcscmp(name, L"Progman") || !wcscmp(name, L"WorkerW")) {
            if (placed) return;
            const bool lifted = GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOPMOST;
            if (!lifted && previous && (GetWindowLongPtrW(previous, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
                // Nothing ordinary is above the desktop. Going up and straight down again lands just below the always-on-top windows.
                SetWindowPos(layer_.window(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                previous = HWND_NOTOPMOST;
            }
            SetWindowPos(layer_.window(), previous ? previous : HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            return;
        }
        placed = !wcscmp(name, L"WispdeskClock") && (placed || w == layer_.window());
        previous = w;
    }
}

#include "preview.h"
#include <windowsx.h>

using namespace Gdiplus;

namespace {
constexpr float kWidth = 224, kPicture = 132, kTitle = 32, kEdge = 10;
}

void bringForward(HWND window) {
    if (IsIconic(window)) ShowWindowAsync(window, SW_RESTORE);
    SetForegroundWindow(window);
}

Preview::Preview(HINSTANCE instance) {
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.hInstance = instance;
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.lpszClassName = L"WispdeskPreview";
    RegisterClassW(&c);
    // Windows can only place its live pictures on an ordinary window, not on a transparent layer.
    window_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, c.lpszClassName, kAppName, WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
    const int round = 2;
    DwmSetWindowAttribute(window_, 33 /* rounded corners, Windows 11 */, &round, sizeof(round));
}

Preview::~Preview() {
    clear();
    SetWindowLongPtrW(window_, GWLP_USERDATA, 0);
    DestroyWindow(window_);
}

void Preview::clear() {
    for (auto& card : cards_) if (card.picture) DwmUnregisterThumbnail(card.picture);
    cards_.clear();
    windows_.clear();
    hovered_ = -1;
    onCross_ = false;
}

void Preview::hide() {
    clear();
    ShowWindow(window_, SW_HIDE);
}

void Preview::show(const std::vector<HWND>& windows, Bitmap* icon, int center, int bottom, const RECT& screen, float scale) {
    clear();
    windows_ = windows;
    icon_ = icon;
    scale_ = scale;
    // Many windows share the width of the screen; those that would become too small to recognise are left out.
    const float room = (screen.right - screen.left) / scale - 40;
    const int count = std::min((int)windows.size(), std::max(1, (int)((room - kEdge) / (120 + kEdge))));
    const float width = std::min(kWidth, (room - kEdge) / count - kEdge), height = kPicture * width / kWidth;
    const LONG w = (LONG)((count * (width + kEdge) + kEdge) * scale), h = (LONG)((height + kTitle + kEdge) * scale);
    const LONG x = std::clamp((LONG)center - w / 2, screen.left + 8, std::max(screen.left + 8, screen.right - w - 8));
    area_ = {x, bottom - h, x + w, bottom};
    SetWindowPos(window_, HWND_TOPMOST, x, bottom - h, w, h, SWP_NOACTIVATE | SWP_NOREDRAW);
    for (int i = 0; i < count; i++) {
        const LONG left = (LONG)((kEdge + i * (width + kEdge)) * scale);
        Card card{windows[i], nullptr, L"", {left, 0, left + (LONG)(width * scale), h}};
        wchar_t title[200] = L"";
        GetWindowTextW(windows[i], title, 200);
        card.title = title;
        SIZE size{};
        // A minimised window has no current picture; its icon is drawn instead.
        if (!IsIconic(windows[i]) && SUCCEEDED(DwmRegisterThumbnail(window_, windows[i], &card.picture)) && SUCCEEDED(DwmQueryThumbnailSourceSize(card.picture, &size)) && size.cx > 0 && size.cy > 0) {
            const float bw = width * scale, bh = height * scale, fit = std::min(bw / size.cx, bh / size.cy), tw = size.cx * fit, th = size.cy * fit;
            DWM_THUMBNAIL_PROPERTIES p{};
            p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE;
            p.fVisible = TRUE;
            p.rcDestination = {(LONG)(left + (bw - tw) / 2), (LONG)(kTitle * scale + (bh - th) / 2), (LONG)(left + (bw + tw) / 2), (LONG)(kTitle * scale + (bh + th) / 2)};
            DwmUpdateThumbnailProperties(card.picture, &p);
        }
        cards_.push_back(std::move(card));
    }
    ShowWindow(window_, SW_SHOWNOACTIVATE);
    InvalidateRect(window_, nullptr, FALSE);
    UpdateWindow(window_);
}

RECT Preview::cross(const Card& card) const {
    const LONG size = (LONG)(22 * scale_), top = (LONG)(5 * scale_);
    return {card.box.right - size, top, card.box.right, top + size};
}

int Preview::hit(POINT at) const {
    for (size_t i = 0; i < cards_.size(); i++) if (PtInRect(&cards_[i].box, at)) return (int)i;
    return -1;
}

void Preview::paint() {
    PAINTSTRUCT ps;
    HDC screen = BeginPaint(window_, &ps);
    const int w = area_.right - area_.left, h = area_.bottom - area_.top;
    const float s = scale_;
    const Theme theme = currentTheme();
    Bitmap buffer(w, h, PixelFormat32bppPARGB);
    {
        Graphics g(&buffer);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        g.Clear(Color(255, theme.panel.GetR(), theme.panel.GetG(), theme.panel.GetB()));
        for (size_t i = 0; i < cards_.size(); i++) {
            const Card& card = cards_[i];
            const float x = (float)card.box.left, width = (float)(card.box.right - card.box.left);
            if ((int)i == hovered_) fillRound(g, {x - 5 * s, 3 * s, width + 10 * s, h - 6 * s}, 8 * s, theme.card);
            drawText(g, card.title, {x + 2 * s, 0, width - 28 * s, kTitle * s}, 12 * s, theme.text);
            const RECT c = cross(card);
            if ((int)i == hovered_) {
                const RectF box((float)c.left, (float)c.top, (float)(c.right - c.left), (float)(c.bottom - c.top));
                if (onCross_) fillRound(g, box, 5 * s, Color(255, 196, 43, 28));
                drawSymbol(g, 0xE8BB, box, 9 * s, theme.text);
            }
            if (!card.picture && icon_) {
                const float size = 56 * s, room = h - kTitle * s - kEdge * s;
                g.DrawImage(icon_, RectF(x + (width - size) / 2, kTitle * s + (room - size) / 2, size, size), 0, 0, (float)icon_->GetWidth(), (float)icon_->GetHeight(), UnitPixel);
            }
        }
    }
    Graphics out(screen);
    out.DrawImage(&buffer, 0, 0, w, h);
    EndPaint(window_, &ps);
}

LRESULT CALLBACK Preview::proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    auto* self = (Preview*)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (self && self->window_) return self->handle(message, w, l);
    return DefWindowProcW(window, message, w, l);
}

LRESULT Preview::handle(UINT message, WPARAM w, LPARAM l) {
    const POINT at{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    switch (message) {
    case WM_PAINT: paint(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        const int over = hit(at);
        const RECT c = over < 0 ? RECT{} : cross(cards_[over]);
        const bool onCross = over >= 0 && PtInRect(&c, at);
        if (over != hovered_ || onCross != onCross_) {
            hovered_ = over;
            onCross_ = onCross;
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (const int over = hit(at); over >= 0) {
            const HWND target = cards_[over].window;
            const RECT c = cross(cards_[over]);
            // WM_CLOSE lets the app ask about unsaved work.
            if (PtInRect(&c, at)) PostMessageW(target, WM_CLOSE, 0, 0);
            else {
                hide();
                bringForward(target);
            }
        }
        return 0;
    }
    return DefWindowProcW(window_, message, w, l);
}

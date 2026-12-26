#include "widgets.h"
#include <cwchar>

using Microsoft::WRL::ComPtr;

namespace {
// A top-down 32-bit bitmap selected into its own device context.
struct Canvas {
    HDC memory = CreateCompatibleDC(nullptr);
    DWORD* bits = nullptr;
    HBITMAP bitmap;
    HGDIOBJ previous;

    explicit Canvas(SIZE size) {
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), size.cx, -size.cy, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, (void**)&bits, nullptr, 0);
        previous = SelectObject(memory, bitmap);
    }
    ~Canvas() {
        SelectObject(memory, previous);
        DeleteObject(bitmap);
        DeleteDC(memory);
    }
    Canvas(const Canvas&) = delete;
};
}

Panel::Panel(HINSTANCE instance) : instance_(instance) {
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(&d2d_));
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)dwrite_.GetAddressOf());
}

Panel::~Panel() {
    if (window_) DestroyWindow(window_);
}

void Panel::hideTaskbar() {
    if (window_) ShowWindow(window_, SW_HIDE);
}

bool Panel::desktop(const MonitorInfo& monitor, const Config& config, const Stats& stats, Overlay& overlay) {
    std::vector<Line> lines;
    wchar_t text[128];
    if (config.clock) {
        SYSTEMTIME now;
        GetLocalTime(&now);
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &now, nullptr, text, 128);
        lines.push_back({text, 64, DWRITE_FONT_WEIGHT_LIGHT, 1});
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, &now, nullptr, text, 128, nullptr);
        lines.push_back({text, 18, DWRITE_FONT_WEIGHT_NORMAL, 0.9f});
    }
    if (config.stats) {
        if (config.clock) lines.push_back({L"", 8, DWRITE_FONT_WEIGHT_NORMAL, 0});
        swprintf(text, 128, L"CPU %d%%    RAM %.1f / %.0f GB", stats.cpu, stats.memoryUsedGb, stats.memoryTotalGb);
        lines.push_back({text, 15, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0.95f});
        lines.push_back({L"\u2193 " + formatRate(stats.downBytesPerSecond) + L"    \u2191 " + formatRate(stats.upBytesPerSecond), 15, DWRITE_FONT_WEIGHT_NORMAL, 0.85f});
        std::wstring last;
        if (stats.battery >= 0) last = L"Battery " + std::to_wstring(stats.battery) + (stats.charging ? L"% (plugged in)    " : L"%    ");
        swprintf(text, 128, L"%.0f GB free", stats.diskFreeGb);
        lines.push_back({last + text, 15, DWRITE_FONT_WEIGHT_NORMAL, 0.85f});
    }
    std::wstring content = std::to_wstring(monitor.dpi) + monitor.device + std::to_wstring(monitor.work.right) + L"," + std::to_wstring(monitor.work.top);
    for (auto& line : lines) content += line.text + L"\n";
    if (content == lastDesktop_) return false;
    lastDesktop_ = content;

    const float scale = monitor.dpi / 96.f;
    const LONG margin = (LONG)(36 * scale);
    float height = 16;
    for (auto& line : lines) height += line.size * 1.4f;
    overlay.size = {(LONG)(460 * scale), (LONG)(height * scale)};
    overlay.position = {monitor.work.right - monitor.rect.left - margin - overlay.size.cx, monitor.work.top - monitor.rect.top + margin};
    Canvas canvas(overlay.size);
    if (!canvas.bits) return false;
    draw(canvas.memory, lines, overlay.size, scale, true, D2D1::ColorF(1, 1, 1));
    GdiFlush();
    overlay.pixels.assign(canvas.bits, canvas.bits + (size_t)overlay.size.cx * overlay.size.cy);
    return true;
}

void Panel::showTaskbar(const Stats& stats) {
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    HWND notifications = FindWindowExW(taskbar, nullptr, L"TrayNotifyWnd", nullptr);
    RECT bar, tray;
    if (!taskbar || !IsWindowVisible(taskbar) || !GetWindowRect(taskbar, &bar) || !GetWindowRect(notifications, &tray)) return hideTaskbar();
    const LONG barHeight = bar.bottom - bar.top;
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(taskbar, MONITOR_DEFAULTTOPRIMARY), &monitor);
    // Auto-hidden, or behind a full-screen app.
    HWND front = GetForegroundWindow();
    RECT frontRect{};
    GetWindowRect(front, &frontRect);
    wchar_t name[32] = L"";
    GetClassNameW(front, name, 32);
    const bool fullScreen = EqualRect(&frontRect, &monitor.rcMonitor) && wcscmp(name, L"Progman") && wcscmp(name, L"WorkerW");
    if (fullScreen || bar.top >= monitor.rcMonitor.bottom - barHeight / 2) return hideTaskbar();

    DWORD light = 0, bytes = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &bytes);
    wchar_t first[64];
    swprintf(first, 64, L"CPU %d%%   RAM %d%%", stats.cpu, stats.memory);
    std::vector<Line> lines{{first, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1},
                            {L"\u2193 " + formatRate(stats.downBytesPerSecond) + L"  \u2191 " + formatRate(stats.upBytesPerSecond), 11.5f, DWRITE_FONT_WEIGHT_NORMAL, 0.85f}};
    if (!window_) {
        WNDCLASSW c{};
        c.lpfnWndProc = DefWindowProcW;
        c.hInstance = instance_;
        c.lpszClassName = L"WispdeskPanel";
        RegisterClassW(&c);
        window_ = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_TOPMOST, c.lpszClassName, kAppName, WS_POPUP,
                                  0, 0, 1, 1, nullptr, nullptr, instance_, nullptr);
    }
    const float scale = GetDpiForWindow(taskbar) / 96.f;
    const SIZE size{(LONG)(170 * scale), (LONG)(40 * scale)};
    SIZE extent = size;
    Canvas canvas(size);
    draw(canvas.memory, lines, size, scale, false, light ? D2D1::ColorF(0, 0, 0) : D2D1::ColorF(1, 1, 1));
    POINT origin{};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(window_, nullptr, nullptr, &extent, canvas.memory, &origin, 0, &blend, ULW_ALPHA);
    SetWindowPos(window_, HWND_TOPMOST, tray.left - size.cx - (LONG)(8 * scale), bar.top + (barHeight - size.cy) / 2, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void Panel::draw(HDC memory, const std::vector<Line>& lines, SIZE size, float scale, bool shadow, D2D1_COLOR_F color) {
    auto properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    ComPtr<ID2D1DCRenderTarget> target;
    RECT area{0, 0, size.cx, size.cy};
    if (SUCCEEDED(d2d_->CreateDCRenderTarget(&properties, &target)) && SUCCEEDED(target->BindDC(memory, &area))) {
        ComPtr<ID2D1SolidColorBrush> brush, dark;
        target->BeginDraw();
        target->Clear(D2D1::ColorF(0, 0, 0, 0));
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        target->CreateSolidColorBrush(color, &brush);
        target->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0), &dark);
        float y = 4 * scale;
        for (auto& line : lines) {
            ComPtr<IDWriteTextFormat> format;
            dwrite_->CreateTextFormat(L"Segoe UI", nullptr, line.weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, line.size * scale, L"", &format);
            const float next = y + line.size * 1.4f * scale;
            if (format && !line.text.empty()) {
                format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                auto box = [&](float offset) { return D2D1::RectF(offset, y + offset, size.cx - 6 * scale + offset, next + offset); };
                if (shadow) {
                    for (float offset : {1.f, 2.f}) {
                        dark->SetOpacity(0.35f * line.opacity);
                        target->DrawText(line.text.c_str(), (UINT32)line.text.size(), format.Get(), box(offset * scale), dark.Get());
                    }
                }
                brush->SetOpacity(line.opacity);
                target->DrawText(line.text.c_str(), (UINT32)line.text.size(), format.Get(), box(0), brush.Get());
            }
            y = next;
        }
        target->EndDraw();
    }
}

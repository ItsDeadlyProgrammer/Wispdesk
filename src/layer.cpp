#include "look.h"
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <cwchar>

using namespace Gdiplus;
using Microsoft::WRL::ComPtr;

Theme currentTheme() {
    const Look& look = currentLook();
    const int r = GetRValue(look.tint), g = GetGValue(look.tint), b = GetBValue(look.tint);
    auto lifted = [&](int by) { return Color(255, (BYTE)std::min(255, r + by), (BYTE)std::min(255, g + by), (BYTE)std::min(255, b + by)); };
    return {Color(214, (BYTE)(r * 3 / 4), (BYTE)(g * 3 / 4), (BYTE)(b * 3 / 4)), Color(246, (BYTE)(r * 3 / 4), (BYTE)(g * 3 / 4), (BYTE)(b * 3 / 4)), lifted(16), Color(255, 246, 246, 249), Color(255, 160, 162, 172),
            Color(255, GetRValue(look.accent), GetGValue(look.accent), GetBValue(look.accent)), Color(30, 255, 255, 255)};
}

void darkTitleBar(HWND window) {
    const BOOL dark = TRUE;
    const Look& look = currentLook();
    const COLORREF caption = RGB(GetRValue(look.tint) * 3 / 4, GetGValue(look.tint) * 3 / 4, GetBValue(look.tint) * 3 / 4);
    DwmSetWindowAttribute(window, 20 /* dark mode */, &dark, sizeof(dark));
    DwmSetWindowAttribute(window, 35 /* caption colour, Windows 11 */, &caption, sizeof(caption));
}

Layer::Layer(HINSTANCE instance, const wchar_t* className, DWORD extraStyle, bool topmost) {
    WNDCLASSW c{};
    c.style = CS_DBLCLKS;
    c.lpfnWndProc = proc;
    c.hInstance = instance;
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.lpszClassName = className;
    RegisterClassW(&c);
    window_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | (topmost ? WS_EX_TOPMOST : 0) | extraStyle, className, kAppName, WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
}

Layer::~Layer() {
    handler_ = nullptr;
    release();
    DestroyWindow(window_);
}

LRESULT CALLBACK Layer::proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    auto* self = (Layer*)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (self && self->handler_) {
        bool handled = false;
        const LRESULT result = self->handler_(message, w, l, handled);
        if (handled) return result;
    }
    return DefWindowProcW(window, message, w, l);
}

// Windows only lets the program that got the last key press take the focus; an unused key code settles that.
void Layer::focus() {
    if (GetForegroundWindow() == window_) return;
    INPUT keys[2]{};
    for (auto& k : keys) { k.type = INPUT_KEYBOARD; k.ki.wVk = 0xE8; }
    keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, keys, sizeof(INPUT));
    SetForegroundWindow(window_);
}

void Layer::release() {
    if (previous_) SelectObject(memory_, previous_);
    if (bitmap_) DeleteObject(bitmap_);
    if (memory_) DeleteDC(memory_);
    memory_ = nullptr;
    bitmap_ = nullptr;
    previous_ = nullptr;
}

void Layer::keepSurface(bool keep) {
    keep_ = keep;
    if (!keep) release();
}

void Layer::setOpacity(BYTE opacity) {
    opacity_ = opacity;
    BLENDFUNCTION blend{AC_SRC_OVER, 0, opacity_, AC_SRC_ALPHA};
    UpdateLayeredWindow(window_, nullptr, nullptr, nullptr, nullptr, nullptr, 0, &blend, ULW_ALPHA);
}

void Layer::paint(const RECT& area, const std::function<void(Graphics&)>& draw, const std::function<void(BYTE*)>& finish, const std::function<void(BYTE*)>& begin) {
    SIZE size{area.right - area.left, area.bottom - area.top};
    if (size.cx <= 0 || size.cy <= 0) return;
    if (memory_ && (size.cx != size_.cx || size.cy != size_.cy)) release();
    if (!memory_) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = size.cx;
        info.bmiHeader.biHeight = -size.cy;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        memory_ = CreateCompatibleDC(nullptr);
        bitmap_ = CreateDIBSection(memory_, &info, DIB_RGB_COLORS, &bits_, nullptr, 0);
        if (!bitmap_) return release();
        previous_ = SelectObject(memory_, bitmap_);
        size_ = size;
    } else memset(bits_, 0, (size_t)size.cx * size.cy * 4);
    if (begin) begin((BYTE*)bits_);
    {
        Bitmap surface(size.cx, size.cy, size.cx * 4, PixelFormat32bppPARGB, (BYTE*)bits_);
        Graphics g(&surface);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetInterpolationMode(keep_ ? InterpolationModeBilinear : InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        draw(g);
    }
    if (finish) finish((BYTE*)bits_);
    POINT to{area.left, area.top}, from{};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, opacity_, AC_SRC_ALPHA};
    UpdateLayeredWindow(window_, nullptr, &to, &size, memory_, &from, 0, &blend, ULW_ALPHA);
    if (!keep_) release();
    if (!visible()) ShowWindow(window_, SW_SHOWNOACTIVATE);
}

void fillRound(Graphics& g, const RectF& a, float radius, const Color& fill, const Color* outline) {
    const float d = std::min({radius * 2, a.Width, a.Height});
    GraphicsPath path;
    path.AddArc(a.X, a.Y, d, d, 180, 90);
    path.AddArc(a.GetRight() - d, a.Y, d, d, 270, 90);
    path.AddArc(a.GetRight() - d, a.GetBottom() - d, d, d, 0, 90);
    path.AddArc(a.X, a.GetBottom() - d, d, d, 90, 90);
    path.CloseFigure();
    SolidBrush brush(fill);
    g.FillPath(&brush, &path);
    if (outline) {
        Pen pen(*outline, 1);
        g.DrawPath(&pen, &path);
    }
}

// Building a font takes longer than drawing with it, so each one is kept. There are only about twenty.
static const Font& fontFor(const wchar_t* face, float size) {
    struct Kept { const wchar_t* face; float size; Font* font; };
    static std::vector<Kept> kept;
    for (auto& k : kept) if (k.size == size && !wcscmp(k.face, face)) return *k.font;
    kept.push_back({face, size, new Font(face, size, FontStyleRegular, UnitPixel)});
    return *kept.back().font;
}

void drawText(Graphics& g, const std::wstring& text, const RectF& area, float size, const Color& color, bool bold, StringAlignment align) {
    const Font& font = fontFor(bold ? L"Segoe UI Semibold" : L"Segoe UI", size);
    StringFormat format(StringFormat::GenericTypographic());
    format.SetAlignment(align);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    format.SetFormatFlags(StringFormatFlagsNoWrap);
    SolidBrush brush(color);
    g.DrawString(text.c_str(), (INT)text.size(), &font, area, &format, &brush);
}

void drawSymbol(Graphics& g, wchar_t symbol, const RectF& area, float size, const Color& color) {
    const Font& font = fontFor(L"Segoe MDL2 Assets", size);
    StringFormat format(StringFormat::GenericTypographic());
    format.SetAlignment(StringAlignmentCenter);
    format.SetLineAlignment(StringAlignmentCenter);
    SolidBrush brush(color);
    g.DrawString(&symbol, 1, &font, area, &format, &brush);
}

float textWidth(const std::wstring& text, float size, bool bold) {
    static Bitmap& scratch = *new Bitmap(1, 1, PixelFormat32bppPARGB);
    static Graphics& g = *new Graphics(&scratch);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    const Font& font = fontFor(bold ? L"Segoe UI Semibold" : L"Segoe UI", size);
    StringFormat format(StringFormat::GenericTypographic());
    format.SetFormatFlags(StringFormatFlagsMeasureTrailingSpaces | StringFormatFlagsNoWrap);
    RectF box;
    g.MeasureString(text.c_str(), (INT)text.size(), &font, PointF(0, 0), &format, &box);
    return box.Width + 1;
}

std::unique_ptr<Bitmap> loadIcon(const std::wstring& item, int size) {
    ComPtr<IShellItemImageFactory> factory;
    HBITMAP loaded = nullptr;
    if (FAILED(SHCreateItemFromParsingName(item.c_str(), nullptr, IID_PPV_ARGS(&factory))) || FAILED(factory->GetImage({size, size}, SIIGBF_ICONONLY, &loaded))) return nullptr;
    BITMAP info{};
    GetObjectW(loaded, sizeof(info), &info);
    auto icon = std::make_unique<Bitmap>(info.bmWidth, info.bmHeight, PixelFormat32bppPARGB);
    BitmapData data;
    Rect all(0, 0, info.bmWidth, info.bmHeight);
    if (icon->LockBits(&all, ImageLockModeWrite, PixelFormat32bppPARGB, &data) == Ok) {
        BITMAPINFO header{};
        header.bmiHeader.biSize = sizeof(header.bmiHeader);
        header.bmiHeader.biWidth = info.bmWidth;
        header.bmiHeader.biHeight = -info.bmHeight;
        header.bmiHeader.biPlanes = 1;
        header.bmiHeader.biBitCount = 32;
        HDC screen = GetDC(nullptr);
        GetDIBits(screen, loaded, 0, info.bmHeight, data.Scan0, &header, DIB_RGB_COLORS);
        ReleaseDC(nullptr, screen);
        // Some icons arrive with colours not yet multiplied by their transparency, which shows up as rough, tinted edges.
        BYTE* pixels = (BYTE*)data.Scan0;
        const size_t bytes = (size_t)info.bmWidth * info.bmHeight * 4;
        bool straight = false;
        for (size_t i = 0; i < bytes && !straight; i += 4) straight = std::max({pixels[i], pixels[i + 1], pixels[i + 2]}) > pixels[i + 3];
        for (size_t i = 0; straight && i < bytes; i += 4) for (int c = 0; c < 3; c++) pixels[i + c] = (BYTE)(pixels[i + c] * pixels[i + 3] / 255);
        icon->UnlockBits(&data);
    }
    DeleteObject(loaded);
    return icon;
}

// The name a program gives itself, such as "Google Chrome" rather than "chrome".
static std::wstring programName(const std::wstring& path) {
    DWORD ignored = 0;
    std::vector<BYTE> info(GetFileVersionInfoSizeW(path.c_str(), &ignored));
    struct { WORD language, codepage; } *pages = nullptr;
    UINT length = 0;
    wchar_t *text = nullptr, query[64];
    if (info.empty() || !GetFileVersionInfoW(path.c_str(), 0, (DWORD)info.size(), info.data()) || !VerQueryValueW(info.data(), L"\\VarFileInfo\\Translation", (void**)&pages, &length) || length < sizeof(*pages)) return L"";
    swprintf(query, 64, L"\\StringFileInfo\\%04x%04x\\FileDescription", pages->language, pages->codepage);
    return VerQueryValueW(info.data(), query, (void**)&text, &length) && length > 1 ? text : L"";
}

std::wstring itemName(const std::wstring& item) {
    if (item.ends_with(L"\\explorer.exe")) return L"File Explorer";
    if (item.ends_with(L"\\WindowsTerminal.exe")) return L"Terminal";
    if (item.ends_with(L".exe")) if (auto name = programName(item); !name.empty()) return name;
    ComPtr<IShellItem> shellItem;
    PWSTR text = nullptr;
    std::wstring name;
    if (SUCCEEDED(SHCreateItemFromParsingName(item.c_str(), nullptr, IID_PPV_ARGS(&shellItem))) && SUCCEEDED(shellItem->GetDisplayName(SIGDN_NORMALDISPLAY, &text))) name = text;
    CoTaskMemFree(text);
    if (name.size() > 4 && (name.ends_with(L".exe") || name.ends_with(L".lnk"))) name.resize(name.size() - 4);
    return name;
}

void openItem(const std::wstring& item, bool wait) {
    SHELLEXECUTEINFOW run{};
    run.cbSize = sizeof(run);
    // Without this flag Windows may still be starting the app in the background when a short-lived process ends, and then nothing opens.
    run.fMask = wait ? SEE_MASK_NOASYNC : 0;
    run.lpFile = item.c_str();
    run.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&run);
}

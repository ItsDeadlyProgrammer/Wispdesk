#include "dock.h"
#include "icons.h"
#include "ui.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <propkey.h>
#include <propsys.h>
#include <propvarutil.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <cmath>
#ifdef __SSE2__
#include <emmintrin.h>
#endif
#include <utility>

using namespace Gdiplus;
using Microsoft::WRL::ComPtr;

namespace {
constexpr float kIcon = 48, kGap = 10, kPadding = 10, kGrow = 0.5f, kReach = 130, kLabel = 40;
constexpr wchar_t kBin[] = L"shell:RecycleBinFolder";
constexpr wchar_t kApps[] = L"wispdesk:apps";
constexpr float kRaise = 130, kLetGo = 70;  // room above the dock while dragging, and the height that removes an icon
enum { kOpen = 1, kPin, kClose, kLeft, kRight, kAddApps };

// A filled rounded rectangle with a faint outline, written straight to the pixels.
void drawPlate(BYTE* frame, int width, int height, const RectF& area, float radius, const Color& fill, const Color& outline) {
    auto premultiplied = [](const Color& c, float cover) {
        const float a = c.GetA() * cover;
        return (UINT32)(a + 0.5f) << 24 | (UINT32)(c.GetR() * a / 255 + 0.5f) << 16 | (UINT32)(c.GetG() * a / 255 + 0.5f) << 8 | (UINT32)(c.GetB() * a / 255 + 0.5f);
    };
    auto over = [](UINT32 top, UINT32 below) {
        const UINT32 rest = 256 - (top >> 24);
        return top + (((below & 0x00FF00FF) * rest >> 8) & 0x00FF00FF) + (((below >> 8) & 0x00FF00FF) * rest & 0xFF00FF00);
    };
    const UINT32 inside = premultiplied(fill, 1);
    const float cx = area.X + area.Width / 2, cy = area.Y + area.Height / 2, hx = area.Width / 2 - radius, hy = area.Height / 2 - radius;
    const int x0 = std::max(0, (int)area.X - 1), x1 = std::min(width, (int)area.GetRight() + 2), y0 = std::max(0, (int)area.Y - 1), y1 = std::min(height, (int)area.GetBottom() + 2);
    const int edge = (int)radius + 3;
    for (int y = y0; y < y1; y++) {
        UINT32* row = (UINT32*)frame + (size_t)y * width;
        const float dy = std::max(std::abs(y + 0.5f - cy) - hy, 0.f);
        const auto pixel = [&](float dx) -> UINT32 {
            // Distance to the outline: below zero is inside
            const float d = std::sqrt(dx * dx + dy * dy) - radius, cover = std::clamp(0.5f - d, 0.f, 1.f), rim = std::clamp(1 - std::abs(d), 0.f, 1.f);
            const UINT32 body = cover == 1 ? inside : premultiplied(fill, cover);
            return rim > 0 ? over(premultiplied(outline, rim), body) : body;
        };
        // Only the ends need working out; everything between them has one colour per row.
        const int from = std::min(x0 + edge, x1), to = std::max(x1 - edge, from);
        for (int x = x0; x < from; x++) row[x] = pixel(std::max(std::abs(x + 0.5f - cx) - hx, 0.f));
        std::fill(row + from, row + to, pixel(0));
        for (int x = to; x < x1; x++) row[x] = pixel(std::max(std::abs(x + 0.5f - cx) - hx, 0.f));
    }
}

// Scales an icon straight onto the frame. Many times quicker than GDI+, and it lands between pixels, so magnifying looks smooth.
void drawIcon(BYTE* frame, int width, int height, Bitmap& icon, float left, float top, float size) {
    BitmapData data;
    const int w = (int)icon.GetWidth(), h = (int)icon.GetHeight();
    Rect all(0, 0, w, h);
    if (icon.LockBits(&all, ImageLockModeRead, PixelFormat32bppPARGB, &data) != Ok) return;
    // Positions in 1/256 of an icon pixel. Two colour channels are blended at a time inside one 32-bit number.
    const float step = w / size;
    const int x0 = std::max(0, (int)left), x1 = std::min(width, (int)(left + size) + 1), y0 = std::max(0, (int)top), y1 = std::min(height, (int)(top + size) + 1);
    constexpr UINT32 kPair = 0x00FF00FF;
    auto lerp = [](UINT32 p, UINT32 q, UINT32 t) {
        const UINT32 low = (((p & kPair) * (256 - t) + (q & kPair) * t) >> 8) & kPair, high = (((p >> 8) & kPair) * (256 - t) + ((q >> 8) & kPair) * t) & ~kPair;
        return low | high;
    };
    const int across = (int)(step * 65536), start = (int)(((x0 + 0.5f - left) * step - 0.5f) * 65536);
    for (int y = y0; y < y1; y++) {
        const float v = (y + 0.5f - top) * step * h / w - 0.5f;
        const int iy = (int)std::floor(v);
        if (iy < -1 || iy >= h) continue;
        const UINT32 fy = (UINT32)((v - iy) * 256);
        const auto row = [&](int at) { return (const UINT32*)((BYTE*)data.Scan0 + std::clamp(at, 0, h - 1) * data.Stride); };
        const UINT32 *upper = row(iy), *lower = row(iy + 1);
        UINT32* out = (UINT32*)frame + (size_t)y * width + x0;
        for (int x = x0, u = start; x < x1; x++, u += across, out++) {
            const int ix = u >> 16;
            if (ix < -1 || ix >= w) continue;
            const UINT32 fx = (u >> 8) & 255;
#ifdef __SSE2__
            if (ix >= 0 && ix + 1 < w) {
                // Four neighbouring pixels at once
                const __m128i zero = _mm_setzero_si128(), top = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i*)(upper + ix)), zero), low = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i*)(lower + ix)), zero);
                const __m128i column = _mm_add_epi16(top, _mm_srai_epi16(_mm_mullo_epi16(_mm_sub_epi16(low, top), _mm_set1_epi16((short)(fy >> 1))), 7));
                const __m128i right = _mm_unpackhi_epi64(column, column), mixed = _mm_add_epi16(column, _mm_srai_epi16(_mm_mullo_epi16(_mm_sub_epi16(right, column), _mm_set1_epi16((short)(fx >> 1))), 7));
                const UINT32 p = (UINT32)_mm_cvtsi128_si32(_mm_packus_epi16(mixed, zero)), alpha = p >> 24;
                if (alpha == 255) *out = p;
                else if (alpha) *out = (UINT32)_mm_cvtsi128_si32(_mm_packus_epi16(_mm_add_epi16(mixed, _mm_srli_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)*out), zero), _mm_set1_epi16((short)(255 - alpha))), 8)), zero));
                continue;
            }
#endif
            const int l = std::max(ix, 0), r = std::min(ix + 1, w - 1);
            const UINT32 p = lerp(lerp(upper[l], upper[r], fx), lerp(lower[l], lower[r], fx), fy), alpha = p >> 24;
            if (alpha == 255) *out = p;
            else if (alpha) *out = p + lerp(*out, 0, alpha + 1);
        }
    }
    icon.UnlockBits(&data);
}
}

std::wstring programOf(HWND window) {
    ComPtr<IPropertyStore> store;
    if (SUCCEEDED(SHGetPropertyStoreForWindow(window, IID_PPV_ARGS(&store)))) {
        PROPVARIANT id;
        PropVariantInit(&id);
        std::wstring item;
        // Only packaged apps have an id with '!'; other ids do not reliably open from the Apps folder.
        if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &id)) && id.vt == VT_LPWSTR && wcschr(id.pwszVal, L'!')) item = std::wstring(L"shell:AppsFolder\\") + id.pwszVal;
        PropVariantClear(&id);
        if (!item.empty()) return item;
    }
    DWORD process = 0, length = 1024;
    std::wstring path(length, L'\0');
    GetWindowThreadProcessId(window, &process);
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
    if (!handle || !QueryFullProcessImageNameW(handle, 0, path.data(), &length)) length = 0;
    if (handle) CloseHandle(handle);
    path.resize(length);
    return path;
}

std::vector<HWND> appWindows() {
    std::vector<HWND> windows;
    EnumWindows([](HWND window, LPARAM out) -> BOOL {
        const LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
        if (!IsWindowVisible(window) || !GetWindowTextLengthW(window) || (style & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE))) return TRUE;
#ifdef WISPDESK_TEST
        // Tests must never be able to touch anybody's real windows.
        wchar_t title[32] = L"", ours[32] = L"Wispdesk test ";
        GetEnvironmentVariableW(L"WISPDESK_WINDOWS", ours, 32);
        GetWindowTextW(window, title, 32);
        if (wcsncmp(title, ours, wcslen(ours))) return TRUE;
#endif
        if (GetWindow(window, GW_OWNER) && !(style & WS_EX_APPWINDOW)) return TRUE;
        DWORD cloaked = 0;
        DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        if (!cloaked && window != GetShellWindow()) ((std::vector<HWND>*)out)->push_back(window);
        return TRUE;
    }, (LPARAM)&windows);
    return windows;
}

Dock::Dock(HINSTANCE instance, Config& config, const std::vector<Screen>& screens) : config_(config), layer_(instance, L"WispdeskDock", WS_EX_NOACTIVATE), screens_(screens), preview_(instance) {
    DragAcceptFiles(layer_.window(), TRUE);
    layer_.onMessage([this](UINT m, WPARAM w, LPARAM l, bool& handled) { return handle(m, w, l, handled); });
    for (size_t i = 0; i < screens_.size(); i++) {
        edges_.push_back(std::make_unique<Layer>(instance, L"WispdeskEdge", WS_EX_NOACTIVATE));
        edges_[i]->onMessage([this, i](UINT m, WPARAM, LPARAM, bool&) -> LRESULT {
            if (m == WM_MOUSEMOVE) moveTo(i);
            return 0;
        });
    }
}

// Brings the dock up on a monitor, unless something there fills the whole screen.
void Dock::moveTo(size_t screen) {
    if (!held_.empty() || screens_[screen].fullScreen || (screen == at_ && wanted_)) return;
    if (screen != at_) {
        preview_.hide();
        at_ = screen;
        slide_ = 1;
        refresh();
    }
    wanted_ = true;
    animate();
}

void Dock::showEdges() {
    for (size_t i = 0; i < edges_.size(); i++) {
        const bool show = !screens_[i].fullScreen && (i != at_ || (!wanted_ && slide_ == 1));
        if (show == edges_[i]->visible()) continue;
        const RECT& a = screens_[i].area;
        if (show) edges_[i]->paint({a.left, a.bottom - 1, a.right, a.bottom}, [](Graphics& g) { g.Clear(Color(1, 0, 0, 0)); });
        else edges_[i]->hide();
    }
}

// Asking Windows which app owns a window is slow, so the answer is remembered for a while.
const std::wstring& Dock::programFor(HWND window) {
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    const ULONGLONG now = GetTickCount64();
    Known& k = known_[window];
    if (k.process != process || now - k.at > 60000) k = {programOf(window), process, now};
    return k.program;
}

void Dock::refresh() {
    if (!held_.empty()) return;
    std::vector<Entry> next;
    std::vector<std::wstring> missing;
    scale_ = screen().scale;
    const int iconSize = (int)std::lround(kIcon * (1 + kGrow) * scale_);
    auto add = [&](const std::wstring& item, bool pinned) -> Entry& {
        for (auto& e : next) if (!_wcsicmp(e.item.c_str(), item.c_str())) return e;
        for (auto& old : entries_) {
            if (_wcsicmp(old.item.c_str(), item.c_str()) || !old.ready) continue;
            next.push_back(std::move(old));
            next.back().windows.clear();
            next.back().pinned = pinned;
            return next.back();
        }
        Entry fresh;
        fresh.item = item;
        fresh.pinned = pinned;
        fresh.ready = item == kApps;
        fresh.name = L"Apps";
        if (item != kApps) {
            auto saved = savedIcon(item, iconSize);
            fresh.name = saved.name;
            fresh.icon = std::move(saved.image);
            fresh.ready = saved.found;
            if ((!saved.found || saved.old) && std::ranges::find(requested_, item) == requested_.end()) {
                missing.push_back(item);
                requested_.push_back(item);
            }
        }
        next.push_back(std::move(fresh));
        return next.back();
    };
    std::wstring before;
    for (auto& e : entries_) before += e.item + (e.windows.empty() ? L"0" : L"1") + (e.ready ? L"+" : L"-");
    add(kApps, true);
    for (const auto& item : config_.dock) add(item, true);
    for (HWND window : appWindows()) {
        const auto& item = programFor(window);
        if (!item.empty()) add(item, false).windows.push_back(window);
    }
    std::erase_if(known_, [](auto& k) { return !IsWindow(k.first); });
    add(kBin, true);
    for (auto& e : next) if (e.item != kApps && e.item != kBin) e.pinned = std::ranges::any_of(config_.dock, [&](auto& i) { return sameItem(i, e.item); });
    entries_ = std::move(next);
    // The open preview borrows its icon from an entry, which may have just gone.
    if (preview_.visible() && std::ranges::none_of(entries_, [&](auto& e) { return e.icon.get() == preview_.icon(); })) preview_.hide();
    requestIcons(missing, iconSize);
    std::wstring after;
    for (auto& e : entries_) after += e.item + (e.windows.empty() ? L"0" : L"1") + (e.ready ? L"+" : L"-");
    if (slide_ < 1 && (after != before || !layer_.visible())) draw();
}

void Dock::layout() {
    const RECT& place = screen().area;
    const float wide = (float)(place.right - place.left), middle = place.left + wide / 2;
    // A crowded dock shrinks instead of running off a small screen.
    const float full = entries_.size() * (kIcon + kGap) + 2 * kPadding + kIcon * kGrow * 3;
    const float fit = std::min(1.f, (wide / scale_ - 24) / full);
    const float icon = kIcon * fit * scale_, gap = kGap * fit * scale_;
    float rest = entries_.size() * (icon + gap) - gap, x = middle - rest / 2, total = 0;
    restLeft_ = x - gap / 2;
    restStep_ = icon + gap;
    for (auto& e : entries_) {
        const float center = x + icon / 2;
        const float distance = pointer_ == kNowhere ? kReach * scale_ : std::min(std::abs(pointer_ - center), kReach * scale_);
        const float wave = 0.5f + 0.5f * std::cos(3.14159f * distance / (kReach * scale_));
        e.size = icon * (1 + kGrow * wave * amount_);
        total += e.size + gap;
        x += icon + gap;
    }
    total -= gap;
    float left = middle - total / 2;
    for (auto& e : entries_) {
        e.center = left + e.size / 2;
        left += e.size + gap;
    }
    const float first = entries_.front().center, last = entries_.back().center;
    bool raised = !held_.empty();
    for (auto& e : entries_) {
        if (!held_.empty() && e.item == held_) e.shift = std::clamp(target_, first, last) - e.center;
        e.center += e.shift;
        raised |= e.lift > 0;
    }
    const LONG height = (LONG)((kIcon * (1 + kGrow) + 2 * kPadding + kLabel + 8 + (raised ? kRaise : 0)) * scale_);
    // A fixed width lets the drawing surface be reused from frame to frame.
    const LONG width = std::min<LONG>((LONG)wide, (LONG)(rest + (kIcon * kGrow * 3 + 2 * (kPadding + 90)) * scale_));
    // Sits above the Windows taskbar while that is still in use.
    base_ = floorLine();
    const LONG offset = (LONG)(slide_ * (kIcon + 2 * kPadding + 14) * scale_);
    area_ = {(LONG)middle - width / 2, base_ - height + offset, (LONG)middle - width / 2 + width, base_ + offset};
}

void Dock::draw() {
    if (entries_.empty()) return;
    layout();
    const Theme theme = currentTheme();
    const int hovered = target_ == kNowhere || !held_.empty() || preview_.visible() ? -1 : hit((int)target_);
    struct Moving { const Entry* entry; float x, y; };
    std::vector<Moving> moving;
    layer_.paint(area_, [&](Graphics& g) {
        const float s = scale_, bottom = (float)(area_.bottom - area_.top) - 6 * s;
        for (size_t i = 0; i < entries_.size(); i++) {
            const Entry& e = entries_[i];
            const float x = e.center - e.size / 2 - area_.left, y = bottom - kPadding * s - e.size - e.lift;
            const bool held = !held_.empty() && e.item == held_;
            if (e.icon && animating_) moving.insert(held ? moving.end() : moving.begin(), {&e, x, y});
            else if (e.icon) g.DrawImage(e.icon.get(), RectF(x, y, e.size, e.size), 0, 0, (float)e.icon->GetWidth(), (float)e.icon->GetHeight(), UnitPixel);
            else if (e.item != kApps) fillRound(g, {x + e.size * 0.06f, y + e.size * 0.06f, e.size * 0.88f, e.size * 0.88f}, e.size * 0.2f, theme.line);
            else {
                fillRound(g, {x + e.size * 0.06f, y + e.size * 0.06f, e.size * 0.88f, e.size * 0.88f}, e.size * 0.2f, theme.accent);
                const bool bright = theme.accent.GetR() * 3 + theme.accent.GetG() * 6 + theme.accent.GetB() > 1700;
                for (int dot = 0; dot < 9; dot++)
                    fillRound(g, {x + e.size * (0.25f + 0.19f * (dot % 3)), y + e.size * (0.25f + 0.19f * (dot / 3)), e.size * 0.12f, e.size * 0.12f}, e.size * 0.03f, bright ? Color(255, 24, 24, 30) : Color(255, 255, 255, 255));
            }
            if (!e.windows.empty() && !held) {
                SolidBrush brush(theme.text);
                g.FillEllipse(&brush, e.center - area_.left - 2 * s, bottom - 6.5f * s, 4 * s, 4 * s);
            }
            const bool leaving = held && e.pinned && e.lift > kLetGo * s;
            if (leaving || ((int)i == hovered && amount_ > 0.5f)) {
                if (!e.nameWidth) e.nameWidth = textWidth(e.name, 13 * s);
                const std::wstring text = leaving ? L"Let go to remove" : e.name;
                const float width = (leaving ? textWidth(text, 13 * s) : e.nameWidth) + 20 * s, center = std::clamp(e.center - area_.left, width / 2, area_.right - area_.left - width / 2);
                const RectF label(center - width / 2, y - 34 * s, width, 26 * s);
                fillRound(g, label, 7 * s, theme.panel, &theme.line);
                drawText(g, text, label, 13 * s, theme.text, false, StringAlignmentCenter);
            }
        }
    }, [&](BYTE* frame) {
        for (auto& m : moving) drawIcon(frame, area_.right - area_.left, area_.bottom - area_.top, *m.entry->icon, m.x, m.y, m.entry->size);
    }, [&](BYTE* frame) {
        const float s = scale_, bottom = (float)(area_.bottom - area_.top) - 6 * s, rest = (kIcon + 2 * kPadding) * s;
        const float left = entries_.front().center - entries_.front().size / 2 - area_.left - kPadding * s;
        const float right = entries_.back().center + entries_.back().size / 2 - area_.left + kPadding * s;
        drawPlate(frame, area_.right - area_.left, area_.bottom - area_.top, {left, bottom - rest, right - left, rest}, 18 * s, theme.bar, theme.line);
    });
}

int Dock::hit(int x) const {
    for (size_t i = 0; i < entries_.size(); i++) if (std::abs(x - entries_[i].center) <= entries_[i].size / 2 + kGap * scale_ / 2) return (int)i;
    return -1;
}

void Dock::click(size_t index) {
    Entry& e = entries_[index];
    preview_.hide();
    dismissed_ = e.item;
    if (e.item == kApps) return launchSelf(L"--apps");
    std::erase_if(e.windows, [](HWND w) { return !IsWindow(w); });
    if (e.windows.empty()) return openItem(e.item);
    HWND front = GetForegroundWindow();
    auto current = std::ranges::find(e.windows, front);
    if (current != e.windows.end() && e.windows.size() == 1) {
        ShowWindowAsync(front, SW_MINIMIZE);
        return;
    }
    // With several windows open, each click moves on to the next one.
    bringForward(current == e.windows.end() ? e.windows.front() : e.windows.back());
}

void Dock::menu(size_t index) {
    const Entry& e = entries_[index];
    preview_.hide();
    dismissed_ = e.item;
    const std::wstring item = e.item;
    const std::vector<HWND> windows = e.windows;
    const bool fixed = item == kBin || item == kApps, pinned = e.pinned;
    auto items = pinnedItems();
    const auto place = std::ranges::find(items, item);
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, kOpen, fixed || windows.empty() ? L"Open" : L"New window");
    if (!fixed) AppendMenuW(menu, MF_STRING, kPin, pinned ? L"Remove from Dock" : L"Keep in Dock");
    if (place != items.end() && place != items.begin()) AppendMenuW(menu, MF_STRING, kLeft, L"Move left");
    if (place != items.end() && place + 1 != items.end()) AppendMenuW(menu, MF_STRING, kRight, L"Move right");
    AppendMenuW(menu, MF_STRING, kAddApps, L"Add apps...");
    if (!windows.empty()) AppendMenuW(menu, MF_STRING, kClose, windows.size() > 1 ? L"Close all windows" : L"Close");
    POINT at;
    GetCursorPos(&at);
    SetForegroundWindow(layer_.window());
    const int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_BOTTOMALIGN | TPM_CENTERALIGN, at.x, at.y - (int)(20 * scale_), 0, layer_.window(), nullptr);
    DestroyMenu(menu);
    if (choice == kOpen) item == kApps ? launchSelf(L"--apps") : openItem(item);
    if (choice == kAddApps) launchSelf(L"--apps");
    if (choice == kLeft) std::iter_swap(place, place - 1);
    if (choice == kRight) std::iter_swap(place, place + 1);
    if (choice == kLeft || choice == kRight) setItems(items);
    if (choice == kPin) {
        if (pinned) std::erase(items, item);
        else items.push_back(item);
        setItems(items);
    }
    // WM_CLOSE lets each app ask about unsaved work.
    if (choice == kClose) for (HWND window : windows) PostMessageW(window, WM_CLOSE, 0, 0);
}

std::vector<std::wstring> Dock::pinnedItems() const {
    std::vector<std::wstring> items;
    for (auto& e : entries_) if (e.pinned && e.item != kApps && e.item != kBin) items.push_back(e.item);
    return items;
}

void Dock::setItems(std::vector<std::wstring> items) {
    config_.dock = std::move(items);
    Config::saveDock(config_.dock);
    std::vector<std::pair<std::wstring, float>> before;
    for (auto& e : entries_) before.emplace_back(e.item, e.center);
    refresh();
    // Everything glides from where it was to its new place.
    for (auto& e : entries_) e.shift = 0;
    layout();
    for (auto& e : entries_) for (auto& [item, center] : before) if (item == e.item) e.shift = center - e.center;
    animate();
}

// Moves the held icon with the pointer; the others make room for it.
void Dock::drag(float x, float y) {
    target_ = x;
    auto at = std::ranges::find(entries_, held_, &Entry::item);
    if (at == entries_.end()) return held_.clear();
    at->lift = std::clamp(pressY_ - y, 0.f, (kRaise - 10) * scale_);
    const int from = (int)(at - entries_.begin()), to = std::clamp((int)std::floor((x - restLeft_) / restStep_), 1, std::max(1, (int)entries_.size() - 2));
    if (from != to) {
        std::vector<std::pair<std::wstring, float>> before;
        for (auto& e : entries_) before.emplace_back(e.item, e.center);
        if (from < to) std::rotate(at, at + 1, entries_.begin() + to + 1);
        else std::rotate(entries_.begin() + to, at, at + 1);
        for (auto& e : entries_) e.shift = 0;
        layout();
        for (auto& e : entries_) for (auto& [item, center] : before) if (item == e.item && item != held_) e.shift = center - e.center;
    }
    animate();
}

void Dock::drop() {
    const std::wstring item = std::exchange(held_, L"");
    auto at = std::ranges::find(entries_, item, &Entry::item);
    if (at == entries_.end()) return;
    const bool moved = at - entries_.begin() != heldFrom_, away = at->lift > kLetGo * scale_;
    // Moving an app that is only running keeps it in the dock from now on.
    if (away) at->pinned = false;
    else if (moved) at->pinned = true;
    setItems(pinnedItems());
}

void Dock::addFiles(HDROP files) {
    POINT at{};
    DragQueryPoint(files, &at);
    auto items = pinnedItems();
    size_t place = 0;
    for (auto& e : entries_) if (e.pinned && e.item != kApps && e.item != kBin && e.center < area_.left + at.x) place++;
    const UINT count = DragQueryFileW(files, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; i++) {
        std::wstring path(DragQueryFileW(files, i, nullptr, 0) + 1, L'\0');
        path.resize(DragQueryFileW(files, i, path.data(), (UINT)path.size()));
        const std::wstring item = dockItem(path);
        if (item.empty() || std::ranges::any_of(items, [&](auto& old) { return sameItem(old, item); })) continue;
        items.insert(items.begin() + place++, item);
    }
    DragFinish(files);
    setItems(items);
}

LONG Dock::floorLine() const {
    const RECT& place = screen().area;
    for (const wchar_t* name : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) for (HWND bar = nullptr; (bar = FindWindowExW(nullptr, bar, name, nullptr));) {
        RECT r{}, shared;
        if (!IsWindowVisible(bar) || !GetWindowRect(bar, &r) || !IntersectRect(&shared, &r, &place)) continue;
        if (r.right - r.left > r.bottom - r.top && r.top > (place.top + place.bottom) / 2 && place.bottom - r.top > 4) return r.top;
    }
    return place.bottom;
}

void Dock::trackPointer(const std::vector<Screen>& screens) {
    screens_ = screens;
    // An auto-hiding taskbar can slide in at any time; step up out of its way.
    if (layer_.visible() && slide_ == 0 && floorLine() != base_) draw();
    POINT at;
    GetCursorPos(&at);
    trackPreview(at);
    for (size_t i = 0; i < screens_.size(); i++) if (i != at_ && PtInRect(&screens_[i].area, at) && at.y >= screens_[i].area.bottom - 1) moveTo(i);
    const RECT& place = screen().area;
    const bool here = at.x >= place.left && at.x < place.right && at.y < place.bottom + 1;
    const bool atEdge = here && (wanted_ ? at.y >= base_ - (int)((kIcon + 2 * kPadding + 20) * scale_) : at.y >= place.bottom - 2);
    const bool wanted = !held_.empty() || preview_.visible() || (!screen().fullScreen && (!config_.dockAutoHide || !screen().covered || atEdge));
    if (wanted != wanted_) {
        wanted_ = wanted;
        animate();
    }
    showEdges();
}

// Resting on an app for a moment shows its windows. They stay while the pointer is on the icon, on the pictures or on the way between them.
void Dock::trackPreview(POINT at) {
    const ULONGLONG now = GetTickCount64();
    int index = -1;
    if (layer_.visible() && slide_ < 0.1f && held_.empty() && pressed_ < 0 && at.y >= base_ - (LONG)((kIcon + 2 * kPadding + 6) * scale_) && at.y <= base_ && at.x >= area_.left && at.x < area_.right) index = hit(at.x);
    const std::wstring item = index < 0 ? L"" : entries_[index].item;
    if (item != hovered_) {
        hovered_ = item;
        hoveredAt_ = now;
        if (item != dismissed_) dismissed_.clear();
    }
    if (preview_.visible()) {
        // Windows that were closed or opened meanwhile
        const auto shown = std::ranges::find_if(entries_, [&](auto& e) { return !e.windows.empty() && std::ranges::find(e.windows, preview_.windows().front()) != e.windows.end(); });
        const bool gone = std::ranges::any_of(preview_.windows(), [](HWND w) { return !IsWindow(w) || !IsWindowVisible(w); });
        RECT around = preview_.area();
        InflateRect(&around, (LONG)(12 * scale_), (LONG)(12 * scale_));
        around.bottom = base_;
        if (PtInRect(&around, at) && !gone) leftAt_ = now;
        if (gone && shown == entries_.end()) return preview_.hide();
        if (gone) {
            std::vector<HWND> rest;
            for (HWND w : preview_.windows()) if (IsWindow(w) && IsWindowVisible(w)) rest.push_back(w);
            if (rest.empty()) return preview_.hide();
            const LONG bottom = preview_.area().bottom;
            return preview_.show(rest, shown->icon.get(), (int)shown->center, bottom, screen().area, scale_);
        }
        if (now - leftAt_ > 300 && (index < 0 || entries_[index].windows != preview_.windows())) preview_.hide();
    }
    if (index < 0 || entries_[index].windows.empty() || item == dismissed_ || now - hoveredAt_ < 280) return;
    if (preview_.visible() && entries_[index].windows == preview_.windows()) return;
    auto windows = entries_[index].windows;
    std::erase_if(windows, [](HWND w) { return !IsWindow(w); });
    if (windows.empty()) return;
    leftAt_ = now;
    preview_.show(windows, entries_[index].icon.get(), (int)entries_[index].center, base_ - (LONG)((kIcon * (1 + kGrow) + 2 * kPadding + 4) * scale_), screen().area, scale_);
    draw();
}

void Dock::animate() {
    if (animating_) return;
    animating_ = true;
    lastFrame_ = 0;
    layer_.keepSurface(true);
    if (wanted_) showEdges();
}

void Dock::frame() {
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    // Movement depends on time, not on frames, so it feels the same at 60 and 165 Hz and on slow PCs.
    const float elapsed = lastFrame_ ? std::min(0.05f, (float)(now.QuadPart - lastFrame_) / frequency.QuadPart) : 1 / 60.f;
    lastFrame_ = now.QuadPart;
    auto ease = [&](float& value, float goal, float speed, float close) {
        value += (goal - value) * (1 - std::exp(-elapsed * speed));
        if (std::abs(goal - value) < close) value = goal;
        return value == goal;
    };
    bool settled = ease(amount_, tracking_ ? 1.f : 0.f, 16, 0.004f);
    settled &= ease(slide_, wanted_ ? 0.f : 1.f, 15, 0.004f);
    if (target_ != kNowhere) settled &= ease(pointer_, target_, 38, 0.4f);
    for (auto& e : entries_) {
        if (!held_.empty() && e.item == held_) continue;
        settled &= ease(e.shift, 0, 18, 0.3f);
        settled &= ease(e.lift, 0, 18, 0.3f);
    }
    if (settled) {
        animating_ = false;
        layer_.keepSurface(false);
        if (!tracking_ && held_.empty()) pointer_ = target_ = kNowhere;
    }
    if (slide_ == 1) {
        layer_.hide();
        showEdges();
    } else draw();
}

LRESULT Dock::handle(UINT message, WPARAM w, LPARAM l, bool& handled) {
    handled = true;
    switch (message) {
    case WM_MOUSEMOVE:
        target_ = (float)(area_.left + GET_X_LPARAM(l));
        if (pointer_ == kNowhere) pointer_ = target_;
        if (pressed_ >= 0 && pressed_ < (int)entries_.size() && held_.empty()) {
            const std::wstring& item = entries_[pressed_].item;
            const bool dragged = std::hypot(target_ - pressX_, (float)(area_.top + GET_Y_LPARAM(l)) - pressY_) > 7 * scale_;
            if (dragged && item != kApps && item != kBin) {
                held_ = item;
                preview_.hide();
                heldFrom_ = pressed_;
            }
        }
        if (!held_.empty()) {
            drag(target_, (float)(area_.top + GET_Y_LPARAM(l)));
            return 0;
        }
        if (!tracking_) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, layer_.window(), 0};
            tracking_ = TrackMouseEvent(&track);
        }
        animate();
        return 0;
    case WM_MOUSELEAVE:
        tracking_ = false;
        animate();
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        pressX_ = (float)(area_.left + GET_X_LPARAM(l));
        pressY_ = (float)(area_.top + GET_Y_LPARAM(l));
        pressed_ = hit((int)pressX_);
        SetCapture(layer_.window());
        return 0;
    case WM_LBUTTONUP: {
        const int pressed = std::exchange(pressed_, -1), index = hit(area_.left + GET_X_LPARAM(l));
        if (!held_.empty()) drop();
        else if (index >= 0 && index == pressed) click(index);
        ReleaseCapture();
        return 0;
    }
    case WM_CAPTURECHANGED:
        // Something else took the pointer in the middle of a drag, so everything goes back.
        pressed_ = -1;
        if (!held_.empty()) {
            held_.clear();
            setItems(std::vector(config_.dock));
        }
        return 0;
    case WM_RBUTTONUP:
        if (const int index = hit(area_.left + GET_X_LPARAM(l)); index >= 0 && held_.empty()) menu(index);
        return 0;
    case WM_DROPFILES: addFiles((HDROP)w); return 0;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    }
    handled = false;
    return 0;
}

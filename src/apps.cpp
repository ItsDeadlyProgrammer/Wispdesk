#include "icons.h"
#include "ui.h"
#include <windowsx.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <atomic>
#include <cwctype>
#include <dwmapi.h>
#include <thread>

using namespace Gdiplus;
using Microsoft::WRL::ComPtr;

namespace {
struct App {
    std::wstring item, name, lower;
    std::unique_ptr<Bitmap> icon;
    bool tried = false;
};
constexpr UINT kAppsFound = WM_APP + 1;

std::wstring lowered(std::wstring text) {
    std::ranges::transform(text, text.begin(), [](wchar_t c) { return (wchar_t)towlower(c); });
    return text;
}

std::vector<App> installedApps() {
    std::vector<App> apps;
    ComPtr<IShellItem> folder;
    ComPtr<IEnumShellItems> items;
    if (FAILED(SHCreateItemFromParsingName(L"shell:AppsFolder", nullptr, IID_PPV_ARGS(&folder))) || FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&items)))) return apps;
    ComPtr<IShellItem> item;
    while (items->Next(1, item.ReleaseAndGetAddressOf(), nullptr) == S_OK) {
        PWSTR name = nullptr, id = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &id))) {
            App app;
            app.item = std::wstring(L"shell:AppsFolder\\") + id;
            app.name = name;
            app.lower = lowered(name);
            if (app.lower.find(L"uninstall") == std::wstring::npos) apps.push_back(std::move(app));
        }
        CoTaskMemFree(name);
        CoTaskMemFree(id);
    }
    std::ranges::sort(apps, {}, &App::lower);
    return apps;
}

// The list from last time, so that the launcher can open at once and look for new apps afterwards.
std::wstring listPath() { return dataDirectory() + L"\\apps.txt"; }

std::wstring listText(const std::vector<App>& apps) {
    std::wstring text;
    for (auto& app : apps) text += app.item + L'\t' + app.name + L'\n';
    return text;
}

std::vector<App> rememberedApps() {
    std::vector<App> apps;
    HANDLE file = CreateFileW(listPath().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return apps;
    std::wstring text(GetFileSize(file, nullptr) / sizeof(wchar_t), L'\0');
    DWORD read = 0;
    ReadFile(file, text.data(), (DWORD)(text.size() * sizeof(wchar_t)), &read, nullptr);
    CloseHandle(file);
    for (size_t at = 0, end; (end = text.find(L'\n', at)) != std::wstring::npos; at = end + 1) {
        const size_t tab = text.find(L'\t', at);
        if (tab >= end) continue;
        App app;
        app.item = text.substr(at, tab - at);
        app.name = text.substr(tab + 1, end - tab - 1);
        app.lower = lowered(app.name);
        apps.push_back(std::move(app));
    }
    return apps;
}

void rememberApps(const std::vector<App>& apps) {
    const std::wstring text = listText(apps), draft = listPath() + L".new";
    HANDLE file = CreateFileW(draft.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    const bool good = WriteFile(file, text.data(), (DWORD)(text.size() * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(file);
    if (!good || !MoveFileExW(draft.c_str(), listPath().c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(draft.c_str());
}

// Full-screen app grid with a search field. Runs in its own process and exits when closed.
class Launcher {
public:
    explicit Launcher(HINSTANCE instance) : layer_(instance, L"WispdeskApps"), apps_(rememberedApps()) {
        CreateDirectoryW((dataDirectory() + L"\\icons").c_str(), nullptr);
        if (apps_.empty()) rememberApps(apps_ = installedApps());
        else search_ = std::thread([window = layer_.window()] {
            const bool ready = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
            auto* found = new std::vector<App>(installedApps());
            if (!PostMessageW(window, kAppsFound, 0, (LPARAM)found)) delete found;
            if (ready) CoUninitialize();
        });
        POINT pointer;
        GetCursorPos(&pointer);
        const auto monitors = screens();
        Screen monitor = monitors.front();
        for (const auto& m : monitors) if (PtInRect(&m.area, pointer)) monitor = m;
        scale_ = monitor.scale;
        place_ = monitor.area;
        screen_ = {0, 0, place_.right - place_.left, place_.bottom - place_.top};
        columns_ = std::max(3, (int)((screen_.right / scale_ - 160) / 128));
        rows_ = std::max(2, (int)((screen_.bottom / scale_ - 230) / 124));
        layer_.onMessage([this](UINT m, WPARAM w, LPARAM l, bool& h) { return handle(m, w, l, h); });
        layer_.setOpacity(0);
        filter();
        for (int step = 1; step <= 8; step++) {
            layer_.setOpacity((BYTE)(255 * (1 - (8 - step) * (8 - step) / 64.f)));
            DwmFlush();
        }
    }
    ~Launcher() { if (search_.joinable()) search_.join(); }

private:
    int perPage() const { return columns_ * rows_; }
    int pages() const { return std::max(1, ((int)shown_.size() + perPage() - 1) / perPage()); }

    void filter() {
        shown_.clear();
        const auto wanted = lowered(query_);
        for (auto& app : apps_) if (app.lower.starts_with(wanted)) shown_.push_back(&app);
        for (auto& app : apps_) if (!app.lower.starts_with(wanted) && app.lower.find(wanted) != std::wstring::npos) shown_.push_back(&app);
        selected_ = 0;
        savedIcons();
        draw();
    }

    // Swaps in the fresh list if apps were installed or removed since last time.
    void found(std::unique_ptr<std::vector<App>> fresh) {
        if (fresh->empty() || listText(*fresh) == listText(apps_)) return;
        rememberApps(*fresh);
        for (auto& app : *fresh) for (auto& old : apps_) if (old.item == app.item) {
            app.icon = std::move(old.icon);
            app.tried = old.tried;
        }
        const int page = selected_ / perPage();
        apps_ = std::move(*fresh);
        filter();
        show(page);
    }

    std::pair<int, int> visible() const {
        const int first = selected_ / perPage() * perPage();
        return {first, std::min((int)shown_.size(), first + perPage())};
    }

    // Icons kept from an earlier time are ready before the page is drawn.
    void savedIcons() {
        const auto [first, last] = visible();
        for (int i = first; i < last; i++) {
            App& app = *shown_[i];
            if (app.tried) continue;
            auto saved = savedIcon(app.item, iconSize());
            if (!saved.found || saved.old) continue;
            app.icon = std::move(saved.image);
            app.tried = true;
        }
    }

    int iconSize() const { return (int)(64 * scale_); }

    void show(int page) {
        page = std::clamp(page, 0, pages() - 1);
        if (page == selected_ / perPage()) return;
        selected_ = page * perPage();
        savedIcons();
        draw();
    }

    // One swipe turns one page. A touchpad sends dozens of small steps and then lets them run out slowly; those all belong to the same swipe.
    void scroll(int delta) {
        // When it was moved, not when this window got round to it: loading icons can hold things up for a moment.
        const DWORD now = (DWORD)GetMessageTime();
        const bool paused = now - scrolledAt_ > 160, stronger = now - turnedAt_ > 350 && std::abs(delta) > std::abs(lastDelta_) * 2 + 12, back = (delta < 0) != (lastDelta_ < 0);
        const bool notch = delta % WHEEL_DELTA == 0;  // an ordinary mouse wheel
        if (paused || stronger || back || (notch && now - turnedAt_ > 120)) {
            travelled_ = 0;
            turned_ = false;
        }
        scrolledAt_ = now;
        lastDelta_ = delta;
        travelled_ += delta;
        if (turned_ || std::abs(travelled_) < 60) return;
        turned_ = true;
        turnedAt_ = now;
        show(selected_ / perPage() + (travelled_ < 0 ? 1 : -1));
    }

    RectF arrow(bool next) const {
        const float s = scale_;
        return {next ? screen_.right - 68 * s : 20 * s, screen_.bottom / 2.f - 50 * s, 48 * s, 100 * s};
    }

    float dotX(int page) const { return screen_.right / 2.f + (page - (pages() - 1) / 2.f) * 24 * scale_; }

    void click(float x, float y) {
        const int page = selected_ / perPage();
        for (int slot = 0; slot < perPage(); slot++) if (cell(slot).Contains(x, y) && page * perPage() + slot < (int)shown_.size()) return open(page * perPage() + slot);
        if (pages() > 1) {
            if (arrow(false).Contains(x, y)) return show(page - 1);
            if (arrow(true).Contains(x, y)) return show(page + 1);
            for (int i = 0; i < pages(); i++) if (std::abs(x - dotX(i)) < 12 * scale_ && std::abs(y - (screen_.bottom - 62 * scale_)) < 16 * scale_) return show(i);
        }
        open(-1);
    }

    RectF cell(int slot) const {
        const float s = scale_, w = 128 * s, h = 124 * s, left = (screen_.right - columns_ * w) / 2;
        return {left + (slot % columns_) * w, 130 * s + (slot / columns_) * h, w, h};
    }

    void draw() {
        const int page = selected_ / perPage();
        layer_.paint(place_, [&](Graphics& g) {
            const float s = scale_, w = (float)screen_.right;
            const Theme theme = currentTheme();
            SolidBrush shade(Color(232, theme.bar.GetR(), theme.bar.GetG(), theme.bar.GetB()));
            g.FillRectangle(&shade, 0.f, 0.f, w, (float)screen_.bottom);
            const RectF box(w / 2 - 170 * s, 50 * s, 340 * s, 36 * s);
            const Color white(255, 255, 255, 255), faint(150, 255, 255, 255), edge(70, 255, 255, 255);
            fillRound(g, box, 10 * s, Color(40, 255, 255, 255), &edge);
            drawSymbol(g, 0xE721, {box.X + 8 * s, box.Y, 24 * s, box.Height}, 14 * s, faint);
            drawText(g, query_.empty() ? L"Search apps" : query_ + L"|", {box.X + 38 * s, box.Y, box.Width - 48 * s, box.Height}, 15 * s, query_.empty() ? faint : white);
            for (int slot = 0; slot < perPage(); slot++) {
                const int index = page * perPage() + slot;
                if (index >= (int)shown_.size()) break;
                App& app = *shown_[index];
                const RectF area = cell(slot);
                if (index == selected_ && !query_.empty()) fillRound(g, {area.X + 6 * s, area.Y + 2 * s, area.Width - 12 * s, area.Height - 8 * s}, 14 * s, Color(46, 255, 255, 255));
                if (app.icon) g.DrawImage(app.icon.get(), RectF(area.X + 32 * s, area.Y + 14 * s, 64 * s, 64 * s), 0, 0, (float)app.icon->GetWidth(), (float)app.icon->GetHeight(), UnitPixel);
                drawText(g, app.name, {area.X + 8 * s, area.Y + 84 * s, area.Width - 16 * s, 20 * s}, 13 * s, white, false, StringAlignmentCenter);
            }
            if (shown_.empty()) drawText(g, L"No apps found", {0, 200 * s, w, 40 * s}, 18 * s, faint, false, StringAlignmentCenter);
            drawText(g, hint_, {0, screen_.bottom - 44 * s, w, 24 * s}, 13 * s, faint, false, StringAlignmentCenter);
            for (int i = 0; pages() > 1 && i < pages(); i++) {
                SolidBrush dot(i == page ? white : edge);
                const float size = (i == page ? 10 : 8) * s;
                g.FillEllipse(&dot, dotX(i) - size / 2, screen_.bottom - 62 * s - size / 2, size, size);
            }
            for (bool next : {false, true}) if (next ? page + 1 < pages() : page > 0) {
                fillRound(g, arrow(next), 14 * s, Color(28, 255, 255, 255));
                drawSymbol(g, next ? 0xE76C : 0xE76B, arrow(next), 18 * s, white);
            }
        });
        layer_.focus();
        SetTimer(layer_.window(), 1, 10, nullptr);
    }

    // Names appear at once; icons follow in small batches so typing never has to wait for them.
    void loadIcons() {
        const auto [first, last] = visible();
        std::vector<App*> todo;
        for (int i = first; i < last && todo.size() < 24; i++) if (!shown_[i]->tried) todo.push_back(shown_[i]);
        const bool loaded = !todo.empty();
        std::atomic<size_t> next = 0;
        auto work = [&] { for (size_t i; (i = next++) < todo.size();) {
            App& app = *todo[i];
            app.icon = loadIcon(app.item, iconSize());
            app.tried = true;
            if (app.icon) storeIcon(app.item, iconSize(), app.name, app.icon.get());
        } };
        std::vector<std::thread> crew;
        for (unsigned n = 1; loaded && n < std::clamp(std::thread::hardware_concurrency(), 1u, 4u); n++) crew.emplace_back([&] {
            const bool ready = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
            work();
            if (ready) CoUninitialize();
        });
        work();
        for (auto& t : crew) t.join();
        KillTimer(layer_.window(), 1);
        if (loaded) draw();
    }

    void move(int by) {
        const int next = std::clamp(selected_ + by, 0, std::max(0, (int)shown_.size() - 1));
        if (next != selected_) {
            selected_ = next;
            savedIcons();
            draw();
        }
    }

    // Right-click: adds an app to the dock or takes it out again. The launcher stays open, so several can be added in a row.
    void menu(int index) {
        if (index < 0 || index >= (int)shown_.size()) return;
        // Copied, because the list can be replaced while the menu is open.
        const std::wstring source = shown_[index]->item, name = shown_[index]->name, item = dockItem(source);
        Config config;
        config.load();
        const bool pinned = std::ranges::any_of(config.dock, [&](auto& i) { return sameItem(i, item); });
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, L"Open");
        AppendMenuW(menu, MF_STRING, 2, pinned ? L"Remove from Dock" : L"Add to Dock");
        POINT at;
        GetCursorPos(&at);
        const int choice = TrackPopupMenu(menu, TPM_RETURNCMD, at.x, at.y, 0, layer_.window(), nullptr);
        DestroyMenu(menu);
        if (choice == 1) launch(source);
        if (choice != 2) return;
        if (pinned) std::erase_if(config.dock, [&](auto& i) { return sameItem(i, item); });
        else config.dock.push_back(item);
        Config::saveDock(config.dock);
        if (HWND shell = FindWindowW(kRuntimeClass, nullptr)) PostMessageW(shell, kReloadMessage, 0, 0);
        hint_ = name + (pinned ? L" was removed from the dock" : L" is in the dock now");
        draw();
    }

    void open(int index) { launch(index >= 0 && index < (int)shown_.size() ? shown_[index]->item : L""); }

    void launch(const std::wstring& item) {
        // Out of sight but still in front while the app starts, so that Windows lets the app come forward.
        layer_.setOpacity(0);
        if (!item.empty()) openItem(item, true);
        layer_.hide();
        PostQuitMessage(0);
    }

    LRESULT handle(UINT message, WPARAM w, LPARAM l, bool& handled) {
        handled = true;
        switch (message) {
        case WM_ACTIVATE: if (LOWORD(w) == WA_INACTIVE) PostQuitMessage(0); return 0;
        case WM_TIMER: loadIcons(); return 0;
        case WM_MOUSEWHEEL: scroll(GET_WHEEL_DELTA_WPARAM(w)); return 0;
        case WM_MOUSEHWHEEL: scroll(-GET_WHEEL_DELTA_WPARAM(w)); return 0;
        case kAppsFound: found(std::unique_ptr<std::vector<App>>((std::vector<App>*)l)); return 0;
        case WM_LBUTTONUP: click((float)GET_X_LPARAM(l), (float)GET_Y_LPARAM(l)); return 0;
        case WM_RBUTTONUP:
            for (int slot = 0; slot < perPage(); slot++)
                if (cell(slot).Contains((float)GET_X_LPARAM(l), (float)GET_Y_LPARAM(l))) return menu(selected_ / perPage() * perPage() + slot), 0;
            return 0;
        case WM_KEYDOWN:
            if (w == VK_ESCAPE) open(-1);
            if (w == VK_RETURN && !shown_.empty()) open(selected_);
            if (w == VK_LEFT) move(-1);
            if (w == VK_RIGHT) move(1);
            if (w == VK_UP) move(-columns_);
            if (w == VK_DOWN) move(columns_);
            if (w == VK_NEXT) move(perPage());
            if (w == VK_PRIOR) move(-perPage());
            return 0;
        case WM_CHAR:
            if (w == VK_BACK && !query_.empty()) query_.pop_back();
            else if (w >= 32) query_ += (wchar_t)w;
            else return 0;
            filter();
            return 0;
        }
        handled = false;
        return 0;
    }

    Layer layer_;
    std::vector<App> apps_;
    std::vector<App*> shown_;
    std::wstring query_, hint_ = L"Right-click an app to add it to the dock";
    RECT screen_{}, place_{};
    float scale_ = 1;
    int columns_ = 7, rows_ = 5, selected_ = 0, travelled_ = 0, lastDelta_ = 0;
    DWORD scrolledAt_ = 0, turnedAt_ = 0;
    bool turned_ = false;
    std::thread search_;
};
}

int showApps(HINSTANCE instance) {
    if (HWND open = FindWindowW(L"WispdeskApps", nullptr)) {
        PostMessageW(open, WM_KEYDOWN, VK_ESCAPE, 0);
        return 0;
    }
    Launcher launcher(instance);
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 0;
}

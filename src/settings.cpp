#include "engine.h"
#include "resource.h"
#include "shaders.h"
#include "ui.h"
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <algorithm>
#include <iterator>

namespace {
enum Id { kList = 100, kMonitor, kAdd, kRemove, kFit, kFps, kScale, kBattery, kShuffle, kSpeed, kVolume, kClock, kStats, kTaskbar, kCovered, kStartup, kStatus };
constexpr UINT_PTR kThumbnailTimer = 1;
constexpr int kThumbWidth = 192, kThumbHeight = 108;

struct Choice { const wchar_t* text; int value; };
constexpr Choice kFits[] = {{L"Fill screen", 0}, {L"Fit inside", 1}, {L"Stretch", 2}};
constexpr Choice kFpsChoices[] = {{L"15 FPS (lightest)", 15}, {L"24 FPS", 24}, {L"30 FPS", 30}, {L"60 FPS", 60}, {L"120 FPS", 120}};
constexpr Choice kScales[] = {{L"50% (lightest)", 50}, {L"75%", 75}, {L"100% (sharpest)", 100}};
constexpr Choice kBatteries[] = {{L"Same as plugged in", 0}, {L"Half frame rate", 1}, {L"Pause", 2}};
constexpr Choice kShuffles[] = {{L"Off", 0}, {L"Every 5 minutes", 5}, {L"Every 15 minutes", 15}, {L"Every 30 minutes", 30}, {L"Every hour", 60}, {L"Every day", 1440}};

class SettingsWindow {
public:
    int run(HINSTANCE instance);

private:
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT, WPARAM, LPARAM);
    HWND control(const wchar_t* type, const wchar_t* text, DWORD style, int id);
    template <size_t N> void combo(int id, const wchar_t* label, const Choice (&choices)[N], int value);
    void create();
    void layout();
    void fillList();
    void loadNextThumbnail();
    void readControls();
    void apply(int item);
    void addFiles(const std::vector<std::wstring>& paths);
    void browse();
    void removeSelected();
    void commit();
    int px(int value) const { return MulDiv(value, dpi_, 96); }
    HWND item(int id) const { return GetDlgItem(window_, id); }
    int chosen(int id) const { return (int)ComboBox_GetItemData(item(id), ComboBox_GetCurSel(item(id))); }

    HINSTANCE instance_ = nullptr;
    HWND window_ = nullptr;
    HFONT font_ = nullptr;
    HIMAGELIST images_ = nullptr;
    int dpi_ = 96;
    bool ready_ = false;
    Config config_;
    Gpu gpu_;
    std::vector<std::wstring> sources_;
    std::vector<std::pair<HWND, int>> labels_;
    std::vector<MonitorInfo> monitors_;
    size_t nextThumbnail_ = 0;
};

HWND SettingsWindow::control(const wchar_t* type, const wchar_t* text, DWORD style, int id) {
    HWND created = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, window_, (HMENU)(INT_PTR)id, instance_, nullptr);
    SendMessageW(created, WM_SETFONT, (WPARAM)font_, FALSE);
    return created;
}

template <size_t N> void SettingsWindow::combo(int id, const wchar_t* label, const Choice (&choices)[N], int value) {
    labels_.push_back({control(L"STATIC", label, SS_LEFT, 0), id});
    HWND box = control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, id);
    int best = 0;
    for (size_t i = 0; i < N; i++) {
        ComboBox_AddString(box, choices[i].text);
        ComboBox_SetItemData(box, i, choices[i].value);
        if (std::abs(choices[i].value - value) < std::abs(choices[best].value - value)) best = (int)i;
    }
    ComboBox_SetCurSel(box, best);
}

void SettingsWindow::create() {
    dpi_ = GetDpiForWindow(window_);
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi_);
    font_ = CreateFontIndirectW(&metrics.lfMessageFont);

    HWND list = control(WC_LISTVIEWW, L"Wallpapers", LVS_ICON | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_AUTOARRANGE | WS_TABSTOP | WS_BORDER, kList);
    ListView_SetExtendedListViewStyle(list, LVS_EX_DOUBLEBUFFER);
    ListView_SetBkColor(list, RGB(24, 26, 32));
    ListView_SetTextBkColor(list, RGB(24, 26, 32));
    ListView_SetTextColor(list, RGB(235, 237, 242));
    images_ = ImageList_Create(px(kThumbWidth), px(kThumbHeight), ILC_COLOR32, 32, 16);
    ListView_SetImageList(list, images_, LVSIL_NORMAL);
    ListView_SetIconSpacing(list, px(kThumbWidth + 18), px(kThumbHeight + 44));

    labels_.push_back({control(L"STATIC", L"Apply to", SS_LEFT, 0), kMonitor});
    HWND monitor = control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, kMonitor);
    ComboBox_AddString(monitor, L"All monitors");
    monitors_ = listMonitors();
    for (size_t i = 0; i < monitors_.size(); i++) {
        const RECT& r = monitors_[i].rect;
        std::wstring text = L"Monitor " + std::to_wstring(i + 1) + L" (" + std::to_wstring(r.right - r.left) + L" x " + std::to_wstring(r.bottom - r.top) + L")";
        ComboBox_AddString(monitor, text.c_str());
    }
    ComboBox_SetCurSel(monitor, 0);

    combo(kFit, L"Picture and video fit", kFits, (int)config_.fit);
    combo(kFps, L"Frame rate limit", kFpsChoices, config_.fps);
    combo(kScale, L"Animated wallpaper quality", kScales, config_.renderScale);
    combo(kBattery, L"On battery", kBatteries, (int)config_.battery);
    combo(kShuffle, L"Shuffle", kShuffles, config_.shuffleMinutes);

    labels_.push_back({control(L"STATIC", L"Speed", SS_LEFT, 0), kSpeed});
    HWND speed = control(TRACKBAR_CLASSW, L"Speed", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, kSpeed);
    SendMessageW(speed, TBM_SETRANGE, TRUE, MAKELPARAM(10, 200));
    SendMessageW(speed, TBM_SETPOS, TRUE, config_.speed);
    labels_.push_back({control(L"STATIC", L"Video volume", SS_LEFT, 0), kVolume});
    HWND volume = control(TRACKBAR_CLASSW, L"Video volume", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, kVolume);
    SendMessageW(volume, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
    SendMessageW(volume, TBM_SETPOS, TRUE, config_.volume);

    const struct { int id; const wchar_t* text; bool on; } checks[] = {
        {kClock, L"Desktop clock", config_.clock},
        {kStats, L"Desktop system stats", config_.stats},
        {kTaskbar, L"Stats on the taskbar", config_.taskbarStats},
        {kCovered, L"Pause when hidden by windows", config_.pauseWhenCovered},
        {kStartup, L"Start with Windows", startsWithWindows()},
    };
    for (auto& c : checks) Button_SetCheck(control(L"BUTTON", c.text, BS_AUTOCHECKBOX | WS_TABSTOP, c.id), c.on);
    control(L"BUTTON", L"Add files...", BS_PUSHBUTTON | WS_TABSTOP, kAdd);
    control(L"BUTTON", L"Remove", BS_PUSHBUTTON | WS_TABSTOP, kRemove);
    control(L"STATIC", L"Click a wallpaper to use it. You can also drop videos, GIFs, pictures and .hlsl shaders here.", SS_LEFT | SS_NOPREFIX, kStatus);

    DragAcceptFiles(window_, TRUE);
    fillList();
    layout();
    ListView_EnsureVisible(list, std::max(0, ListView_GetNextItem(list, -1, LVNI_SELECTED)), FALSE);
    ready_ = true;
    SetTimer(window_, kThumbnailTimer, 1, nullptr);
}

void SettingsWindow::layout() {
    RECT area;
    GetClientRect(window_, &area);
    const int margin = px(14), side = px(230), row = px(24), x = area.right - side - margin;
    int y = margin;
    auto place = [&](HWND h, int left, int top, int width, int height) { SetWindowPos(h, nullptr, left, top, width, height, SWP_NOZORDER | SWP_NOACTIVATE); };
    place(item(kList), margin, margin, x - margin * 2, area.bottom - margin * 3 - row);
    place(item(kStatus), margin, area.bottom - margin - row + px(4), x - margin * 2, row);
    for (auto& [label, id] : labels_) {
        const bool slider = id == kSpeed || id == kVolume;
        place(label, x, y, side, px(18));
        place(item(id), x, y + px(18), side, slider ? px(26) : px(240));
        y += slider ? px(48) : px(50);
    }
    for (int id : {kClock, kStats, kTaskbar, kCovered, kStartup}) {
        place(item(id), x, y, side, row);
        y += px(25);
    }
    y += px(8);
    place(item(kAdd), x, y, side / 2 - px(4), px(30));
    place(item(kRemove), x + side / 2 + px(4), y, side / 2 - px(4), px(30));
    ListView_Arrange(item(kList), LVA_DEFAULT);
}

void SettingsWindow::fillList() {
    HWND list = item(kList);
    ListView_DeleteAllItems(list);
    ImageList_RemoveAll(images_);
    nextThumbnail_ = 0;
    sources_.clear();
    for (const auto& path : config_.library) sources_.push_back(path);
    for (const auto& s : kShaders) sources_.push_back(std::wstring(L"shader:") + s.id);
    for (size_t i = 0; i < sources_.size(); i++) {
        std::wstring name = displayName(sources_[i]);
        LVITEMW entry{};
        entry.mask = LVIF_TEXT | LVIF_IMAGE;
        entry.iItem = (int)i;
        entry.iImage = I_IMAGENONE;
        entry.pszText = name.data();
        ListView_InsertItem(list, &entry);
        if (sources_[i] == config_.wallpaper) ListView_SetItemState(list, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
}

void SettingsWindow::loadNextThumbnail() {
    if (nextThumbnail_ >= sources_.size()) {
        KillTimer(window_, kThumbnailTimer);
        return;
    }
    const size_t index = nextThumbnail_++;
    const std::wstring& source = sources_[index];
    const int width = px(kThumbWidth), height = px(kThumbHeight);
    HBITMAP bitmap = nullptr;
    if (kindOf(source) == SourceKind::Shader) {
        std::string body;
        if (source.starts_with(L"shader:")) {
            for (const auto& s : kShaders) if (source.substr(7) == s.id) body = s.body;
        } else body = readShaderFile(source);
        std::vector<DWORD> pixels;
        std::string error;
        auto shader = gpu_.device || gpu_.create() ? gpu_.compile(body, &error) : nullptr;
        if (shader && gpu_.snapshot(shader.Get(), width, height, 40, pixels)) bitmap = CreateBitmap(width, height, 1, 32, pixels.data());
    } else {
        ComPtr<IShellItemImageFactory> factory;
        HBITMAP loaded = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(source.c_str(), nullptr, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->GetImage({width, height}, SIIGBF_BIGGERSIZEOK, &loaded))) {
            // Shell thumbnails keep their own shape, so crop them to fill the tile.
            BITMAP info;
            GetObjectW(loaded, sizeof(info), &info);
            HDC screen = GetDC(nullptr), from = CreateCompatibleDC(screen), to = CreateCompatibleDC(screen);
            bitmap = CreateCompatibleBitmap(screen, width, height);
            HGDIOBJ a = SelectObject(from, loaded), b = SelectObject(to, bitmap);
            const double scale = std::max((double)width / info.bmWidth, (double)height / info.bmHeight);
            const int w = (int)(width / scale), h = (int)(height / scale);
            SetStretchBltMode(to, HALFTONE);
            StretchBlt(to, 0, 0, width, height, from, (info.bmWidth - w) / 2, (info.bmHeight - h) / 2, w, h, SRCCOPY);
            SelectObject(from, a);
            SelectObject(to, b);
            DeleteDC(from);
            DeleteDC(to);
            ReleaseDC(nullptr, screen);
            DeleteObject(loaded);
        }
    }
    if (!bitmap) return;
    LVITEMW entry{};
    entry.mask = LVIF_IMAGE;
    entry.iItem = (int)index;
    entry.iImage = ImageList_Add(images_, bitmap, nullptr);
    DeleteObject(bitmap);
    ListView_SetItem(item(kList), &entry);
}

void SettingsWindow::commit() {
    config_.save();
    if (HWND runtime = FindWindowW(kRuntimeClass, nullptr)) PostMessageW(runtime, kReloadMessage, 0, 0);
}

void SettingsWindow::readControls() {
    // Reload first: shuffle or a hotkey may have changed the wallpaper while this window was open.
    config_.load();
    config_.fit = (Fit)chosen(kFit);
    config_.fps = chosen(kFps);
    config_.renderScale = chosen(kScale);
    config_.battery = (BatteryMode)chosen(kBattery);
    config_.shuffleMinutes = chosen(kShuffle);
    config_.speed = (int)SendMessageW(item(kSpeed), TBM_GETPOS, 0, 0);
    config_.volume = (int)SendMessageW(item(kVolume), TBM_GETPOS, 0, 0);
    config_.clock = Button_GetCheck(item(kClock));
    config_.stats = Button_GetCheck(item(kStats));
    config_.taskbarStats = Button_GetCheck(item(kTaskbar));
    config_.pauseWhenCovered = Button_GetCheck(item(kCovered));
    commit();
}

void SettingsWindow::apply(int index) {
    if (index < 0 || index >= (int)sources_.size()) return;
    config_.load();
    const int monitor = ComboBox_GetCurSel(item(kMonitor));
    if (monitor <= 0) {
        config_.wallpaper = sources_[index];
        config_.perMonitor.clear();
    } else config_.perMonitor[monitors_[monitor - 1].device] = sources_[index];
    commit();
}

void SettingsWindow::addFiles(const std::vector<std::wstring>& paths) {
    config_.load();
    std::wstring rejected;
    int added = 0;
    for (const auto& path : paths) {
        if (kindOf(path) == SourceKind::None) { rejected = displayName(path); continue; }
        if (std::ranges::find(config_.library, path) != config_.library.end()) continue;
        config_.library.insert(config_.library.begin(), path);
        added++;
    }
    commit();
    fillList();
    SetTimer(window_, kThumbnailTimer, 1, nullptr);
    std::wstring status = L"Added " + std::to_wstring(added) + (added == 1 ? L" wallpaper." : L" wallpapers.");
    if (!rejected.empty()) status += L" Unsupported file type: " + rejected;
    SetWindowTextW(item(kStatus), status.c_str());
}

void SettingsWindow::browse() {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return;
    const COMDLG_FILTERSPEC filters[] = {{L"Wallpapers", L"*.mp4;*.m4v;*.mov;*.mkv;*.webm;*.avi;*.wmv;*.gif;*.jpg;*.jpeg;*.png;*.bmp;*.webp;*.tif;*.tiff;*.heic;*.avif;*.jxr;*.hlsl"}};
    dialog->SetFileTypes(1, filters);
    dialog->SetOptions(FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM);
    ComPtr<IShellItemArray> items;
    if (FAILED(dialog->Show(window_)) || FAILED(dialog->GetResults(&items))) return;
    DWORD count = 0;
    items->GetCount(&count);
    std::vector<std::wstring> paths;
    for (DWORD i = 0; i < count; i++) {
        ComPtr<IShellItem> entry;
        PWSTR path = nullptr;
        if (SUCCEEDED(items->GetItemAt(i, &entry)) && SUCCEEDED(entry->GetDisplayName(SIGDN_FILESYSPATH, &path))) paths.push_back(path);
        CoTaskMemFree(path);
    }
    addFiles(paths);
}

void SettingsWindow::removeSelected() {
    const int index = ListView_GetNextItem(item(kList), -1, LVNI_SELECTED);
    if (index < 0) return;
    if (sources_[index].starts_with(L"shader:")) {
        SetWindowTextW(item(kStatus), L"Built-in wallpapers can't be removed.");
        return;
    }
    config_.load();
    std::erase(config_.library, sources_[index]);
    if (config_.wallpaper == sources_[index]) config_.wallpaper = kFallback;
    std::erase_if(config_.perMonitor, [&](auto& entry) { return entry.second == sources_[index]; });
    commit();
    fillList();
    SetTimer(window_, kThumbnailTimer, 1, nullptr);
    SetWindowTextW(item(kStatus), L"Removed from the list. The file itself was not deleted.");
}

LRESULT SettingsWindow::handle(UINT message, WPARAM w, LPARAM l) {
    switch (message) {
    case WM_CREATE: create(); return 0;
    case WM_SIZE: if (ready_) layout(); return 0;
    case WM_TIMER: loadNextThumbnail(); return 0;
    case WM_GETMINMAXINFO: ((MINMAXINFO*)l)->ptMinTrackSize = {px(720), px(660)}; return 0;
    case WM_CTLCOLORSTATIC: SetBkMode((HDC)w, TRANSPARENT); return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    case WM_HSCROLL: if (LOWORD(w) == TB_ENDTRACK) readControls(); return 0;
    case WM_DROPFILES: {
        std::vector<std::wstring> paths;
        const UINT count = DragQueryFileW((HDROP)w, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count; i++) {
            std::wstring path(DragQueryFileW((HDROP)w, i, nullptr, 0), L'\0');
            DragQueryFileW((HDROP)w, i, path.data(), (UINT)path.size() + 1);
            paths.push_back(path);
        }
        DragFinish((HDROP)w);
        addFiles(paths);
        return 0;
    }
    case WM_NOTIFY: {
        auto* header = (NMHDR*)l;
        if (header->idFrom == kList && (header->code == NM_CLICK || header->code == LVN_ITEMACTIVATE)) apply(((NMITEMACTIVATE*)l)->iItem);
        return 0;
    }
    case WM_COMMAND: {
        const int id = LOWORD(w), code = HIWORD(w);
        if (!ready_) return 0;
        if (id == kAdd) browse();
        else if (id == kRemove) removeSelected();
        else if (id == kStartup) setStartsWithWindows(Button_GetCheck(item(kStartup)));
        else if (id >= kClock && id <= kCovered) readControls();
        else if (id >= kFit && id <= kShuffle && code == CBN_SELCHANGE) readControls();
        return 0;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window_, message, w, l);
}

LRESULT CALLBACK SettingsWindow::proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
        auto* self = (SettingsWindow*)((CREATESTRUCTW*)l)->lpCreateParams;
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)self);
    }
    auto* self = (SettingsWindow*)GetWindowLongPtrW(window, GWLP_USERDATA);
    return self ? self->handle(message, w, l) : DefWindowProcW(window, message, w, l);
}

int SettingsWindow::run(HINSTANCE instance) {
    constexpr wchar_t name[] = L"WispdeskSettings";
    if (HWND open = FindWindowW(name, nullptr)) {
        SetForegroundWindow(open);
        return 0;
    }
    instance_ = instance;
    config_.load();
    if (!FindWindowW(kRuntimeClass, nullptr)) launchSelf(L"--background");
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    WNDCLASSEXW c{sizeof(c)};
    c.lpfnWndProc = proc;
    c.hInstance = instance;
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    c.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    c.lpszClassName = name;
    RegisterClassExW(&c);
    const int dpi = GetDpiForSystem();
    CreateWindowExW(0, name, L"Wispdesk", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(1100, dpi, 96), MulDiv(720, dpi, 96),
                    nullptr, nullptr, instance, this);
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(window_, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 0;
}
}

int showSettings(HINSTANCE instance) { return SettingsWindow().run(instance); }
